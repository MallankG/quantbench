#pragma once
// Listens to LatencyEngine's live feed and writes every message to the log.
//
//   feed A ----+
//   feed B ----+--> [receive thread] --queue--> [writer thread] --> disk
//   repairs ---+
//
// The receive thread only copies, so a slow disk cannot make us miss packets.
// If the queue is full anyway, it drops the message, counts it, and asks the
// exchange for it again once there is room. That is the same path as for a
// packet that was lost on both feeds, and the same one as after a restart: the
// log says which number comes next, and everything from there on is missing.
#include <poll.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "le/common/clock.hpp"
#include "le/common/histogram.hpp"
#include "le/concurrent/spsc_queue.hpp"
#include "qb/recorder/wal_log.hpp"

namespace qb {

struct RecorderConfig {
    le::net::Endpoint feed_a{"239.192.0.1", 31001};
    le::net::Endpoint feed_b{"239.192.0.2", 31002};
    le::net::Endpoint retransmit{"127.0.0.1", 31003};
    // Where to get the books if the exchange no longer has what we miss.
    std::optional<le::net::Endpoint> snapshot;
    std::string interface_ip = "127.0.0.1";
    std::string log;  // one folder for each run of the exchange is made in here
    std::uint64_t segment_bytes = 256 << 20;
    // Flush when this much time has passed or this many messages came, whichever
    // is first. A crash loses at most what arrived since the last flush.
    std::uint64_t sync_ns = 10'000'000;
    std::uint64_t sync_messages = 100'000;
    std::uint64_t retransmit_timeout_ns = 5'000'000;
    // No answer for this long: the exchange no longer has it. Take a snapshot.
    std::uint64_t give_up_ns = 1'000'000'000;
    std::uint64_t session_timeout_ns = 1'000'000'000;  // then believe in a new run
    std::uint32_t max_orders = 1U << 20;               // limits what a snapshot may cost
};

enum class RecorderOutcome {
    Running,
    Stopped,      // we were asked to
    SessionOver,  // the exchange closed, and we have every message
    Incomplete,   // the exchange closed, but the last messages never arrived
    NewSession,   // the exchange was restarted: make a new Recorder
    DiskError,    // see error(). Make a new Recorder: it reads what is really there
};

template <std::size_t kQueue = 1 << 18>  // messages, 64 bytes each
class Recorder {
public:
    struct Stats {  // of the receive thread
        std::uint64_t packets = 0, malformed = 0;
        std::uint64_t requests = 0;    // questions to the exchange for missing messages
        std::uint64_t queue_full = 0;  // times
        std::uint64_t dropped = 0;     // messages, all of them asked for again
        std::uint64_t snapshots = 0;
    };

    explicit Recorder(const RecorderConfig& cfg)
        : cfg_(cfg),
          feed_a_(le::net::udp_receiver(cfg.feed_a, cfg.interface_ip)),
          feed_b_(le::net::udp_receiver(cfg.feed_b, cfg.interface_ip)),
          retransmit_(le::net::udp_sender(cfg.retransmit)),
          queue_(std::make_unique<le::SpscQueue<Item, kQueue>>()) {
        le::net::hint_option(retransmit_, SOL_SOCKET, SO_RCVBUF, 8 << 20);
        le::net::hint_option(retransmit_, SOL_SOCKET, SO_RCVBUFFORCE, 8 << 20);
    }
    ~Recorder() {
        finish();
        for (Item i; queue_->try_pop(i);) take_snapshot(i);  // after a disk error
    }
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    // Records until something ends it. What was received is flushed before this returns.
    RecorderOutcome run(const std::atomic<bool>& stop) {
        while (outcome_ == RecorderOutcome::Running) {
            if (stop.load(std::memory_order_relaxed)) outcome_ = RecorderOutcome::Stopped;
            else if (!poll()) wait_for_packets();
        }
        finish();
        return outcome_;
    }

    // One turn of the receive thread. Returns true if there was anything to do.
    bool poll() {
        now_ = le::mono_ns();
        bool busy = false;
        for (int i = 0; i < 64 && outcome_ == RecorderOutcome::Running; ++i) {
            const bool a = receive(feed_a_), b = receive(feed_b_);
            if (!a && !b) break;
            busy = true;
        }
        if (!log_ || outcome_ != RecorderOutcome::Running) return busy;
        if (LE_UNLIKELY(failed_.load(std::memory_order_acquire))) {
            outcome_ = RecorderOutcome::DiskError;
            return true;
        }
        if (LE_UNLIKELY(dropping_)) rewind();
        if (LE_UNLIKELY(rx_.in_gap())) busy |= repair();
        else stuck_at_ = 0;
        if (LE_UNLIKELY(end_at_ != 0)) finish_session();
        return busy;
    }
    // Stops the writer after it has flushed all that is in the queue.
    void finish() {
        if (!writer_.joinable()) return;
        stop_writer_.store(true, std::memory_order_release);
        writer_.join();
        if (failed_.load(std::memory_order_acquire)) outcome_ = RecorderOutcome::DiskError;
    }

    RecorderOutcome outcome() const noexcept { return outcome_; }
    // Every message with a lower number is logged, or noted in the log as a hole.
    // Any thread may ask.
    std::uint64_t durable() const noexcept { return durable_.load(std::memory_order_acquire); }
    // The next number the receive thread waits for. Any gap starts here.
    std::uint64_t expected() const noexcept { return dropping_ ? resume_at_ : rx_.expected(); }
    std::uint64_t resumed_at() const noexcept { return resumed_at_; }  // 0 = no feed seen yet
    std::uint64_t end_at() const noexcept { return end_at_; }
    const std::string& folder() const noexcept { return folder_; }
    const Stats& stats() const noexcept { return stats_; }
    // Packet in our hands until its last message is in the queue, in ticks.
    const le::Histogram& packet_to_queue() const noexcept { return packet_to_queue_; }
    // Two more for after finish():
    const std::string& error() const noexcept { return error_; }
    const LogWriter* log() const noexcept { return log_.get(); }

    std::uint16_t feed_a_port() const { return le::net::local_port(feed_a_); }
    std::uint16_t feed_b_port() const { return le::net::local_port(feed_b_); }

private:
    enum class What : std::uint16_t { Message, Snapshot, End };
    struct Item {  // one cache line
        std::uint64_t seq;
        What what;
        std::uint16_t len;
        std::uint8_t data[52];  // Snapshot: a pointer that the writer must delete
    };
    static_assert(sizeof(Item) == 64 && sizeof(Item::data) >= le::itch::kMaxMessage);

    // ---------------- receive thread ----------------

    // Do the lengths add up, and is nothing longer than an ITCH message can be? A
    // packet that fails has no effect at all, and is asked for again.
    static bool well_formed(const std::uint8_t* p, std::size_t n) noexcept {
        if (n < le::net::kMoldHeader) return false;
        const auto h = le::net::read_mold_header(p);
        const std::uint32_t count = h.count == le::net::kMoldEnd ? 0U : h.count;
        std::size_t at = le::net::kMoldHeader;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (n - at < 2) return false;
            const std::size_t len = le::itch::load_be<std::uint16_t>(p + at);
            if (len > le::itch::kMaxMessage || n - at - 2 < len) return false;
            at += 2 + len;
        }
        return at == n && h.sequence != 0;
    }

    // MoldUDP64 allows letters, digits and spaces. It becomes the name of a folder,
    // so "../.." must not get through.
    static bool is_name(const le::net::MoldSession& session) noexcept {
        return std::all_of(session.begin(), session.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                   c == ' ';
        });
    }

    bool receive(const le::net::Fd& fd) {
        std::uint8_t buf[2048];
        const std::size_t n = le::net::udp_recv(fd, buf, sizeof buf);
        if (n == 0) return false;
        const std::uint64_t t0 = le::ticks();
        ++stats_.packets;
        if (LE_UNLIKELY(!well_formed(buf, n))) {
            ++stats_.malformed;
            return true;
        }
        if (LE_UNLIKELY(!log_)) {
            const auto session = le::net::read_mold_header(buf).session;
            if (!is_name(session)) {
                ++stats_.malformed;
                return true;
            }
            if (!open_log(session)) return true;
        }
        const auto status = rx_.on_packet(
            buf, n, [this](const std::uint8_t* m, std::size_t len) { enqueue(m, len); });
        if (LE_LIKELY(status == le::net::MoldStatus::Delivered))
            packet_to_queue_.record(le::ticks() - t0);
        if (LE_UNLIKELY(status == le::net::MoldStatus::WrongSession)) {
            if (now_ - last_good_ > cfg_.session_timeout_ns) outcome_ = RecorderOutcome::NewSession;
            return true;
        }
        last_good_ = now_;
        const auto h = le::net::read_mold_header(buf);
        if (LE_UNLIKELY(h.count == le::net::kMoldEnd)) end_at_ = h.sequence;
        return true;
    }
    LE_INLINE void enqueue(const std::uint8_t* m, std::size_t len) noexcept {
        if (LE_UNLIKELY(dropping_)) {
            ++stats_.dropped;
            return;
        }
        Item i;
        i.seq = rx_.expected() - 1;  // the receiver has counted it already
        i.what = What::Message;
        i.len = static_cast<std::uint16_t>(len);
        std::memcpy(i.data, m, len);
        if (LE_LIKELY(queue_->try_push(i))) return;
        dropping_ = true;
        resume_at_ = i.seq;
        ++stats_.queue_full;
        ++stats_.dropped;
    }
    // The queue was full. Once half of it is free, go back to the first message we
    // dropped, as if everything since then had been lost on the way.
    LE_COLD void rewind() {
        if (resume_at_ - written_.load(std::memory_order_acquire) > kQueue / 2) return;
        dropping_ = false;
        stuck_at_ = 0;
        rx_.join(resume_at_, [this](const std::uint8_t* m, std::size_t len) { enqueue(m, len); });
    }
    LE_COLD bool repair() {
        std::uint8_t request[le::net::kMoldHeader];
        while (rx_.make_request(request, now_, cfg_.retransmit_timeout_ns)) {
            ++stats_.requests;
            le::net::udp_send(retransmit_, request, sizeof request);
        }
        bool busy = false;
        while (receive(retransmit_)) busy = true;
        if (rx_.expected() != stuck_at_) {
            stuck_at_ = rx_.expected();
            stuck_since_ = now_;
        } else if (now_ - stuck_since_ > cfg_.give_up_ns && !dropping_) {
            if (end_at_ != 0 && now_ - stuck_since_ > 5 * cfg_.give_up_ns)
                outcome_ = RecorderOutcome::Incomplete;
            else if (cfg_.snapshot) load_snapshot();
        }
        return busy;
    }
    LE_COLD void load_snapshot() {
        if (!client_) {
            if (now_ - last_try_ < cfg_.give_up_ns) return;
            last_try_ = now_;
            try {
                client_ = std::make_unique<le::SnapshotClient>(*cfg_.snapshot, cfg_.max_orders);
            } catch (const std::system_error&) {
                return;  // nobody there now, try again later
            }
        }
        const auto status = client_->poll();
        if (status == le::SnapshotClient::Status::Working) return;
        const auto& info = client_->info();
        // It must reach past the hole, or it is of no use.
        if (status == le::SnapshotClient::Status::Failed || info.session != rx_.session() ||
            info.next <= rx_.expected())
            return client_.reset();
        Item i;
        i.seq = info.next;
        i.what = What::Snapshot;
        i.len = 0;
        le::SnapshotClient* p = client_.get();
        std::memcpy(i.data, &p, sizeof p);
        if (!queue_->try_push(i)) return;  // next turn
        (void)client_.release();           // the writer's now
        ++stats_.snapshots;
        rx_.join(i.seq, [this](const std::uint8_t* m, std::size_t len) { enqueue(m, len); });
    }
    LE_COLD void finish_session() {
        if (dropping_ || rx_.in_gap() || rx_.expected() != end_at_) return;
        const Item i{end_at_, What::End, 0, {}};
        if (queue_->try_push(i)) outcome_ = RecorderOutcome::SessionOver;
    }
    // The first packet tells which run of the exchange this is.
    LE_COLD bool open_log(const le::net::MoldSession& session) {
        folder_ = cfg_.log + "/" + std::string(session.data(), session.size());
        try {
            log_ = std::make_unique<LogWriter>(folder_, session, cfg_.segment_bytes);
        } catch (const std::exception& e) {
            error_ = e.what();
            outcome_ = RecorderOutcome::DiskError;
            return false;
        }
        resumed_at_ = log_->next();
        rx_.join(resumed_at_, [](const std::uint8_t*, std::size_t) {});
        durable_.store(log_->durable(), std::memory_order_release);
        written_.store(log_->next(), std::memory_order_relaxed);
        if (log_->ended()) {
            outcome_ = RecorderOutcome::SessionOver;
            return false;
        }
        writer_ = std::thread([this] { write_loop(); });
        return true;
    }
    // Sleeps until a packet comes, but not past the next retransmit timeout.
    void wait_for_packets() const noexcept {
        pollfd p[3] = {
            {feed_a_.get(), POLLIN, 0}, {feed_b_.get(), POLLIN, 0}, {retransmit_.get(), POLLIN, 0}};
        // A late answer may wait there while nothing is missing: do not wake up for it.
        (void)::poll(p, rx_.in_gap() ? 3 : 2, 1);
    }

    // ---------------- writer thread ----------------

    void write_loop() noexcept {
        try {
            std::uint64_t oldest = 0;  // when the first message that is not logged yet came
            for (;;) {
                // Ask first: what is in the queue after this was the last of it.
                const bool stopping = stop_writer_.load(std::memory_order_acquire);
                std::size_t n = 0;
                for (Item i; n < 4096 && queue_->try_pop(i); ++n) store(i);
                written_.store(log_->next(), std::memory_order_release);
                const std::uint64_t now = le::mono_ns();
                if (oldest == 0 && (n != 0)) oldest = now;
                if (oldest != 0 && (now - oldest >= cfg_.sync_ns || (stopping && n == 0) ||
                                    log_->unsynced() >= cfg_.sync_messages)) {
                    log_->sync();
                    durable_.store(log_->durable(), std::memory_order_release);
                    oldest = 0;
                }
                if (n != 0) continue;
                if (stopping) return;
                log_->write();  // costs little now, and then a crash of ours loses less
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        } catch (const std::exception& e) {
            error_ = e.what();
            failed_.store(true, std::memory_order_release);
        }
    }
    void store(const Item& i) {
        if (LE_LIKELY(i.what == What::Message)) log_->message(i.data, i.len);
        else if (i.what == What::End) log_->end();
        else log_->snapshot(*take_snapshot(i));
    }
    static std::unique_ptr<le::SnapshotClient> take_snapshot(const Item& i) noexcept {
        le::SnapshotClient* p = nullptr;
        if (i.what == What::Snapshot) std::memcpy(&p, i.data, sizeof p);
        return std::unique_ptr<le::SnapshotClient>(p);
    }

    RecorderConfig cfg_;
    le::net::Fd feed_a_, feed_b_, retransmit_;
    std::unique_ptr<le::SpscQueue<Item, kQueue>> queue_;
    std::unique_ptr<LogWriter> log_;  // the writer thread's, once it runs
    std::string folder_, error_;
    std::thread writer_;

    le::net::MoldReceiver rx_;
    RecorderOutcome outcome_ = RecorderOutcome::Running;
    bool dropping_ = false;
    std::uint64_t resume_at_ = 0;  // dropping: the first message we did not keep
    std::uint64_t resumed_at_ = 0, end_at_ = 0;
    std::uint64_t now_ = 0, last_good_ = 0;
    std::uint64_t stuck_at_ = 0, stuck_since_ = 0, last_try_ = 0;
    std::unique_ptr<le::SnapshotClient> client_;
    Stats stats_;
    le::Histogram packet_to_queue_;

    alignas(le::kNoShare) std::atomic<std::uint64_t> written_{1}, durable_{1};
    std::atomic<bool> stop_writer_{false}, failed_{false};
};

}  // namespace qb
