// The log reader against any bytes at all. It must never read past the end, must
// stop at the first bad record, and what it keeps must read the same again.
#include <cstdlib>

#include "qb/recorder/wal_format.hpp"

namespace {
using namespace qb;

std::uint64_t check(const std::uint8_t* p, std::size_t n) {
    const auto read = [&](std::size_t size, wal::Position& at) {
        return wal::read_records(p, size, at, [&](const wal::Record& r) {
            if (r.data < p || r.data + r.len > p + size) std::abort();
        });
    };
    wal::Position all, again;
    const std::size_t keep = read(n, all);
    if (keep > n || read(keep, again) != keep) std::abort();
    if (again.next != all.next || again.ended != all.ended) std::abort();
    le::net::MoldSession session;
    (void)wal::read_segment_header(p, n, session);
    return all.next;
}
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    (void)check(data, size);
    // Random bytes hardly ever have a right checksum. So also take them as
    // instructions for making records that do, in any order: 3 bytes each.
    std::vector<std::uint8_t> log;
    std::uint64_t seq = 1;
    for (std::size_t i = 0; i + 3 <= size; i += 3) {
        const auto kind = static_cast<wal::Kind>(data[i] % 6);
        seq += static_cast<std::uint64_t>(data[i + 1] % 4) - 1;
        if (kind == wal::Kind::Hole)
            wal::append_hole(log, seq - data[i + 2] % 3, seq, data[i + 2] % 4);
        else wal::append_record(log, kind, seq, data, std::min<std::size_t>(size, data[i + 2]));
    }
    (void)check(log.data(), log.size());
    return 0;
}
