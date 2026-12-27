// The log on disk: its format, what damage does to it, and what a power failure
// leaves behind.
#include <gtest/gtest.h>
#include <sys/syscall.h>

#include <fstream>
#include <map>
#include <set>

#include "recorder_rig.hpp"

// --- a disk that forgets ---
// These replace the C library's functions in this program. They note how much of
// each file is really on the disk, which is all that a power failure would leave.
namespace {
struct Disk {
    std::map<std::string, std::uint64_t> bytes;  // of each file
    std::set<std::string> names;                 // files that their folder knows about
};
Disk* g_disk = nullptr;
bool g_broken = false;  // writes go wrong: the kernel says so once, and forgets
int note_flush(int fd) {
    if (std::exchange(g_broken, false)) {
        (void)::syscall(SYS_fdatasync, fd);
        errno = EIO;
        return -1;
    }
    if (g_disk == nullptr) return 0;
    const auto path = std::filesystem::read_symlink("/proc/self/fd/" + std::to_string(fd));
    if (!std::filesystem::is_directory(path)) {
        g_disk->bytes[path.string()] = std::filesystem::file_size(path);
        return 0;
    }
    std::erase_if(g_disk->names, [&](const auto& n) { return n.starts_with(path.string() + "/"); });
    for (const auto& f : std::filesystem::directory_iterator(path)) g_disk->names.insert(f.path());
    return 0;
}
// How much of a file the kernel would show us from memory, without a look at the disk.
std::size_t pages_in_memory(const std::string& path) {
    const qb::MappedFile file(path);
    std::vector<unsigned char> in((file.size() + 4095) / 4096);
    EXPECT_EQ(::mincore(const_cast<std::uint8_t*>(file.data()), file.size(), in.data()), 0);
    return static_cast<std::size_t>(
        std::count_if(in.begin(), in.end(), [](unsigned char c) { return c & 1; }));
}
}  // namespace
extern "C" int fdatasync(int fd) { return note_flush(fd); }
extern "C" int fsync(int fd) { return note_flush(fd); }

namespace {
using namespace qb;
namespace fs = std::filesystem;
const auto kSession = rig::session_name("0000000001");

std::vector<std::uint8_t> bytes_of(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void put(const fs::path& p, std::span<const std::uint8_t> b) {
    std::ofstream(p, std::ios::binary)
        .write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}
void add(LogWriter& w, const rig::Truth& t, std::uint64_t n) {
    for (; n != 0; --n) w.message(t[w.next()].data(), t[w.next()].size());
}
const rig::Truth& truth() {
    static const rig::Truth t(3, 1);
    return t;
}
void expect_first(const std::string& folder, std::uint64_t n) {
    const auto c = rig::compare(folder, truth());
    EXPECT_EQ(c.messages, n);
    EXPECT_EQ(c.wrong, 0U);
    EXPECT_EQ(c.log.at.next, n + 1);
    EXPECT_FALSE(c.log.damaged());
}

TEST(RecorderLog, WhatGoesInComesOut) {
    const rig::TempFolder tmp("roundtrip");
    const std::string log = tmp / "log";
    {
        LogWriter w(log, kSession);
        add(w, truth(), 1000);
        EXPECT_EQ(w.durable(), 1U);  // written is not logged
        w.sync();
        EXPECT_EQ(w.durable(), 1001U);
    }
    expect_first(log, 1000);
    LogWriter w(log, kSession);
    EXPECT_EQ(w.next(), 1001U);
    add(w, truth(), 500);
    w.end();
    w.sync();
    const auto c = rig::compare(log, truth());
    EXPECT_EQ(c.messages, 1500U);
    EXPECT_TRUE(c.log.at.ended);
}
TEST(RecorderLog, FormatIsFixed) {  // a change here makes old logs unreadable
    std::vector<std::uint8_t> r;
    wal::append_record(r, wal::Kind::Message, 7, reinterpret_cast<const std::uint8_t*>("abc"), 3);
    ASSERT_EQ(r.size(), 19U);
    EXPECT_EQ(wal::load<std::uint32_t>(r.data()), crc32c_simple(r.data() + 4, 15));
    const std::vector<std::uint8_t> rest(r.begin() + 4, r.end());
    EXPECT_EQ(rest, (std::vector<std::uint8_t>{3, 0, 1, 0, 7, 0, 0, 0, 0, 0, 0, 0, 'a', 'b', 'c'}));
}
TEST(RecorderLog, SplitsIntoSegments) {
    const rig::TempFolder tmp("segments");
    const std::string log = tmp / "log";
    for (int run = 0; run < 3; ++run) {
        LogWriter w(log, kSession, 5'000);
        add(w, truth(), 400);
        w.sync();
    }
    expect_first(log, 1200);
    EXPECT_GT(read_log(log).files.size(), 10U);
}
TEST(RecorderLog, OneWriterAtATime) {
    const rig::TempFolder tmp("lock");
    LogWriter w(tmp / "log", kSession);
    EXPECT_THROW(LogWriter(tmp / "log", kSession), std::system_error);
}
TEST(RecorderLog, KeepsOffTheLogOfAnotherRun) {
    const rig::TempFolder tmp("session");
    {
        LogWriter w(tmp / "log", kSession);
        add(w, truth(), 10);
        w.sync();
    }
    EXPECT_THROW(LogWriter(tmp / "log", rig::session_name("0000000002")), std::runtime_error);
    expect_first(tmp / "log", 10);
}

// Cut the file at every byte of its last three records: only whole records count.
TEST(RecorderLog, TornAtEveryByte) {
    const rig::TempFolder tmp("torn");
    const std::string log = tmp / "log";
    std::vector<std::size_t> ends;  // file size after each message
    {
        LogWriter w(log, kSession);
        for (int i = 0; i < 50; ++i) {
            add(w, truth(), 1);
            w.sync();
            ends.push_back(fs::file_size(log + "/" + wal::segment_name(1)));
        }
    }
    const fs::path file = log + "/" + wal::segment_name(1);
    const auto whole = bytes_of(file);
    for (std::size_t cut = ends[46]; cut <= whole.size(); ++cut)
        for (const bool zeros : {false, true}) {  // some file systems leave zeros
            auto torn = whole;
            torn.resize(cut);
            if (zeros) torn.resize(whole.size());
            put(file, torn);
            const auto good = static_cast<std::uint64_t>(
                std::upper_bound(ends.begin(), ends.end(), cut) - ends.begin());
            LogWriter w(log, kSession);
            ASSERT_EQ(w.next(), good + 1) << cut << zeros;
            add(w, truth(), 50 - good);  // the exchange sends the rest again
            w.sync();
            ASSERT_EQ(bytes_of(file), whole);
        }
}
// ... and at every byte of a segment's header, which a crash can leave half written.
TEST(RecorderLog, TornHeader) {
    const rig::TempFolder tmp("header");
    const std::string log = tmp / "log";
    std::uint64_t first = 0;
    {
        LogWriter w(log, kSession, 1'000);
        while (read_log(log).files.size() < 3) add(w, truth(), 1);
        first = w.next() - 1;  // this one opened the third segment
    }
    const fs::path file = log + "/" + wal::segment_name(first);
    const auto header = bytes_of(file);
    ASSERT_EQ(header.size(), wal::kSegmentHeader);
    for (std::size_t cut = 0; cut < header.size(); ++cut) {
        put(file, std::span(header).first(cut));
        LogWriter w(log, kSession, 1'000);
        ASSERT_EQ(w.next(), first);
        add(w, truth(), 1);
        w.sync();
        ASSERT_EQ(std::ranges::mismatch(bytes_of(file), header).in2, header.end());
        expect_first(log, first);
    }
}
// One flipped bit anywhere: everything before that record stays, nothing false
// comes out, and what was cut is kept in another file.
TEST(RecorderLog, FlippedBits) {
    const rig::TempFolder tmp("bits");
    const std::string log = tmp / "log";
    {
        LogWriter w(log, kSession, 4'000);
        add(w, truth(), 300);
        w.sync();
    }
    std::mt19937_64 rng(11);
    const auto files = read_log(log).files;
    ASSERT_GT(files.size(), 3U);
    for (int round = 0; round < 400; ++round) {
        const std::string copy = tmp / "copy";
        fs::remove_all(copy);
        fs::copy(log, copy);
        const std::size_t which = rng() % files.size();
        const fs::path victim = copy / files[which].filename();
        auto b = bytes_of(victim);
        const std::size_t at = rng() % b.size();
        b[at] ^= static_cast<std::uint8_t>(1U << (rng() % 8));
        put(victim, b);
        std::uint64_t total = 0, kept = 0;
        for (const auto& f : fs::directory_iterator(copy)) total += f.file_size();
        std::uint64_t next = 0;
        {
            LogWriter w(copy, kSession, 4'000);
            next = w.next();
            EXPECT_GE(w.recovery().cut_files, files.size() - which);
        }
        // The damaged record is the first one that is missing.
        EXPECT_LE(next, 300U);
        EXPECT_GE(next, std::stoull(files[which].stem().string()));
        for (const auto& f : fs::directory_iterator(copy)) kept += f.file_size();
        EXPECT_GE(kept, total);  // the cut parts are still there
        const auto c = rig::compare(copy, truth());
        EXPECT_EQ(c.wrong, 0U);
        EXPECT_EQ(c.messages, next - 1);
        LogWriter w(copy, kSession, 4'000);
        add(w, truth(), 301 - next);
        w.sync();
        expect_first(copy, 300);
    }
}
// A record out of order is damage as well, even if its checksum is right.
TEST(RecorderLog, NumbersMustFollow) {
    for (const std::uint64_t second : {1ULL, 3ULL, 0ULL}) {
        std::vector<std::uint8_t> b;
        wal::append_record(b, wal::Kind::Message, 1, nullptr, 0);
        const std::size_t first = b.size();
        wal::append_record(b, wal::Kind::Message, second, nullptr, 0);
        wal::Position at;
        EXPECT_EQ(wal::read_records(b.data(), b.size(), at, [](const wal::Record&) {}), first);
        EXPECT_EQ(at.next, 2U);
    }
}
// A snapshot counts only when all of it is there.
TEST(RecorderLog, HalfASnapshotIsNone) {
    std::vector<std::uint8_t> b;
    std::vector<std::size_t> ends;
    const std::uint8_t m[3] = {1, 2, 3};
    const auto end = [&] { ends.push_back(b.size()); };
    wal::append_record(b, wal::Kind::Message, 1, m, 3), end();
    wal::append_hole(b, 2, 10, 3), end();
    for (int i = 0; i < 3; ++i) wal::append_record(b, wal::Kind::State, 10, m, 3), end();
    wal::append_record(b, wal::Kind::Message, 10, m, 3), end();
    for (std::size_t n = 0; n <= b.size(); ++n) {
        wal::Position at;
        const std::size_t keep = wal::read_records(b.data(), n, at, [](const wal::Record&) {});
        const std::size_t want = n < ends[0]   ? 0
                                 : n < ends[4] ? ends[0]
                                 : n < ends[5] ? ends[4]
                                               : ends[5];
        const std::uint64_t next = n < ends[0] ? 1 : n < ends[4] ? 2 : n < ends[5] ? 10 : 11;
        ASSERT_EQ(keep, want) << n;
        ASSERT_EQ(at.next, next) << n;
    }
}

// The promise itself. Random writes and flushes, and the power goes at random
// moments, sometimes with a piece of what the kernel still had in its hands:
// every message that was reported as logged must be there.
TEST(RecorderLog, PowerFailureLosesNothingLogged) {
    std::mt19937_64 rng(5);
    const rig::TempFolder tmp("power");
    std::uint64_t failures = 0, lost_unlogged = 0;
    for (int life = 0; life < 60; ++life) {
        const std::string log = tmp / ("log" + std::to_string(life));
        Disk disk;
        for (int crash = 0; crash < 5; ++crash) {
            std::uint64_t logged = 0, next = 0;
            g_disk = &disk;
            {
                LogWriter w(log, kSession, 1'000 + rng() % 20'000);
                logged = w.durable();
                for (std::uint64_t i = rng() % 30; i != 0; --i) {
                    add(w, truth(), std::min(rng() % 200, truth().count() - w.next()));
                    if (const auto what = rng() % 3; what == 0) w.sync();
                    else if (what == 1) w.write();
                }
                logged = w.durable();
                next = w.next();
            }
            g_disk = nullptr;
            // Power off. Keep what was flushed, and maybe a part of the rest.
            for (const auto& f : read_log(log).files) {
                const std::uint64_t size = fs::file_size(f), safe = disk.bytes[f];
                if (!disk.names.contains(f) && rng() % 2) fs::remove(f);
                else fs::resize_file(f, safe + rng() % (size - safe + 1));
            }
            const auto c = rig::compare(log, truth());
            ASSERT_GE(c.log.at.next, logged) << "life " << life << " crash " << crash;
            ASSERT_LE(c.log.at.next, next);
            ASSERT_EQ(c.wrong, 0U);
            ASSERT_EQ(c.messages, c.log.at.next - 1);
            lost_unlogged += next - c.log.at.next;
            ++failures;
        }
    }
    EXPECT_EQ(failures, 300U);
    EXPECT_GT(lost_unlogged, 1000U);  // otherwise this tested nothing
}
// After a failed flush the kernel keeps showing the bytes that never reached the
// disk, and the next flush succeeds. So the next start must not read them from memory.
TEST(RecorderLog, AFailedFlushIsNotReadBackFromMemory) {
    const rig::TempFolder tmp("eio");
    const std::string log = tmp / "log", file = log + "/" + wal::segment_name(1);
    {
        LogWriter w(log, kSession);
        add(w, truth(), 1000);
        w.sync();
        add(w, truth(), 1000);
        g_broken = true;
        EXPECT_THROW(w.sync(), std::system_error);
        EXPECT_EQ(w.durable(), 1001U);
    }
    EXPECT_EQ(pages_in_memory(file), 0U);
    // The same when it goes wrong while a log is opened again.
    g_broken = true;
    EXPECT_THROW(LogWriter(log, kSession), std::system_error);
    EXPECT_EQ(pages_in_memory(file), 0U);
}
// The names of all new folders must reach the disk, not only the last one.
TEST(RecorderLog, NewFoldersSurviveAPowerFailure) {
    const rig::TempFolder tmp("folders");
    Disk disk;
    g_disk = &disk;
    { const LogWriter w(tmp / "a/b/log/", kSession); }
    g_disk = nullptr;
    for (const char* name : {"a", "a/b", "a/b/log"}) EXPECT_TRUE(disk.names.contains(tmp / name));
}
// However small the segments are, each holds at least one message.
TEST(RecorderLog, SegmentsOfNoSize) {
    const rig::TempFolder tmp("nosize");
    LogWriter w(tmp / "log", kSession, 0);
    add(w, truth(), 5);
    w.sync();
    expect_first(tmp / "log", 5);
}
}  // namespace
