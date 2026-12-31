#pragma once
// A worker's side of the conversation: its jobs, what is finished, and what to say next.
// No threads, no network and no clock here either, so the tests can lose, delay and repeat
// messages at will. worker.hpp puts this between real threads and a real connection.
#include <atomic>
#include <deque>
#include <memory>
#include <optional>

#include "qb/cluster/messages.hpp"

namespace qb::cluster {

class WorkerDesk {
public:
    struct Task {
        Job job;
        std::shared_ptr<std::atomic<bool>> stop;  // true: somebody else was faster
    };

    // `ahead`: jobs that wait here, so that no thread waits for the network. It grows by
    // itself when that was not enough, because nobody knows the network beforehand.
    WorkerDesk(std::string id, std::string name, std::string version, std::uint32_t threads,
               std::uint32_t ahead)
        : id_(std::move(id)),
          name_(std::move(name)),
          version_(std::move(version)),
          threads_(threads),
          slots_(threads + ahead) {}

    Sync say(std::vector<std::string> loaded) {
        Sync s;
        s.worker = id_, s.name = name_, s.version = version_;
        s.turn = ++turn_;
        s.finished = finished_;
        s.failed = failed_;
        s.loaded = std::move(loaded);
        for (const auto& [key, task] : running_) s.holding.push_back(key);
        for (const Job& job : waiting_) s.holding.push_back(job.key);
        s.want = room();
        const auto holding = static_cast<std::uint32_t>(s.holding.size());
        s.idle = holding < threads_ ? threads_ - holding : 0;
        said_finished_ = finished_.size();
        said_failed_ = failed_.size();
        return s;
    }
    // Only for the answer to the latest say(). If none came, say it again: what is finished
    // stays here until the coordinator has confirmed it.
    void hear(const Reply& r) {
        if (r.state == Reply::State::Stale || r.state == Reply::State::Refused) return;
        const auto forget = [](auto& list, std::size_t n) {
            list.erase(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(n));
        };
        forget(finished_, std::exchange(said_finished_, 0));
        forget(failed_, std::exchange(said_failed_, 0));
        for (const std::string& key : r.drop) {
            std::erase_if(waiting_, [&](const Job& job) { return job.key == key; });
            if (const auto at = running_.find(key); at != running_.end()) *at->second.stop = true;
        }
        // A thread ran dry while this answer with more work was on its way.
        if (worked_ && !r.jobs.empty() && nothing_to_do() && slots_ < threads_ + kMostAhead)
            ++slots_;
        for (const Job& job : r.jobs) waiting_.push_back(job);
    }

    std::optional<Task> take() {
        if (waiting_.empty()) return std::nullopt;
        Task t{waiting_.front(), std::make_shared<std::atomic<bool>>(false)};
        waiting_.pop_front();
        running_[t.job.key] = t;
        return t;
    }
    void finish(const std::string& key, std::string answer) {
        worked_ = true;
        if (running_.erase(key) != 0) finished_.push_back({key, std::move(answer)});
    }
    void fail(const std::string& key, std::string error) {
        if (running_.erase(key) != 0) failed_.push_back({key, std::move(error)});
    }
    void stopped(const std::string& key) { running_.erase(key); }

    std::uint32_t room() const noexcept {
        const std::size_t have = running_.size() + waiting_.size();
        return have < slots_ ? slots_ - static_cast<std::uint32_t>(have) : 0;
    }
    bool news() const noexcept { return !finished_.empty() || !failed_.empty(); }
    bool nothing_to_do() const noexcept { return waiting_.empty() && running_.size() < threads_; }
    const std::map<std::string, Task>& running() const noexcept { return running_; }

private:
    static constexpr std::uint32_t kMostAhead = 64;

    std::string id_, name_, version_;
    std::uint32_t threads_, slots_;
    std::uint64_t turn_ = 0;
    bool worked_ = false;  // before the first job, a thread always waits
    std::deque<Job> waiting_;
    std::map<std::string, Task> running_;
    std::vector<Finished> finished_;
    std::vector<Failed> failed_;
    std::size_t said_finished_ = 0, said_failed_ = 0;
};

}  // namespace qb::cluster
