#pragma once
// Shared by the recorder's tests and its benchmark: the sending side of an
// exchange that sends a day we know, so that a log can be compared with the truth.
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <random>
#include <span>

#include "le/demo/replay.hpp"
#include "qb/recorder/recorder.hpp"

namespace rig {
using namespace le;

inline std::uint16_t free_port() { return net::local_port(net::udp_receiver({"127.0.0.1", 0})); }

// A folder of its own for each test program, gone at the end.
class TempFolder {
public:
    explicit TempFolder(const std::string& name)
        : path_((std::filesystem::temp_directory_path() / "recorder" /
                 (std::to_string(::getpid()) + "_" + name))
                    .string()) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    ~TempFolder() { std::filesystem::remove_all(path_); }
    std::string operator/(const std::string& name) const { return path_ + "/" + name; }

private:
    std::string path_;
};

// The messages of a made-up day. Numbers start at 1, as on the feed. Behind the
// last one it starts over, for benchmarks that need more.
class Truth {
public:
    explicit Truth(std::uint64_t seed, unsigned minutes) : bytes_(demo::make_day(seed, minutes)) {
        for (std::size_t at = 0; at + 2 <= bytes_.size(); at += 2 + len_at(at)) at_.push_back(at);
    }
    std::uint64_t count() const { return at_.size(); }
    std::span<const std::uint8_t> operator[](std::uint64_t seq) const {
        const std::size_t at = at_[(seq - 1) % at_.size()];
        return {bytes_.data() + at + 2, len_at(at)};
    }
    const std::vector<std::uint8_t>& bytes() const { return bytes_; }

private:
    std::size_t len_at(std::size_t at) const { return itch::load_be<std::uint16_t>(&bytes_[at]); }
    std::vector<std::uint8_t> bytes_;
    std::vector<std::size_t> at_;
};

inline net::MoldSession session_name(const char* ten) {
    net::MoldSession s;
    std::memcpy(s.data(), ten, 10);
    return s;
}

struct Addresses {
    net::Endpoint a{"127.0.0.1", free_port()}, b{"127.0.0.1", free_port()};
    net::Endpoint retransmit{"127.0.0.1", free_port()};
};

// Sends the day in MoldUDP64 packets on two feeds, answers requests for lost
// messages from a history of limited size, and loses packets when told to.
class FeedServer {
public:
    std::function<bool(char feed, std::uint64_t packet)> lose = [](char, std::uint64_t) {
        return false;
    };
    bool answering = true;
    std::uint64_t requests = 0;
    std::uint64_t total;  // messages to send, normally the whole day once

    FeedServer(const Truth& truth, const Addresses& to, const char* session = "0000000001",
               std::uint64_t history = ~0ULL)
        : total(truth.count()),
          truth_(&truth),
          history_(history),
          session_(session_name(session)),
          out_(session_),
          a_(net::udp_sender(to.a)),
          b_(net::udp_sender(to.b)),
          retransmit_(net::udp_receiver(to.retransmit)) {}

    void also_send_to(const net::Endpoint& e) { more_.push_back(net::udp_sender(e)); }

    std::uint64_t next() const { return next_; }
    bool done() const { return next_ > total; }
    void send(std::uint64_t messages) {
        const auto wire = [this](const std::uint8_t* p, std::size_t n) { packet(p, n); };
        for (; messages != 0 && !done(); --messages, ++next_)
            out_.add((*truth_)[next_].data(), (*truth_)[next_].size(), wire);
        out_.flush(wire);
    }
    void heartbeat() { control(0); }
    void close() { control(net::kMoldEnd); }

    void answer() {
        std::uint8_t req[64];
        sockaddr_in from{};
        socklen_t from_len = sizeof from;
        while (::recvfrom(retransmit_.get(), req, sizeof req, 0, reinterpret_cast<sockaddr*>(&from),
                          &from_len) == net::kMoldHeader) {
            const auto h = net::read_mold_header(req);
            const std::uint64_t oldest = next_ > history_ ? next_ - history_ : 1;
            if (!answering || h.session != session_ || h.sequence < oldest || h.sequence >= next_)
                continue;
            ++requests;
            net::MoldPacketizer out(session_, h.sequence);
            const auto wire = [&](const std::uint8_t* p, std::size_t n) {
                (void)::sendto(retransmit_.get(), p, n, 0, net::as_sockaddr(from), from_len);
            };
            for (std::uint64_t s = h.sequence; s < std::min(h.sequence + h.count, next_); ++s)
                out.add((*truth_)[s].data(), (*truth_)[s].size(), wire);
            out.flush(wire);
        }
    }

private:
    void control(std::uint16_t count) {
        out_.control(count, [this](const std::uint8_t* p, std::size_t n) { packet(p, n); });
    }
    void packet(const std::uint8_t* p, std::size_t n) {
        ++packets_;
        if (!lose('a', packets_)) net::udp_send(a_, p, n);
        if (!lose('b', packets_)) net::udp_send(b_, p, n);
        for (const auto& fd : more_) net::udp_send(fd, p, n);
    }
    const Truth* truth_;
    std::uint64_t history_;
    net::MoldSession session_;
    net::MoldPacketizer out_;
    net::Fd a_, b_, retransmit_;
    std::vector<net::Fd> more_;
    std::uint64_t next_ = 1, packets_ = 0;
};

inline qb::RecorderConfig config_for(const Addresses& at, const std::string& log) {
    qb::RecorderConfig cfg;
    cfg.feed_a = at.a;
    cfg.feed_b = at.b;
    cfg.retransmit = at.retransmit;
    cfg.log = log;
    cfg.sync_ns = 1'000'000;
    return cfg;
}

// How a log compares with the messages that were sent.
struct Comparison {
    qb::LogExtent log;
    std::uint64_t messages = 0;  // in the log
    std::uint64_t wrong = 0;     // not the bytes that were sent under this number
};
inline Comparison compare(const std::string& folder, const Truth& truth) {
    Comparison c;
    c.log = qb::read_log(folder, [&](const qb::wal::Record& r) {
        if (r.kind != qb::wal::Kind::Message) return;
        ++c.messages;
        c.wrong += !std::ranges::equal(truth[r.seq], std::span(r.data, r.len));
    });
    return c;
}

// Turns the crank of everybody until `ok`. False after 30 seconds.
template <class Ok, class Step>
bool until(Ok&& ok, Step&& step) {
    const std::uint64_t limit = mono_ns() + 30'000'000'000;
    while (!ok()) {
        if (mono_ns() > limit) return false;
        step();
    }
    return true;
}
template <class R>
bool until_over(R& r, FeedServer& feed, std::uint64_t batch = 50) {
    return until([&] { return r.outcome() != qb::RecorderOutcome::Running; },
                 [&] {
                     feed.send(batch);
                     if (feed.done()) feed.close();
                     feed.answer();
                     r.poll();
                 });
}
// Records up to message `from`, stays down until `to`, and comes back when the
// exchange has long forgotten the messages in between. Returns the log's folder.
inline std::string record_with_a_hole(const Truth& truth, const std::string& log,
                                      std::uint64_t from, std::uint64_t to) {
    const Addresses at;
    FeedServer feed(truth, at, "0000000001", 1000);
    SnapshotConfig sc;
    sc.feed_a = sc.feed_b = {"127.0.0.1", 0};
    sc.retransmit = at.retransmit;
    SnapshotServer service(sc);
    feed.also_send_to({"127.0.0.1", service.feed_a_port()});
    qb::RecorderConfig cfg = config_for(at, log);
    cfg.give_up_ns = 20'000'000;
    cfg.snapshot = net::Endpoint{"127.0.0.1", service.tcp_port()};
    const auto live = [&](std::uint64_t until_seq, qb::Recorder<>* r) {
        const bool ok = until(
            [&] { return service.expected() == until_seq && (!r || r->expected() == until_seq); },
            [&] {
                feed.send(std::min<std::uint64_t>(50, until_seq - feed.next()));
                feed.heartbeat();
                feed.answer();
                service.poll();
                if (r) r->poll();
            });
        if (!ok) throw std::runtime_error("the rig got stuck");
    };
    if (from > 1) {
        qb::Recorder<> r(cfg);
        live(from, &r);
    }
    live(to, nullptr);
    qb::Recorder<> r(cfg);
    live(to + 1000, &r);
    if (r.stats().snapshots != 1 || !until_over(r, feed)) throw std::runtime_error("no snapshot");
    r.finish();
    return r.folder();
}

// --- kill -9, again and again ---

struct KillReport {
    std::uint64_t kills = 0;
    std::uint64_t while_recording = 0;  // kills after which the log had grown
    std::uint64_t sent = 0;             // messages of the day
    std::uint64_t in_log = 0;           // at the end
    std::uint64_t reported = 0;         // logged, as the killed programs said, all runs together
    std::uint64_t reported_lost = 0;    // must stay 0: reported as logged, not in the log
    std::uint64_t wrong = 0;            // must stay 0: other bytes than were sent
    std::uint64_t refetched = 0;        // sent before a kill, not logged yet, so fetched again
    bool complete = false;              // the whole day, each message exactly once, in order
};

// Runs the recorder in a process of its own while a day is being sent. Kills it
// with SIGKILL at random moments, looks at the log, and starts it again.
template <std::size_t kQueue = 1 << 18>
KillReport run_kills(const Truth& truth, const std::string& log, std::uint64_t kills,
                     std::uint64_t seed, qb::RecorderConfig tweak = {}) {
    std::mt19937_64 rng(seed);
    const Addresses at;
    qb::RecorderConfig cfg = config_for(at, log);
    cfg.sync_ns = tweak.sync_ns;
    cfg.segment_bytes = tweak.segment_bytes;
    FeedServer feed(truth, at);
    // Each feed loses one packet in ten, so about one in a hundred on both.
    feed.lose = [&rng](char, std::uint64_t) { return rng() % 10 == 0; };

    // The child says here what it holds for logged. Survives its death.
    void* page = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) net::throw_errno("mmap");
    auto* reported = new (page) std::atomic<std::uint64_t>(1);
    const auto start = [&] {
        const pid_t pid = ::fork();
        if (pid != 0) return pid;
        qb::Recorder<kQueue> r(cfg);
        while (r.outcome() == qb::RecorderOutcome::Running) {
            if (!r.poll()) std::this_thread::sleep_for(std::chrono::microseconds(50));
            reported->store(r.durable());
        }
        r.finish();
        ::_exit(0);
    };
    KillReport out;
    const std::string folder = log + "/0000000001";
    std::uint64_t logged_before = 1;
    const std::uint64_t per_life = truth.count() / (kills + 1) + 1;
    for (; out.kills < kills; ++out.kills) {
        const pid_t pid = start();
        // One in four dies at any moment, perhaps while it starts. The others die
        // when they have logged something, however slow this machine is today.
        const std::uint64_t enough =
            rng() % 4 == 0 ? 0 : logged_before + 1 + rng() % (per_life / 2);
        const std::uint64_t give_up = mono_ns() + 5'000'000'000;
        const std::uint64_t die_at = mono_ns() + rng() % 20'000'000;
        const std::uint64_t until = feed.next() + per_life;
        while (mono_ns() < die_at || (reported->load() < enough && mono_ns() < give_up)) {
            if (feed.next() < until) feed.send(1 + rng() % 100);
            else feed.heartbeat();
            feed.answer();
            std::this_thread::sleep_for(std::chrono::microseconds(rng() % 200));
        }
        while (feed.next() < until && !feed.done()) feed.send(100);  // too fast for a dying one
        ::kill(pid, SIGKILL);
        ::waitpid(pid, nullptr, 0);
        const std::uint64_t said = reported->load();
        out.reported += said - 1;
        if (!std::filesystem::exists(folder)) continue;  // died before its first packet
        const Comparison c = compare(folder, truth);
        out.while_recording += c.log.at.next > logged_before;
        logged_before = c.log.at.next;
        out.wrong += c.wrong;
        if (c.log.at.next < said) out.reported_lost += said - c.log.at.next;
        out.refetched += feed.next() - std::min(feed.next(), c.log.at.next);
    }
    const pid_t pid = start();
    const std::uint64_t limit = mono_ns() + 60'000'000'000;
    while (::waitpid(pid, nullptr, WNOHANG) == 0) {
        if (mono_ns() > limit) ::kill(pid, SIGKILL);
        feed.send(100);
        if (feed.done()) feed.close();
        feed.answer();
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    munmap(page, 4096);
    const Comparison c = compare(folder, truth);
    out.sent = truth.count();
    out.in_log = c.messages;
    out.wrong += c.wrong;
    out.complete = c.log.at.ended && !c.log.damaged() && c.log.holes == 0 &&
                   c.messages == truth.count() && c.log.at.next == truth.count() + 1;
    return out;
}

}  // namespace rig
