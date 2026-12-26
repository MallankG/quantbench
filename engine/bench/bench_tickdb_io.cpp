// Four ways to read whole tables from disk, one thread, cold and warm.
//   bench_tickdb_io DB DAY OUT.json
// Each way computes the checksum of every 256 KB, as a first read of a table
// does, so all of them touch every byte and must arrive at the same answer.
#include <sys/mman.h>

#include <filesystem>
#include <functional>
#include <memory>

#include "io_ring.hpp"
#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/crc32c.hpp"
#include "tickdb_results.hpp"

namespace {
using namespace qb;
constexpr std::size_t kChunk = 256 * 1024;
constexpr unsigned kDepth = 32;  // reads under way at the same time
constexpr int kRuns = 7;

struct File {
    std::string path;
    std::uint64_t size = 0;
};
using Files = std::vector<File>;

// Independent of the order in which chunks arrive.
std::uint32_t mix(std::uint32_t sum, std::size_t file, std::uint64_t offset, std::uint32_t crc) {
    return sum + crc * static_cast<std::uint32_t>(file * 2'654'435'761U + offset / kChunk * 2 + 1);
}

std::uint32_t read_mapped(const Files& files, int advice) {
    std::uint32_t sum = 0;
    for (std::size_t f = 0; f < files.size(); ++f) {
        const MappedFile m(files[f].path);
        madvise(const_cast<std::uint8_t*>(m.data()), m.size(), advice);
        for (std::uint64_t at = 0; at < m.size(); at += kChunk)
            sum = mix(sum, f, at, crc32c(m.data() + at, std::min<std::size_t>(kChunk, m.size() - at)));
    }
    return sum;
}
std::uint32_t read_plain(const Files& files) {
    std::uint32_t sum = 0;
    std::vector<std::uint8_t> buffer(kChunk);
    for (std::size_t f = 0; f < files.size(); ++f) {
        const Fd fd = Fd::open(files[f].path, O_RDONLY);
        for (std::uint64_t at = 0; at < files[f].size;) {
            const ssize_t n = ::pread(fd.get(), buffer.data(), kChunk, static_cast<off_t>(at));
            if (n <= 0) throw_errno("pread");
            sum = mix(sum, f, at, crc32c(buffer.data(), static_cast<std::size_t>(n)));
            at += static_cast<std::uint64_t>(n);
        }
    }
    return sum;
}
std::uint32_t read_ring(const Files& files) {
    bench::IoRing ring(kDepth);
    std::vector<Fd> open;
    for (const File& f : files) open.push_back(Fd::open(f.path, O_RDONLY));
    std::vector<std::uint8_t> buffers(kChunk * kDepth);
    struct Read {
        std::size_t file;
        std::uint64_t offset;
        std::size_t bytes;
    };
    Read reads[kDepth];
    std::size_t file = 0;
    std::uint64_t offset = 0;
    const auto start_next = [&](unsigned slot) {
        if (file == files.size()) return false;
        const std::size_t bytes = std::min<std::uint64_t>(kChunk, files[file].size - offset);
        reads[slot] = {file, offset, bytes};
        ring.read(open[file].get(), buffers.data() + slot * kChunk, static_cast<unsigned>(bytes),
                  offset, slot);
        offset += bytes;
        if (offset == files[file].size) ++file, offset = 0;
        return true;
    };
    std::uint32_t sum = 0;
    unsigned under_way = 0;
    for (unsigned slot = 0; slot < kDepth; ++slot) under_way += start_next(slot);
    while (under_way > 0) {
        const auto [slot, got] = ring.submit_and_wait();
        const Read& r = reads[slot];
        if (got != static_cast<int>(r.bytes)) throw std::runtime_error("io_uring: a short read");
        sum = mix(sum, r.file, r.offset, crc32c(buffers.data() + slot * kChunk, r.bytes));
        if (!start_next(static_cast<unsigned>(slot))) --under_way;
    }
    return sum;
}

// Asks the kernel to forget OUR files only, and returns the part that it kept.
double drop_from_memory(const Files& files) {
    std::size_t kept = 0, pages = 0;
    for (const File& f : files) {
        const Fd fd = Fd::open(f.path, O_RDONLY);
        ::posix_fadvise(fd.get(), 0, 0, POSIX_FADV_DONTNEED);
        const MappedFile m(f.path);
        std::vector<unsigned char> in_memory((m.size() + 4095) / 4096);
        mincore(const_cast<std::uint8_t*>(m.data()), m.size(), in_memory.data());
        for (const unsigned char p : in_memory) kept += p & 1;
        pages += in_memory.size();
    }
    return static_cast<double>(kept) / static_cast<double>(pages);
}

void run(const std::string& db, const std::string& day, const std::string& out) {
    Files files;
    std::uint64_t total = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(db + "/" + day))
        if (e.is_regular_file() && e.file_size() > 0) {
            files.push_back({e.path().string(), e.file_size()});
            total += e.file_size();
        }
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.path < b.path; });

    struct Way {
        const char *id, *name;
        std::function<std::uint32_t()> read;
        std::vector<double> cold, warm;
    };
    std::vector<Way> ways{
        {"mmap", "memory-mapped", [&] { return read_mapped(files, MADV_NORMAL); }, {}, {}},
        {"mmap-hint", "memory-mapped, telling the kernel to fetch the file ahead",
         [&] { return read_mapped(files, MADV_WILLNEED); }, {}, {}},
        {"pread", "ordinary reads of 256 KB", [&] { return read_plain(files); }, {}, {}},
        {"io-uring", "io_uring, 32 reads of 256 KB at a time", [&] { return read_ring(files); }, {}, {}},
    };
    const std::uint32_t want = read_plain(files);
    double kept = 0;
    for (int i = 0; i < kRuns; ++i)  // in turns, so that a busy moment hits all of them
        for (Way& w : ways)
            for (const bool cold : {true, false}) {
                if (cold) kept = std::max(kept, drop_from_memory(files));
                std::uint32_t got = 0;
                (cold ? w.cold : w.warm).push_back(bench::seconds([&] { got = w.read(); }));
                if (got != want) throw std::runtime_error(std::string(w.id) + " read something else");
            }

    char data[160], settings[240];
    std::snprintf(data, sizeof data, "all %zu tables of %s in the database, %.0f MB", files.size(),
                  day.c_str(), static_cast<double>(total) / 1e6);
    std::snprintf(settings, sizeof settings,
                  "one thread, checksum of every byte, median of %d runs in turns; cold: our files "
                  "dropped from memory first (at most %.1f%% stayed), the disk's host may still cache",
                  kRuns, kept * 100);
    bench::Results results("database", data, settings);
    for (const Way& w : ways)
        for (const bool cold : {true, false})
            results.add(std::string("db-read-") + (cold ? "cold-" : "warm-") + w.id,
                        std::string(cold ? "Reading a day from disk: " : "Reading a day from memory: ") +
                            w.name,
                        "read speed", "GB/s", "higher",
                        static_cast<double>(total) / 1e9 / bench::median(cold ? w.cold : w.warm));
    results.save(out);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: bench_tickdb_io DB DAY OUT.json\n");
        return 2;
    }
    try {
        run(argv[1], argv[2], argv[3]);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
