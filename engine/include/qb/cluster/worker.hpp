#pragma once
// A worker: threads that run backtests, and one that talks to the coordinator.
//
// It needs nothing but the address. Stocks and days come from the coordinator, are checked
// against their fingerprint and stay on the disk and in memory.
#include <condition_variable>
#include <future>
#include <iostream>
#include <list>
#include <mutex>

#include "httplib.h"
#include "qb/cluster/worker_desk.hpp"

namespace qb::cluster {

using Events = std::shared_ptr<const std::vector<Event>>;

// The stocks and days in memory, the latest first. Several threads may ask for the same
// one: the first loads it, the others wait for that.
class DayShelf {
public:
    using Load = std::function<std::vector<Event>(const std::string& data)>;
    DayShelf(std::size_t keep, Load load)
        : keep_(std::max<std::size_t>(keep, 1)), load_(std::move(load)) {}

    Events get(const std::string& data) {
        std::promise<Events> mine;
        std::shared_future<Events> found;
        {
            const std::scoped_lock lock(mutex_);
            const auto at = std::find_if(days_.begin(), days_.end(),
                                         [&](const auto& d) { return d.first == data; });
            if (at != days_.end()) {
                days_.splice(days_.begin(), days_, at);
                found = at->second;
            } else {
                days_.emplace_front(data, mine.get_future().share());
                if (days_.size() > keep_) days_.pop_back();  // a run that uses it keeps it alive
            }
        }
        if (found.valid()) return found.get();
        try {
            auto events = std::make_shared<const std::vector<Event>>(load_(data));
            mine.set_value(events);
            return events;
        } catch (...) {
            mine.set_exception(std::current_exception());
            const std::scoped_lock lock(mutex_);
            days_.remove_if([&](const auto& d) { return d.first == data; });
            throw;
        }
    }
    std::vector<std::string> names() const {
        const std::scoped_lock lock(mutex_);
        std::vector<std::string> out;
        for (const auto& d : days_) out.push_back(d.first);
        return out;
    }

private:
    std::size_t keep_;
    Load load_;
    mutable std::mutex mutex_;
    std::list<std::pair<std::string, std::shared_future<Events>>> days_;
};

class Worker {
public:
    struct Setup {
        std::string host = "127.0.0.1";
        int port = 0;
        std::string name, version;
        std::string cache;  // folder for stocks and days; workers of one machine may share it
        std::uint32_t threads = 1, ahead = 1;
        std::size_t keep = 2;                        // stocks and days in memory
        std::chrono::milliseconds patience{60'000};  // without a coordinator, before giving up
    };
    explicit Worker(const Setup& s)
        : setup_(s),
          desk_(new_id(), s.name, s.version, s.threads, s.ahead),
          shelf_(s.keep, [this](const std::string& data) { return load(data); }) {
        create_folders(s.cache);
    }

    // Until the coordinator says that all is done. Throws when this worker cannot go on.
    void run() {
        std::vector<std::jthread> pool;
        const struct Leave {  // goes first, or the threads would never end
            Worker& w;
            ~Leave() { w.leave(); }
        } leave_at_end{*this};
        for (std::uint32_t i = 0; i < setup_.threads; ++i) pool.emplace_back([this] { work(); });
        talk();
    }

private:
    using Clock = std::chrono::steady_clock;
    static std::string new_id() {
        std::random_device random;
        Fingerprint f;
        for (int i = 0; i < 4; ++i) f.add(std::uint64_t{random()});
        return f.text();
    }
    void leave() {
        const std::scoped_lock lock(mutex_);
        over_ = true;
        for (const auto& [key, task] : desk_.running()) *task.stop = true;
        jobs_cv_.notify_all();
    }
    httplib::Client client(std::chrono::milliseconds timeout) const {
        httplib::Client c(setup_.host, setup_.port);
        c.set_tcp_nodelay(true);
        c.set_connection_timeout(timeout);
        c.set_read_timeout(timeout);
        c.set_write_timeout(timeout);
        return c;
    }

    void talk() {
        auto heard = Clock::now();
        std::chrono::milliseconds lease{1'000}, pause{50};
        std::unique_lock lock(mutex_);
        while (true) {
            if (broken_) std::rethrow_exception(broken_);
            const std::string text = to_json(desk_.say(shelf_.names())).dump();
            lock.unlock();
            const auto answer = client(lease).Post("/sync", text, "application/json");
            std::optional<Reply> reply;
            if (answer && answer->status == 200) try {
                    reply = reply_from_json(json::parse(answer->body));
                } catch (const json::exception&) {  // cut off on the way: the same as none
                }
            lock.lock();
            if (!reply) {
                if (Clock::now() - heard > setup_.patience)
                    throw std::runtime_error("no coordinator at " + setup_.host + ":" +
                                             std::to_string(setup_.port));
                talk_cv_.wait_for(lock, pause);
                pause = std::min(pause * 2, std::chrono::milliseconds(1'000));
                continue;
            }
            heard = Clock::now();
            pause = std::chrono::milliseconds(50);
            if (reply->state == Reply::State::Refused) throw std::runtime_error(reply->message);
            desk_.hear(*reply);
            jobs_cv_.notify_all();
            if (reply->state == Reply::State::Done) return;
            lease = std::chrono::milliseconds(std::max<std::uint64_t>(reply->lease_ms, 40));
            // Speak again when there is news, and often enough to stay alive. With nothing to
            // do, ask more often: a job may come back from a worker that died.
            const auto beat =
                desk_.nothing_to_do() ? std::min(lease / 4, decltype(lease)(100)) : lease / 4;
            talk_cv_.wait_for(lock, beat, [this] { return desk_.news() || broken_; });
        }
    }

    void work() {
        std::unique_lock lock(mutex_);
        while (true) {
            jobs_cv_.wait(lock, [this] { return over_ || (task_ = desk_.take()).has_value(); });
            if (over_) return;
            const WorkerDesk::Task task = *std::exchange(task_, std::nullopt);
            lock.unlock();
            std::string answer, error;
            try {
                const Events events = shelf_.get(task.job.data);
                if (*task.stop) throw Stopped{};
                try {
                    answer = answer_of(task.job.request, [&](auto&& on_event) {
                        std::size_t n = 0;
                        for (const Event& e : *events) {
                            if ((++n & 0xFFFF) == 0 && *task.stop) throw Stopped{};
                            on_event(e);
                        }
                    });
                } catch (const std::bad_alloc&) {
                    throw;  // this machine's trouble, not the job's
                } catch (const std::exception& e) {
                    error = e.what();
                }
                lock.lock();
                if (error.empty()) desk_.finish(task.job.key, std::move(answer));
                else desk_.fail(task.job.key, std::move(error));
            } catch (const Stopped&) {
                lock.lock();
                desk_.stopped(task.job.key);
            } catch (...) {
                lock.lock();
                if (!over_) broken_ = std::current_exception();
                over_ = true;
            }
            talk_cv_.notify_all();
        }
    }
    struct Stopped {};

    // From the folder, or from the coordinator into the folder first.
    std::vector<Event> load(const std::string& data) {
        const std::string path = setup_.cache + "/" + data + ".qbt";
        // Also checked when it was there already: a disk can go wrong, too.
        if (!std::filesystem::exists(path) || fingerprint_of_file(path) != data) fetch(data, path);
        return load_events(path);
    }
    void fetch(const std::string& data, const std::string& path) {
        const std::string part = path + "." + new_id() + ".part";
        const struct Remove {
            const std::string& file;
            ~Remove() {
                std::error_code ignored;
                std::filesystem::remove(file, ignored);
            }
        } remove{part};
        std::string why;
        for (const auto start = Clock::now(); Clock::now() - start < setup_.patience;) {
            {
                const std::scoped_lock lock(mutex_);
                if (over_) throw Stopped{};
            }
            const Fd out = Fd::open(part, O_WRONLY | O_CREAT | O_TRUNC);
            const auto answer =
                client(std::chrono::seconds(5))
                    .Get("/data/" + data, [&](const char* p, std::size_t n) {
                        write_all(out, {reinterpret_cast<const std::uint8_t*>(p), n});
                        return true;
                    });
            if (answer && answer->status == 200 && fingerprint_of_file(part) == data)
                return std::filesystem::rename(part, path);
            why = !answer                 ? httplib::to_string(answer.error())
                  : answer->status == 200 ? "damaged on the way"
                                          : "answer " + std::to_string(answer->status);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        throw std::runtime_error("cannot get the data " + data + ": " + why);
    }

    Setup setup_;
    std::mutex mutex_;  // guards the desk and the fields up to `broken_`
    WorkerDesk desk_;
    std::condition_variable jobs_cv_, talk_cv_;
    std::optional<WorkerDesk::Task> task_;  // only on its way out of the wait in work()
    bool over_ = false;
    std::exception_ptr broken_;
    DayShelf shelf_;
};

}  // namespace qb::cluster
