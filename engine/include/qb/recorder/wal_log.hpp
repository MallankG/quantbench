#pragma once
// The log as a folder of files: reading it, repairing it after a crash, and
// adding to it. The record format is in wal_format.hpp.
//
// The promise, and the only one: a message is LOGGED once sync() has returned
// with its number below durable(). Nothing that is logged gets lost, not by a
// crash of this program, and not by a power failure if the disk tells the truth
// about fdatasync. Whatever came after the last sync() may be gone, and the
// recorder fetches it again.
#include <algorithm>
#include <filesystem>
#include <optional>

#include "le/exchange/snapshot.hpp"
#include "qb/ingest/itch_reader.hpp"  // MappedFile
#include "qb/recorder/wal_format.hpp"
#include "qb/tickdb/files.hpp"

namespace qb {

// What read_log() found.
struct LogExtent {
    le::net::MoldSession session{};
    wal::Position at;
    std::vector<std::filesystem::path> files;  // all segments, in order
    std::size_t good_files = 0;                // files before this one are good from start to end
    std::uint64_t keep = 0;     // bytes to keep of files[good_files]; 0 = nothing at all
    std::uint64_t holes = 0;    // snapshots in the log
    std::uint64_t missing = 0;  // messages that those snapshots stand for
    bool damaged() const noexcept { return good_files != files.size(); }
};

// Reads the whole log in order and stops at the first damage. Changes nothing.
template <class F>
LogExtent read_log(const std::string& folder, F&& on_record) {
    LogExtent x;
    for (const auto& f : std::filesystem::directory_iterator(folder))
        if (f.path().extension() == ".wal") x.files.push_back(f.path());
    std::sort(x.files.begin(), x.files.end());  // names have leading zeros
    for (const auto& path : x.files) {
        const MappedFile file(path.string());
        file.will_read_in_order();
        le::net::MoldSession session{};
        const std::uint64_t first = wal::read_segment_header(file.data(), file.size(), session);
        if (x.good_files == 0) x.session = session;
        if (first != x.at.next || session != x.session || x.at.ended) break;
        x.keep =
            wal::kSegmentHeader +
            wal::read_records(file.data() + wal::kSegmentHeader, file.size() - wal::kSegmentHeader,
                              x.at, [&](const wal::Record& r) {
                                  if (r.kind == wal::Kind::Hole) {
                                      ++x.holes;
                                      x.missing += r.seq - wal::load<std::uint64_t>(r.data);
                                  }
                                  on_record(r);
                              });
        if (x.keep != file.size()) break;
        ++x.good_files;
        x.keep = 0;
    }
    return x;
}
inline LogExtent read_log(const std::string& folder) {
    return read_log(folder, [](const wal::Record&) {});
}

// Only one program may write, convert or delete a log at a time. The kernel
// lets go of the lock when the program ends, no matter how.
class LogLock {
public:
    explicit LogLock(const std::string& folder)
        : fd_(Fd::open(folder + "/lock", O_RDWR | O_CREAT)) {
        if (flock(fd_.get(), LOCK_EX | LOCK_NB) != 0)
            throw_errno("log: in use by another program: " + folder);
    }

private:
    Fd fd_;
};

struct LogRecovery {
    std::uint64_t cut_bytes = 0;  // damaged or behind the damage, moved to a .cut file
    std::uint64_t cut_files = 0;
};

// Cuts a log off at its first damaged record. What is cut goes into a .cut file
// next to it: usually it is half a record, but after a disk fault it could be
// the only copy of something. A crash in here is harmless, the next start sees
// the same damage and cuts again.
inline LogRecovery cut_damage(const std::string& folder, const LogExtent& x) {
    namespace fs = std::filesystem;
    LogRecovery r;
    if (!x.damaged()) return r;
    const auto aside = [](const fs::path& p) {
        fs::path to = p;
        for (int i = 0; fs::exists(to += ".cut"); ++i) to = p.string() + "." + std::to_string(i);
        return to;
    };
    // Last file first. So the damage stays the first thing that a next try finds.
    for (std::size_t i = x.files.size(); i-- > x.good_files;) {
        const fs::path& path = x.files[i];
        const std::uint64_t size = fs::file_size(path);
        ++r.cut_files;
        if (i != x.good_files || x.keep == 0) {
            r.cut_bytes += size;
            fs::rename(path, aside(path));
            continue;
        }
        r.cut_bytes += size - x.keep;
        const Fd fd = Fd::open(path.string(), O_RDWR);
        const Fd copy = Fd::open(aside(path).string(), O_WRONLY | O_CREAT | O_EXCL);
        {
            const MappedFile all(path.string());
            write_all(copy, {all.data() + x.keep, all.size() - x.keep});
        }
        sync_file(copy);
        if (::ftruncate(fd.get(), static_cast<off_t>(x.keep)) != 0)
            throw_errno("log: cannot cut " + path.string());
        sync_file(fd);
    }
    sync_folder(folder);
    return r;
}

// Adds to a log. One thread. Every disk error throws, and then this object is
// finished: after a failed flush nobody can say what is on the disk. Open the
// log again, which reads what really is there.
class LogWriter {
public:
    static constexpr std::size_t kWriteAt = 256 << 10;  // bytes worth a system call

    // Creates the folder, or repairs the log in it and goes on behind it.
    LogWriter(const std::string& folder, const le::net::MoldSession& session,
              std::uint64_t segment_bytes = 256 << 20)
        : folder_(folder),
          session_(session),
          // Room for at least one message: a new file has the name of its first one.
          segment_bytes_(std::max<std::uint64_t>(segment_bytes, wal::kSegmentHeader + 1)) {
        create_folders(folder);
        lock_.emplace(folder);
        const LogExtent found = read_log(folder);
        // Someone else's log, not a damaged one: do not touch it.
        if (found.good_files + (found.keep != 0) != 0 && found.session != session)
            throw std::runtime_error("log: " + folder + " belongs to another run of the exchange");
        recovery_ = cut_damage(folder, found);
        at_ = found.at;
        const std::size_t left = found.good_files + (found.keep != 0);
        if (left == 0) {
            open_segment();
            return;
        }
        const auto& last = found.files[left - 1];
        fd_ = Fd::open(last.string(), O_WRONLY | O_APPEND);
        size_ = std::filesystem::file_size(last);
        // The last run may have died between write and flush. We read its records,
        // but only this makes them safe.
        flush();
    }

    void message(const std::uint8_t* m, std::size_t len) {
        if (LE_UNLIKELY(size_ + buffer_.size() >= segment_bytes_)) next_segment();
        wal::append_record(buffer_, wal::Kind::Message, at_.next, m, len);
        ++at_.next;
        if (buffer_.size() >= kWriteAt) write();
    }
    // The messages before the snapshot are gone: note the hole, keep the snapshot.
    // Always in one segment, so that recovery sees all of it or none.
    void snapshot(const le::SnapshotClient& s) {
        if (size_ + buffer_.size() >= segment_bytes_) next_segment();
        wal::append_hole(buffer_, at_.next, s.info().next, s.info().messages);
        at_.next = s.info().next;
        s.for_each([&](const std::uint8_t* m, std::size_t len) {
            wal::append_record(buffer_, wal::Kind::State, at_.next, m, len);
            if (buffer_.size() >= kWriteAt) write();
        });
    }
    void end() {
        wal::append_record(buffer_, wal::Kind::End, at_.next, nullptr, 0);
        at_.ended = true;
    }

    // Hands everything to the kernel. Survives a crash of this program, but not
    // a power failure, so it does not count as logged.
    void write() {
        write_all(fd_, buffer_);
        size_ += buffer_.size();
        buffer_.clear();
    }
    // Everything so far is on the disk when this returns.
    void sync() {
        write();
        flush();
    }

    std::uint64_t next() const noexcept { return at_.next; }     // the number we want next
    std::uint64_t durable() const noexcept { return durable_; }  // all below it is logged
    std::uint64_t unsynced() const noexcept { return at_.next - durable_; }
    bool ended() const noexcept { return at_.ended; }
    std::uint64_t syncs() const noexcept { return syncs_; }
    const LogRecovery& recovery() const noexcept { return recovery_; }

private:
    void flush() {
        if (::fdatasync(fd_.get()) != 0) {
            const int why = errno;
            // Linux still has the bytes in memory, where they look as if they were on
            // the disk, and the next flush would succeed. Without them, whoever opens
            // the log again reads what the disk really holds.
            (void)::posix_fadvise(fd_.get(), 0, 0, POSIX_FADV_DONTNEED);
            errno = why;
            throw_errno("log: cannot flush");
        }
        ++syncs_;
        durable_ = at_.next;
    }
    LE_COLD void next_segment() {
        sync();  // the old file first, or a power failure could leave a hole in the middle
        open_segment();
    }
    void open_segment() {
        const std::string path = folder_ + "/" + wal::segment_name(at_.next);
        fd_ = Fd::open(path, O_WRONLY | O_CREAT | O_EXCL | O_APPEND);
        const auto h = wal::segment_header(session_, at_.next);
        write_all(fd_, h);
        size_ = h.size();
        flush();
        sync_folder(folder_);
    }

    std::string folder_;
    le::net::MoldSession session_;
    std::uint64_t segment_bytes_;
    std::optional<LogLock> lock_;
    LogRecovery recovery_;
    Fd fd_;
    wal::Position at_;
    std::uint64_t durable_ = 1, size_ = 0, syncs_ = 0;
    std::vector<std::uint8_t> buffer_;
};

}  // namespace qb
