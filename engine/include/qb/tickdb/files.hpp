#pragma once
// The few file system calls the database needs, with errors as exceptions.
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <utility>

namespace qb {

[[noreturn]] inline void throw_errno(const std::string& what) {
    throw std::system_error(errno, std::generic_category(), what);
}

class Fd {  // closes its file when it goes away
public:
    explicit Fd(int fd = -1) noexcept : fd_(fd) {}
    Fd(Fd&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
    Fd& operator=(Fd&& o) noexcept {
        std::swap(fd_, o.fd_);
        return *this;
    }
    ~Fd() {
        if (fd_ >= 0) ::close(fd_);
    }
    static Fd open(const std::string& path, int flags, mode_t mode = 0644) {
        Fd f(::open(path.c_str(), flags | O_CLOEXEC, mode));
        if (f.fd_ < 0) throw_errno("cannot open " + path);
        return f;
    }
    int get() const noexcept { return fd_; }

private:
    int fd_;
};

inline void write_all(const Fd& f, std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        const ssize_t n = ::write(f.get(), bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) throw_errno("write failed");
        bytes = bytes.subspan(static_cast<std::size_t>(n));
    }
}

// Waits until the disk has it. For a folder that means the names inside it:
// without this, a file can survive a power cut and its name be gone.
inline void sync_file(const Fd& f) {
    if (::fsync(f.get()) != 0) throw_errno("fsync failed");
}
inline void sync_folder(const std::string& path) {
    sync_file(Fd::open(path, O_RDONLY | O_DIRECTORY));
}

// "logs/today/" and "logs/today" both live in "logs".
inline std::string parent_folder(const std::string& folder) {
    auto p = std::filesystem::absolute(folder).lexically_normal();
    if (!p.has_filename()) p = p.parent_path();
    return p.parent_path().string();
}
// Creates a folder, and the missing ones above it, each with its name on the disk.
inline void create_folders(const std::string& folder) {
    if (std::filesystem::exists(folder)) return;
    const std::string parent = parent_folder(folder);
    create_folders(parent);
    std::filesystem::create_directory(folder);
    sync_folder(parent);
}

}  // namespace qb
