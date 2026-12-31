#pragma once
// The coordinator as a server: the job book behind one lock, with the log and the clock.
//
//   POST /sync          a worker's message, answered with new jobs (messages.hpp)
//   GET  /data/<print>  the events of one stock and day, as the database file
//   GET  /status        for people
//
// It trusts its workers. Use it on one machine or on a private network, not in the open.
#include <iostream>
#include <mutex>

#include "httplib.h"
#include "qb/cluster/result_log.hpp"

namespace qb::cluster {

class Coordinator {
public:
    struct Setup {
        std::string log;
        BookRules rules;
        std::string story;  // a file for the record of the run, one JSON line for each step
    };
    Coordinator(const Work& work, const Setup& setup)
        : work_(work),
          book_(
              work, setup.rules, [this](const std::vector<Stored>& rows) { log_->store(rows); },
              [this](std::uint64_t now, const char* what, const std::string& worker,
                     std::size_t job) { tell(now, what, worker, job); }) {
        log_.emplace(setup.log, [this](const Stored& row) { book_.restore(row); });
        if (!setup.story.empty()) story_.open(setup.story, std::ios::app);
        tell(now(), "started", "", JobBook::kNoJob);

        server_.set_tcp_nodelay(true);
        // One request for each connection, so that a frozen worker cannot sit on a thread.
        server_.set_keep_alive_max_count(1);
        server_.new_task_queue = [] { return new httplib::ThreadPool(32); };
        server_.set_read_timeout(5);
        server_.set_write_timeout(5);
        server_.set_payload_max_length(16 << 20);
        server_.Post("/sync",
                     [this](const httplib::Request& q, httplib::Response& a) { sync(q, a); });
        server_.Get(R"(/data/([0-9a-f]{16}))",
                    [this](const httplib::Request& q, httplib::Response& a) { data(q, a); });
        server_.Get("/status", [this](const httplib::Request&, httplib::Response& a) {
            a.set_content(status().dump(1) + "\n", "application/json");
        });
    }

    // Port 0: any free one. Returns the port.
    int bind(const std::string& host, int port) {
        if (port == 0) port = server_.bind_to_any_port(host);
        else if (!server_.bind_to_port(host, port)) port = -1;
        if (port < 0) throw std::runtime_error("cannot listen on " + host);
        return port;
    }

    // Until every job has an end, one way or the other. Throws when the log is broken: then
    // nothing more can be promised, and the next start reads what the disk really has.
    void run(bool progress) {
        std::jthread serving([this] { server_.listen_after_bind(); });
        const struct Stop {
            httplib::Server& server;
            ~Stop() { server.stop(); }
        } stop{server_};
        server_.wait_until_ready();
        for (std::uint64_t shown = now(), end = 0;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const std::scoped_lock lock(mutex_);
            if (broken_) std::rethrow_exception(broken_);
            const std::uint64_t t = now();
            book_.expire(t);
            if (progress && t - shown >= 2'000) {
                shown = t;
                const auto& c = book_.counts();
                std::cerr << c.done << " of " << work_.jobs.size() << " jobs done, "
                          << book_.workers() << " workers\n";
            }
            if (!book_.finished()) continue;
            if (end == 0) end = t, tell(t, "ended", "", JobBook::kNoJob);
            // Tell the workers to go home, but do not wait for one that is gone.
            if (home_.size() >= book_.workers() || t - end > 1'000) return;
        }
    }
    json status() const {
        const std::scoped_lock lock(mutex_);
        const auto& c = book_.counts();
        return {{"jobs", work_.jobs.size()},
                {"open", c.open},
                {"done", c.done},
                {"disputed", c.disputed},
                {"failed", c.failed},
                {"workers", book_.workers()},
                {"from_log", c.from_log},
                {"copies", c.copies},
                {"repeats", c.repeats},
                {"lost_workers", c.lost_workers},
                {"returned", c.returned},
                {"loads", c.loads},
                {"bytes_sent", bytes_.load()},
                {"milliseconds", now()}};
    }
    // After run().
    const JobBook& book() const noexcept { return book_; }
    std::uint64_t log_records() const { return log_->records(); }

private:
    std::uint64_t now() const {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now() - start_)
                                              .count());
    }
    void sync(const httplib::Request& request, httplib::Response& response) {
        const json j = json::parse(request.body, nullptr, false);
        Sync m;
        try {
            m = sync_from_json(j);
        } catch (const json::exception& e) {
            response.status = 400;
            return response.set_content(e.what(), "text/plain");
        }
        const std::scoped_lock lock(mutex_);
        if (broken_) return void(response.status = 503);
        try {
            const Reply reply = book_.sync(m, now());
            if (reply.state == Reply::State::Done) home_.insert(m.worker);
            response.set_content(to_json(reply).dump(), "application/json");
        } catch (...) {  // the disk. Do not confirm anything
            broken_ = std::current_exception();
            response.status = 503;
        }
    }
    void data(const httplib::Request& request, httplib::Response& response) {
        const std::string wanted = request.matches[1];
        // Only what is in the plan: text from outside never becomes a path.
        const auto at = std::find_if(work_.datasets.begin(), work_.datasets.end(),
                                     [&](const Dataset& d) { return d.data == wanted; });
        if (at == work_.datasets.end()) return void(response.status = 404);
        const auto file = std::make_shared<MappedFile>(at->path);
        bytes_ += file->size();
        response.set_content_provider(
            file->size(), "application/octet-stream",
            [file](std::size_t offset, std::size_t length, httplib::DataSink& sink) {
                const auto* p = reinterpret_cast<const char*>(file->data()) + offset;
                return sink.write(p, std::min<std::size_t>(length, 256 << 10));
            });
    }
    void tell(std::uint64_t t, const char* what, const std::string& worker, std::size_t job) {
        if (!story_.is_open()) return;
        json line{{"t", t}, {"what", what}};
        if (!worker.empty()) line["worker"] = worker;
        if (job != JobBook::kNoJob) line["job"] = job;
        story_ << line.dump() << std::endl;  // at once, so that a crash does not lose it
    }

    const Work& work_;
    const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::ofstream story_;
    std::optional<ResultLog> log_;
    mutable std::mutex mutex_;  // guards all below
    JobBook book_;
    std::set<std::string> home_;  // workers that know that the run is over
    std::exception_ptr broken_;
    std::atomic<std::uint64_t> bytes_{0};
    httplib::Server server_;
};

}  // namespace qb::cluster
