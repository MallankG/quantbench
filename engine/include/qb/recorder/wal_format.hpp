#pragma once
// The recorder's log on disk: a "write-ahead log". Records are only ever added
// at the end, so after a crash everything before the damage is still good.
//
// One folder per run of the exchange, one file ("segment") per 256 MB, named
// after the number of its first message:
//
//   segment header (32 bytes): magic[8] | session[10] | zero[2] | first u64 | crc u32
//   then records:              crc u32 | length u16 | kind u8 | zero u8 | seq u64 | payload
//
// All numbers are little-endian, unlike on the wire. `crc` is CRC32C over
// everything behind it in the header or record, so a wrong length, a wrong
// number and a wrong payload are all noticed.
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "le/net/mold_udp.hpp"
#include "qb/tickdb/crc32c.hpp"

namespace qb::wal {

static_assert(std::endian::native == std::endian::little);

enum class Kind : std::uint8_t {
    Message = 1,  // one ITCH message, exactly as it was on the wire
    // Messages up to `seq` - 1 are gone for good, and a snapshot takes their place.
    // Payload: first missing number u64, count u64. `count` State records follow.
    Hole = 2,
    State = 3,  // one ITCH message of that snapshot. `seq` is the same as the Hole's
    End = 4,    // the exchange said that `seq` - 1 was the last message. Nothing follows
};

struct Record {
    std::uint64_t seq = 0;
    Kind kind = Kind::Message;
    std::uint16_t len = 0;
    const std::uint8_t* data = nullptr;
};

inline constexpr std::size_t kRecordHeader = 16;
inline constexpr std::size_t kSegmentHeader = 32;
inline constexpr char kMagic[8] = {'Q', 'B', 'W', 'A', 'L', '0', '1', '\n'};

template <class T>
T load(const std::uint8_t* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
template <class T>
void store(std::uint8_t* p, T v) noexcept {
    std::memcpy(p, &v, sizeof v);
}

inline void append_record(std::vector<std::uint8_t>& out, Kind kind, std::uint64_t seq,
                          const std::uint8_t* data, std::size_t len) {
    const std::size_t at = out.size();
    out.resize(at + kRecordHeader + len);
    std::uint8_t* p = out.data() + at;
    store(p + 4, static_cast<std::uint16_t>(len));
    p[6] = static_cast<std::uint8_t>(kind);
    p[7] = 0;
    store(p + 8, seq);
    if (len != 0) std::memcpy(p + kRecordHeader, data, len);
    store(p, crc32c(p + 4, kRecordHeader - 4 + len));
}
inline void append_hole(std::vector<std::uint8_t>& out, std::uint64_t first_missing,
                        std::uint64_t next, std::uint64_t states) {
    std::uint8_t p[16];
    store(p, first_missing);
    store(p + 8, states);
    append_record(out, Kind::Hole, next, p, sizeof p);
}

inline std::array<std::uint8_t, kSegmentHeader> segment_header(const le::net::MoldSession& session,
                                                               std::uint64_t first) noexcept {
    std::array<std::uint8_t, kSegmentHeader> h{};
    std::memcpy(h.data(), kMagic, 8);
    std::memcpy(h.data() + 8, session.data(), 10);
    store(h.data() + 20, first);
    store(h.data() + 28, crc32c(h.data(), 28));
    return h;
}
// The first message number of this segment, or 0 if this is not a good header.
inline std::uint64_t read_segment_header(const std::uint8_t* p, std::size_t n,
                                         le::net::MoldSession& session) noexcept {
    if (n < kSegmentHeader || std::memcmp(p, kMagic, 8) != 0) return 0;
    if (load<std::uint32_t>(p + 28) != crc32c(p, 28)) return 0;
    std::memcpy(session.data(), p + 8, 10);
    return load<std::uint64_t>(p + 20);
}

// Where a log stands after its last good record.
struct Position {
    std::uint64_t next = 1;  // the message number that must come next
    bool ended = false;      // the End record was there
};

// Reads records until the bytes run out or the first one that is damaged or out
// of order. Calls on_record(const Record&) for each good one. Returns how many
// bytes to keep, and moves `at` to match.
//
// A Hole counts only together with all its State records. If the last one is
// incomplete, on_record has seen a part of it, but the returned size excludes it.
template <class F>
std::size_t read_records(const std::uint8_t* p, std::size_t n, Position& at, F&& on_record) {
    std::size_t keep = 0, pos = 0;
    Position now = at;
    std::uint64_t states_left = 0;
    while (n - pos >= kRecordHeader && !now.ended) {
        const std::uint8_t* r = p + pos;
        const Record rec{load<std::uint64_t>(r + 8), static_cast<Kind>(r[6]),
                         load<std::uint16_t>(r + 4), r + kRecordHeader};
        if (n - pos - kRecordHeader < rec.len) break;
        if (load<std::uint32_t>(r) != crc32c(r + 4, kRecordHeader - 4 + rec.len)) break;
        if (states_left != 0) {
            if (rec.kind != Kind::State || rec.seq != now.next) break;
            --states_left;
        } else if (rec.kind == Kind::Message) {
            if (rec.seq != now.next) break;
            ++now.next;
        } else if (rec.kind == Kind::Hole) {
            if (rec.len != 16 || load<std::uint64_t>(rec.data) != now.next || rec.seq <= now.next)
                break;
            states_left = load<std::uint64_t>(rec.data + 8);
            now.next = rec.seq;
        } else if (rec.kind == Kind::End) {
            if (rec.seq != now.next) break;
            now.ended = true;
        } else {
            break;
        }
        on_record(rec);
        pos += kRecordHeader + rec.len;
        if (states_left == 0) {
            keep = pos;
            at = now;
        }
    }
    return keep;
}

inline std::string segment_name(std::uint64_t first) {
    std::string digits = std::to_string(first);
    return std::string(20 - digits.size(), '0') + digits + ".wal";
}

}  // namespace qb::wal
