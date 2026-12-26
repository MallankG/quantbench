#pragma once
// io_uring without a library: the smallest part that can read files.
//
// The kernel and we share two ring buffers. We write what we want into the
// submission ring, and the kernel writes what is done into the completion ring.
// Many reads can be under way at once, and one system call starts them all.
#include <linux/io_uring.h>
#include <sys/mman.h>
#include <sys/syscall.h>

#include <atomic>

#include "qb/tickdb/files.hpp"

namespace qb::bench {

class IoRing {
public:
    explicit IoRing(unsigned depth) {
        io_uring_params p{};
        fd_ = Fd(static_cast<int>(::syscall(SYS_io_uring_setup, depth, &p)));
        if (fd_.get() < 0) throw_errno("io_uring_setup");
        if (!(p.features & IORING_FEAT_SINGLE_MMAP))
            throw std::runtime_error("this kernel is too old for a single io_uring mapping");
        ring_bytes_ = std::max<std::size_t>(p.sq_off.array + p.sq_entries * sizeof(unsigned),
                                            p.cq_off.cqes + p.cq_entries * sizeof(io_uring_cqe));
        ring_ = map(ring_bytes_, IORING_OFF_SQ_RING);
        entries_bytes_ = p.sq_entries * sizeof(io_uring_sqe);
        entries_ = static_cast<io_uring_sqe*>(map(entries_bytes_, IORING_OFF_SQES));
        sq_tail_ = at<unsigned>(p.sq_off.tail), sq_mask_ = *at<unsigned>(p.sq_off.ring_mask);
        sq_array_ = at<unsigned>(p.sq_off.array);
        cq_head_ = at<unsigned>(p.cq_off.head), cq_tail_ = at<unsigned>(p.cq_off.tail);
        cq_mask_ = *at<unsigned>(p.cq_off.ring_mask), cqes_ = at<io_uring_cqe>(p.cq_off.cqes);
    }
    IoRing(const IoRing&) = delete;
    IoRing& operator=(const IoRing&) = delete;
    ~IoRing() {
        if (entries_) munmap(entries_, entries_bytes_);
        if (ring_) munmap(ring_, ring_bytes_);
    }

    // Asks for one read. At most `depth` may be under way. Starts at submit().
    void read(int file, void* to, unsigned bytes, std::uint64_t offset, std::uint64_t tag) {
        const unsigned tail = *sq_tail_, slot = tail & sq_mask_;
        io_uring_sqe& e = entries_[slot];
        e = io_uring_sqe{};
        e.opcode = IORING_OP_READ;
        e.fd = file;
        e.addr = reinterpret_cast<std::uint64_t>(to);
        e.len = bytes;
        e.off = offset;
        e.user_data = tag;
        sq_array_[slot] = slot;
        // The entry must be complete before the kernel can see the new tail.
        std::atomic_ref(*sq_tail_).store(tail + 1, std::memory_order_release);
        ++waiting_;
    }
    // Starts everything that read() asked for and waits until one is done.
    // Returns its tag and how many bytes came.
    std::pair<std::uint64_t, int> submit_and_wait() {
        for (;;) {
            const unsigned head = *cq_head_;
            const bool ready = head != std::atomic_ref(*cq_tail_).load(std::memory_order_acquire);
            if (waiting_ > 0 || !ready) {
                const long n = ::syscall(SYS_io_uring_enter, fd_.get(), waiting_, ready ? 0U : 1U,
                                         IORING_ENTER_GETEVENTS, nullptr, 0);
                if (n < 0 && errno != EINTR) throw_errno("io_uring_enter");
                if (n > 0) waiting_ -= static_cast<unsigned>(n);
                continue;
            }
            const io_uring_cqe done = cqes_[head & cq_mask_];
            std::atomic_ref(*cq_head_).store(head + 1, std::memory_order_release);
            return {done.user_data, done.res};
        }
    }

private:
    void* map(std::size_t bytes, std::uint64_t what) const {
        void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, fd_.get(),
                       static_cast<off_t>(what));
        if (p == MAP_FAILED) throw_errno("cannot map the io_uring");
        return p;
    }
    template <class T>
    T* at(unsigned offset) const {
        return reinterpret_cast<T*>(static_cast<char*>(ring_) + offset);
    }
    Fd fd_;
    void* ring_ = nullptr;
    std::size_t ring_bytes_ = 0, entries_bytes_ = 0;
    io_uring_sqe* entries_ = nullptr;
    unsigned *sq_tail_ = nullptr, *sq_array_ = nullptr, *cq_head_ = nullptr, *cq_tail_ = nullptr;
    unsigned sq_mask_ = 0, cq_mask_ = 0, waiting_ = 0;
    io_uring_cqe* cqes_ = nullptr;
};

}  // namespace qb::bench
