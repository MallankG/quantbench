#pragma once
// Turns Nasdaq's ITCH 5.0 messages into Events, using LatencyEngine's parser.
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <stdexcept>
#include <utility>
#include <string>
#include <vector>

#include "le/itch/codec.hpp"
#include "qb/common/event.hpp"

namespace qb {

struct ItchCounts {
    std::uint64_t messages = 0;  // every message read; the next seq
    std::uint64_t events = 0;    // passed on
    std::uint64_t skipped = 0;   // valid, but no use to us (such as short sale rules)
    std::uint64_t bad = 0;       // must stay 0 on a file we trust
};

// Feed it one message at a time. Calls on_event(locate, const Event&) and
// on_symbol(locate, ticker). System events use locate 0. `seq` counts EVERY
// message, so rows can be put back exactly where they were in the file.
template <class OnEvent, class OnSymbol>
class ItchDecoder {
public:
    ItchDecoder(OnEvent on_event, OnSymbol on_symbol)
        : on_event_(std::move(on_event)), on_symbol_(std::move(on_symbol)) {}

    void message(const std::uint8_t* m, std::size_t len) {
        e_ = Event{};
        e_.seq = counts_.messages++;
        sent_ = false;
        if (le::itch::parse(m, len, *this) != le::itch::ParseResult::Ok) {
            ++counts_.bad;
            return;
        }
        if (!sent_) {
            ++counts_.skipped;
            return;
        }
        ++counts_.events;
        on_event_(e_.type == EventType::System ? le::SymbolId{0}
                                               : le::itch::load_be<std::uint16_t>(m + 1),
                  static_cast<const Event&>(e_));
    }
    // A buffer of messages, each after its 2-byte big-endian length. Returns the
    // bytes used: a message that is cut off at the end is left alone.
    std::size_t buffer(const std::uint8_t* p, std::size_t n) {
        std::size_t at = 0;
        while (n - at >= 2) {
            const std::size_t len = le::itch::load_be<std::uint16_t>(p + at);
            if (n - at < 2 + len) break;
            message(p + at + 2, len);
            at += 2 + len;
        }
        return at;
    }
    const ItchCounts& counts() const noexcept { return counts_; }

    // --- le::itch::parse callbacks ---
    void on_system(char c, std::uint64_t ts) { set(EventType::System, ts), e_.code = c; }
    void on_trading_action(le::SymbolId, char s, std::uint64_t ts) {
        set(EventType::Action, ts), e_.code = s;
    }
    void on_directory(le::SymbolId s, const char* stock8) {
        std::string name(stock8, 8);
        name.erase(name.find_last_not_of(' ') + 1);
        on_symbol_(s, static_cast<const std::string&>(name));
    }
    void on_add(le::SymbolId, OrderId id, Side side, le::Qty q, Price p, std::uint64_t ts) {
        set(EventType::Add, ts);
        e_.order_id = id, e_.qty = q, e_.price = p;
        e_.side = static_cast<std::uint8_t>(side);
    }
    void on_execute(OrderId id, le::Qty q, std::uint64_t ts) {
        set(EventType::Execute, ts), e_.order_id = id, e_.qty = q;
    }
    void on_execute_at(OrderId id, le::Qty q, Price p, bool printable, std::uint64_t match,
                       std::uint64_t ts) {
        set(EventType::ExecuteAt, ts);
        e_.order_id = id, e_.qty = q, e_.price = p, e_.flag = printable, e_.aux = match;
    }
    void on_cancel(OrderId id, le::Qty q, std::uint64_t ts) {
        set(EventType::Cancel, ts), e_.order_id = id, e_.qty = q;
    }
    void on_delete(OrderId id, std::uint64_t ts) { set(EventType::Delete, ts), e_.order_id = id; }
    void on_replace(OrderId id, OrderId to, le::Qty q, Price p, std::uint64_t ts) {
        set(EventType::Replace, ts), e_.order_id = id, e_.aux = to, e_.qty = q, e_.price = p;
    }
    void on_trade(le::SymbolId, Side side, le::Qty q, Price p, std::uint64_t match,
                  std::uint64_t ts) {
        set(EventType::Hidden, ts), e_.qty = q, e_.price = p, e_.aux = match;
        e_.side = static_cast<std::uint8_t>(side);
    }
    void on_cross(le::SymbolId, std::uint64_t q, Price p, char type, std::uint64_t match,
                  std::uint64_t ts) {
        set(EventType::Cross, ts), e_.qty = q, e_.price = p, e_.code = type, e_.aux = match;
    }

private:
    void set(EventType t, std::uint64_t ts) {
        e_.type = t, e_.ts = ts, sent_ = true;
    }
    OnEvent on_event_;
    OnSymbol on_symbol_;
    ItchCounts counts_;
    Event e_;
    bool sent_ = false;
};

// A file, read through the page cache without copying it.
class MappedFile {
public:
    explicit MappedFile(const std::string& path) {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st {};
        if (fd < 0 || fstat(fd, &st) != 0) {
            if (fd >= 0) ::close(fd);
            throw std::runtime_error("cannot open " + path);
        }
        size_ = static_cast<std::size_t>(st.st_size);
        if (size_ > 0) {
            void* p = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd, 0);
            if (p != MAP_FAILED) data_ = static_cast<const std::uint8_t*>(p);
        }
        ::close(fd);
        if (size_ > 0 && !data_) throw std::runtime_error("cannot map " + path);
    }
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& o) noexcept
        : data_(std::exchange(o.data_, nullptr)), size_(std::exchange(o.size_, 0)) {}
    ~MappedFile() {
        if (data_) munmap(const_cast<std::uint8_t*>(data_), size_);
    }
    const std::uint8_t* data() const noexcept { return data_; }
    std::size_t size() const noexcept { return size_; }
    void will_read_in_order() const noexcept {
        if (data_) madvise(const_cast<std::uint8_t*>(data_), size_, MADV_SEQUENTIAL);
    }

private:
    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
};

// All events of one stock, for tests and small days.
inline std::vector<Event> events_of(const std::uint8_t* p, std::size_t n, std::string_view ticker) {
    std::vector<Event> out;
    le::SymbolId want = 0;
    ItchDecoder d([&](le::SymbolId s, const Event& e) { if (s == want && want) out.push_back(e); },
                  [&](le::SymbolId s, const std::string& t) { if (t == ticker) want = s; });
    d.buffer(p, n);
    return out;
}

}  // namespace qb
