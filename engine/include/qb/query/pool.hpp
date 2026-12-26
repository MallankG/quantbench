#pragma once
// A few threads that share one list of numbered jobs.
//
// Every thread starts with an equal, unbroken piece of the list. One that runs
// out takes the back half of whatever the busiest thread has left. The owner
// works from the front, so the two rarely meet.
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace qb::query {

enum class Split : std::uint8_t {
    Steal,
    Even,  // no taking from others; only there to measure what stealing is worth
};

class Pool {
public:
    // `threads` counts the caller of run(), who works too.
    explicit Pool(unsigned threads) : ranges_(std::max(threads, 1U)) {
        for (unsigned i = 1; i < ranges_.size(); ++i)
            workers_.emplace_back([this, i] { serve(i); });
    }
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    ~Pool() {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : workers_) t.join();
    }
    unsigned size() const noexcept { return static_cast<unsigned>(ranges_.size()); }

    // Calls job(i) once for every i below n and returns when all are done. When
    // jobs throw, the one with the lowest number wins, so an error does not
    // depend on timing. If another caller has the threads, does all the work
    // itself: two queries at once then use one more thread, not twice as many.
    // Returns how many threads it could use.
    template <class Job>
    unsigned run(unsigned threads, std::size_t n, Job&& job, Split split = Split::Steal) {
        threads = static_cast<unsigned>(std::min<std::size_t>({threads, size(), n}));
        const std::unique_lock busy(one_caller_, std::try_to_lock);
        if (threads <= 1 || !busy.owns_lock()) {
            for (std::size_t i = 0; i < n; ++i) job(i);
            return 1;
        }
        std::mutex error_mutex;
        std::exception_ptr error;
        std::atomic<std::size_t> error_at{n};
        const std::function<void(unsigned)> work = [&](unsigned me) {
            for (std::uint32_t i = 0; take(me, threads, split, i);) {
                if (i > error_at.load(std::memory_order_relaxed)) continue;
                try {
                    job(static_cast<std::size_t>(i));
                } catch (...) {
                    const std::lock_guard lock(error_mutex);
                    if (i < error_at.load(std::memory_order_relaxed)) {
                        error_at.store(i, std::memory_order_relaxed);
                        error = std::current_exception();
                    }
                }
            }
        };
        {
            const std::lock_guard lock(mutex_);
            for (unsigned t = 0; t < threads; ++t)
                ranges_[t].left.store(pack(n * t / threads, n * (t + 1) / threads),
                                      std::memory_order_relaxed);
            work_ = &work, helpers_ = threads - 1, running_ = threads - 1;
            ++round_;
        }
        wake_.notify_all();
        work(0);
        {
            std::unique_lock lock(mutex_);
            done_.wait(lock, [&] { return running_ == 0; });
            work_ = nullptr;
        }
        if (error) std::rethrow_exception(error);
        return threads;
    }

private:
    // First and last + 1 in one word, so that one compare-and-swap moves both.
    static std::uint64_t pack(std::size_t begin, std::size_t end) noexcept {
        return static_cast<std::uint64_t>(begin) << 32 | static_cast<std::uint32_t>(end);
    }
    static std::uint32_t begin_of(std::uint64_t r) noexcept {
        return static_cast<std::uint32_t>(r >> 32);
    }
    static std::uint32_t end_of(std::uint64_t r) noexcept { return static_cast<std::uint32_t>(r); }
    static std::uint32_t size_of(std::uint64_t r) noexcept {
        return begin_of(r) < end_of(r) ? end_of(r) - begin_of(r) : 0;
    }

    // The jobs themselves are read-only and every result has its own place, so
    // the ranges need no ordering between threads: the mutex around the start
    // and the end of run() publishes everything else.
    bool take(unsigned me, unsigned threads, Split split, std::uint32_t& job) noexcept {
        auto& mine = ranges_[me].left;
        for (;;) {
            std::uint64_t r = mine.load(std::memory_order_relaxed);
            while (size_of(r) > 0)
                if (mine.compare_exchange_weak(r, pack(begin_of(r) + 1, end_of(r)),
                                               std::memory_order_relaxed)) {
                    job = begin_of(r);
                    return true;
                }
            if (split == Split::Even) return false;
            unsigned victim = me;
            std::uint64_t most = 0;
            for (unsigned t = 0; t < threads; ++t)
                if (const std::uint64_t other = ranges_[t].left.load(std::memory_order_relaxed);
                    size_of(other) > size_of(most))
                    victim = t, most = other;
            if (size_of(most) == 0) return false;
            // A stale `most` cannot do harm: the word IS the whole state, so if
            // the swap succeeds, these jobs were still waiting.
            const std::uint32_t middle = begin_of(most) + size_of(most) / 2;
            if (ranges_[victim].left.compare_exchange_strong(most, pack(begin_of(most), middle),
                                                             std::memory_order_relaxed))
                mine.store(pack(middle, end_of(most)), std::memory_order_relaxed);
        }
    }

    void serve(unsigned me) {
        std::uint64_t seen = 0;
        for (std::unique_lock lock(mutex_);;) {
            wake_.wait(lock, [&] { return stop_ || round_ != seen; });
            if (stop_) return;
            seen = round_;
            if (me > helpers_) continue;
            const auto* work = work_;
            lock.unlock();
            (*work)(me);
            lock.lock();
            if (--running_ == 0) done_.notify_one();
        }
    }

    struct alignas(128) Range {  // each in its own cache lines: the owner writes it all the time
        std::atomic<std::uint64_t> left{0};
    };
    std::vector<Range> ranges_;
    std::mutex one_caller_, mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(unsigned)>* work_ = nullptr;
    unsigned helpers_ = 0, running_ = 0;
    std::uint64_t round_ = 0;
    bool stop_ = false;
    std::vector<std::thread> workers_;
};

}  // namespace qb::query
