#pragma once
// Who works on what. The coordinator's whole mind, without a clock, a network or a disk of
// its own: time comes in as a number, and results go out through `store`. So a test can
// play years of bad luck in a second, and repeat them.
//
// The rules:
//   1. A worker borrows jobs. If it is silent for longer than the lease, it is taken for
//      dead, and its jobs go back. If it was only slow, its answer is still welcome.
//   2. The first answer to a job counts, and only after `store` has made it safe.
//   3. A second answer must be the same text. If it is not, one of the two machines
//      calculates wrong, nobody knows which, and the job ends with an error.
//   4. When nothing is left to hand out, an idle worker gets a copy of a job that somebody
//      else still works on. Rule 2 makes that harmless.
#include <algorithm>
#include <deque>
#include <functional>
#include <unordered_map>

#include "qb/cluster/messages.hpp"

namespace qb::cluster {

struct BookRules {
    std::uint64_t lease_ms = 5'000;
    // A job that breaks its worker would otherwise go round and break them all.
    std::uint32_t max_lost = 20;  // workers that went silent while they held it
};

struct Stored {  // what goes to the log
    std::string key, answer;
    std::string disputed;  // the second, different answer; empty when all is well
};

class JobBook {
public:
    enum class State : std::uint8_t { Open, Done, Disputed, Failed };
    struct Counts {
        std::size_t open = 0, done = 0, disputed = 0, failed = 0;
        // Extra work and bad luck:
        std::uint64_t copies = 0;   // jobs handed to a second worker while the first had them
        std::uint64_t repeats = 0;  // answers that came a second time, and were the same
        std::uint64_t lost_workers = 0;
        std::uint64_t returned = 0;  // jobs that came back from them
        std::uint64_t loads = 0;     // times that a worker had to change its stock and day
        std::uint64_t from_log = 0;  // answers that were there before this run
    };
    // Must return only when every row is safe. If it throws, nothing has changed.
    using Store = std::function<void(const std::vector<Stored>&)>;
    // For the record of a run: what happened, to which worker and job.
    using Story = std::function<void(std::uint64_t now, const char* what, const std::string& worker,
                                     std::size_t job)>;
    static constexpr std::size_t kNoJob = ~std::size_t{0};

    JobBook(const Work& work, const BookRules& rules, Store store, Story story = {})
        : work_(work), rules_(rules), store_(std::move(store)), story_(std::move(story)) {
        jobs_.resize(work.jobs.size());
        groups_.resize(work.datasets.size());
        for (std::size_t g = 0; g < groups_.size(); ++g) {
            groups_[g].weight = static_cast<double>(work.datasets[g].events) + 1;
            group_of_.emplace(work.datasets[g].data, g);
        }
        for (std::size_t i = 0; i < jobs_.size(); ++i) {
            index_.emplace(work.jobs[i].key, i);
            groups_[work.dataset_of[i]].waiting.push_back(i);
        }
        counts_.open = jobs_.size();
    }

    // Before the first sync(): what the log knows from earlier. Other runs may have used
    // the same log, so an unknown key is normal.
    void restore(const Stored& row) {
        const auto at = index_.find(row.key);
        if (at == index_.end()) return;
        JobState& job = jobs_[at->second];
        if (job.state == State::Disputed) return;
        if (job.state == State::Open) {
            job.answer = row.answer;
            close(at->second, State::Done);
            ++counts_.from_log;
        }
        const std::string& other = row.disputed.empty() ? row.answer : row.disputed;
        if (other != job.answer) dispute(at->second, other);
    }

    Reply sync(const Sync& m, std::uint64_t now) {
        expire(now);
        Reply reply;
        reply.lease_ms = rules_.lease_ms;
        if (m.version != work_.version) {
            reply.state = Reply::State::Refused;
            reply.message =
                "This worker has version " + m.version + ", the run has " + work_.version +
                (before_slash(m.version) == before_slash(work_.version)
                     ? ". The code is the same, but this machine calculates differently."
                     : ". Build both from the same commit.");
            tell(now, "refused", m.name);
            return reply;
        }
        if (const auto known = workers_.find(m.worker);
            known != workers_.end() && m.turn <= known->second.turn) {
            reply.state = Reply::State::Stale;
            return reply;
        }
        take_answers(m, now);  // may throw, so before anything changes
        const auto [at, fresh] = workers_.try_emplace(m.worker);
        Worker& w = at->second;
        if (fresh) tell(now, "joined", m.name);
        w.name = m.name;
        w.turn = m.turn;
        w.seen = now;
        for (const Failed& f : m.failed) failed(f, m, now);
        reply.drop = compare_holdings(at->first, w, m);
        for (std::uint32_t n = m.want; n > 0; --n) {
            const std::size_t i = next_job(w, m.loaded);
            if (i == kNoJob) break;
            give(at->first, w, i, m.loaded);
            tell(now, "borrowed", w.name, i);
            reply.jobs.push_back(work_.jobs[i]);
        }
        for (std::size_t n = reply.jobs.size(); n < m.idle; ++n) {
            const std::size_t i = copy_for(w, m.loaded);
            if (i == kNoJob) break;
            give(at->first, w, i, m.loaded);
            ++counts_.copies;
            tell(now, "copied", w.name, i);
            reply.jobs.push_back(work_.jobs[i]);
        }
        if (counts_.open == 0) reply.state = Reply::State::Done;
        return reply;
    }

    // Call it now and then, also when nobody writes.
    void expire(std::uint64_t now) {
        for (auto at = workers_.begin(); at != workers_.end();) {
            Worker& w = at->second;
            if (now - std::min(now, w.seen) <= rules_.lease_ms) {
                ++at;
                continue;
            }
            tell(now, "lost", w.name);
            ++counts_.lost_workers;
            for (const std::size_t i : std::vector<std::size_t>(w.held)) {
                ++counts_.returned;
                release(at->first, w, i);
                if (++jobs_[i].lost >= rules_.max_lost) {
                    jobs_[i].error = "given up: " + std::to_string(jobs_[i].lost) +
                                     " workers went silent while they had it";
                    close(i, State::Failed);
                }
            }
            move_to(w, kNoJob);
            at = workers_.erase(at);
        }
    }

    bool finished() const noexcept { return counts_.open == 0; }
    const Counts& counts() const noexcept { return counts_; }
    std::size_t workers() const noexcept { return workers_.size(); }
    State state(std::size_t job) const { return jobs_[job].state; }
    std::size_t holders(std::size_t job) const { return jobs_[job].holders.size(); }
    std::size_t waiting() const noexcept {
        std::size_t n = 0;
        for (const Group& g : groups_) n += g.waiting.size();
        return n;
    }

    std::map<std::string, std::string> answers() const {
        std::map<std::string, std::string> out;
        for (std::size_t i = 0; i < jobs_.size(); ++i)
            if (jobs_[i].state == State::Done) out.emplace(work_.jobs[i].key, jobs_[i].answer);
        return out;
    }
    std::map<std::string, std::string> errors() const {
        std::map<std::string, std::string> out;
        for (std::size_t i = 0; i < jobs_.size(); ++i)
            if (!jobs_[i].error.empty() && jobs_[i].state != State::Done)
                out.emplace(work_.jobs[i].key, jobs_[i].error);
        return out;
    }

private:
    struct JobState {
        State state = State::Open;
        std::string answer, error;
        std::vector<std::string> holders;  // ids of workers
        std::uint32_t lost = 0;
        std::uint64_t given = 0;  // when it was handed out last, as a running number
    };
    struct Group {  // all jobs on one stock and day
        std::deque<std::size_t> waiting;
        double weight = 1;
        std::size_t workers = 0;  // that got their latest job from here
    };
    struct Worker {
        std::string name;
        std::uint64_t turn = 0, seen = 0;
        std::vector<std::size_t> held;
        std::size_t group = kNoJob;
    };

    static std::string before_slash(const std::string& s) { return s.substr(0, s.find('/')); }
    void tell(std::uint64_t now, const char* what, const std::string& worker,
              std::size_t job = kNoJob) const {
        if (story_) story_(now, what, worker, job);
    }

    // --- answers ---
    void take_answers(const Sync& m, std::uint64_t now) {
        std::vector<Stored> rows;
        std::vector<std::pair<std::size_t, const Finished*>> fresh, second;
        for (const Finished& f : m.finished) {
            const auto at = index_.find(f.key);
            if (at == index_.end()) continue;  // from another plan
            const std::size_t i = at->second;
            const auto earlier = std::find_if(fresh.begin(), fresh.end(),
                                              [i](const auto& x) { return x.first == i; });
            // A job that was given up is open for an answer after all.
            const bool open = jobs_[i].state == State::Open || jobs_[i].state == State::Failed;
            if (open && earlier == fresh.end()) {
                fresh.emplace_back(i, &f);
                rows.push_back({f.key, f.answer, ""});
                continue;
            }
            const std::string& known = open ? earlier->second->answer : jobs_[i].answer;
            second.emplace_back(i, &f);
            if (known != f.answer && jobs_[i].state != State::Disputed)
                rows.push_back({f.key, known, f.answer});
        }
        if (!rows.empty()) store_(rows);
        for (const auto& [i, f] : fresh) {
            jobs_[i].answer = f->answer;
            close(i, State::Done);
            tell(now, "finished", m.name, i);
        }
        for (const auto& [i, f] : second) {
            if (jobs_[i].state == State::Done && jobs_[i].answer == f->answer) {
                ++counts_.repeats;
                tell(now, "repeated", m.name, i);
            } else if (jobs_[i].state == State::Done) {
                dispute(i, f->answer);
                tell(now, "disputed", m.name, i);
            }
        }
    }
    void failed(const Failed& f, const Sync& m, std::uint64_t now) {
        const auto at = index_.find(f.key);
        if (at == index_.end() || jobs_[at->second].state != State::Open) return;
        JobState& job = jobs_[at->second];
        job.error = f.error.substr(0, 500);
        tell(now, "failed", m.name, at->second);
        // The same input gives the same error everywhere, so there is no second try. Trouble
        // of one machine, such as a full disk, is not reported here: that worker just stops.
        close(at->second, State::Failed);
    }
    void dispute(std::size_t i, const std::string& other) {
        JobState& job = jobs_[i];
        job.error = "two machines gave different answers: " + job.answer + " and " + other;
        close(i, State::Disputed);
    }
    std::size_t& count_of(State s) {
        return s == State::Open     ? counts_.open
               : s == State::Done   ? counts_.done
               : s == State::Failed ? counts_.failed
                                    : counts_.disputed;
    }
    // Nobody needs to work on it any more.
    void close(std::size_t i, State to) {
        JobState& job = jobs_[i];
        for (const std::string& id : job.holders) std::erase(workers_.at(id).held, i);
        if (job.state == State::Open && job.holders.empty()) {
            auto& waiting = groups_[work_.dataset_of[i]].waiting;
            waiting.erase(std::find(waiting.begin(), waiting.end(), i));
        }
        job.holders.clear();
        --count_of(job.state);
        ++count_of(to);
        job.state = to;
    }

    // --- borrowing ---
    void give(const std::string& id, Worker& w, std::size_t i,
              const std::vector<std::string>& loaded) {
        JobState& job = jobs_[i];
        const std::size_t g = work_.dataset_of[i];
        if (job.holders.empty()) std::erase(groups_[g].waiting, i);
        job.holders.push_back(id);
        job.given = ++given_;
        w.held.push_back(i);
        if (g == w.group) return;
        if (std::find(loaded.begin(), loaded.end(), work_.datasets[g].data) == loaded.end())
            ++counts_.loads;
        move_to(w, g);
    }
    void move_to(Worker& w, std::size_t g) {
        if (w.group != kNoJob) --groups_[w.group].workers;
        w.group = g;
        if (g != kNoJob) ++groups_[g].workers;
    }
    void release(const std::string& id, Worker& w, std::size_t i) {
        JobState& job = jobs_[i];
        std::erase(w.held, i);
        std::erase(job.holders, id);
        // To the front: it has waited longest.
        if (job.state == State::Open && job.holders.empty())
            groups_[work_.dataset_of[i]].waiting.push_front(i);
        if (w.held.empty()) move_to(w, kNoJob);
    }
    // What the worker says it holds is what it holds. If our answer with new jobs got lost,
    // they are not in its list, and go back at once.
    std::vector<std::string> compare_holdings(const std::string& id, Worker& w, const Sync& m) {
        std::vector<std::string> drop;
        std::vector<std::size_t> says;
        for (const std::string& key : m.holding) {
            const auto at = index_.find(key);
            if (at == index_.end() || jobs_[at->second].state != State::Open) {
                drop.push_back(key);
                continue;
            }
            const std::size_t i = at->second;
            says.push_back(i);
            // We took it for dead, or we are new here ourselves. It has already done a part
            // of the work, so let it go on.
            if (std::find(w.held.begin(), w.held.end(), i) == w.held.end())
                give(id, w, i, m.loaded);
        }
        for (const std::size_t i : std::vector<std::size_t>(w.held))
            if (std::find(says.begin(), says.end(), i) == says.end()) release(id, w, i);
        return drop;
    }

    // Loading a stock and day costs about as much as a backtest on it, or more over a slow
    // network. So first a job for data that the worker has. Otherwise the stock and day
    // with the most work left for each worker that would then be on it.
    std::size_t next_job(const Worker& w, const std::vector<std::string>& loaded) const {
        if (w.group != kNoJob && !groups_[w.group].waiting.empty())
            return groups_[w.group].waiting.front();
        for (const std::string& data : loaded)
            if (const auto at = group_of_.find(data);
                at != group_of_.end() && !groups_[at->second].waiting.empty())
                return groups_[at->second].waiting.front();
        double most = 0;
        std::size_t best = kNoJob;
        for (const Group& g : groups_) {
            const double share = g.weight * static_cast<double>(g.waiting.size()) /
                                 static_cast<double>(1 + g.workers);
            if (share > most) most = share, best = g.waiting.front();
        }
        return best;
    }
    // Among the jobs with the fewest workers, first one whose data is there, then the one
    // that was handed out last: its worker has probably not even started it.
    std::size_t copy_for(const Worker& w, const std::vector<std::string>& loaded) const {
        std::size_t best = kNoJob;
        const auto rank = [&](std::size_t i) {
            const auto& data = work_.jobs[i].data;
            const bool here = std::find(loaded.begin(), loaded.end(), data) != loaded.end();
            return std::tuple(jobs_[i].holders.size(), !here, ~jobs_[i].given);
        };
        for (std::size_t i = 0; i < jobs_.size(); ++i) {
            if (jobs_[i].state != State::Open) continue;
            if (std::find(w.held.begin(), w.held.end(), i) != w.held.end()) continue;
            if (best == kNoJob || rank(i) < rank(best)) best = i;
        }
        return best;
    }

    const Work& work_;
    BookRules rules_;
    Store store_;
    Story story_;
    std::vector<JobState> jobs_;
    std::vector<Group> groups_;
    std::unordered_map<std::string, std::size_t> index_, group_of_;
    std::map<std::string, Worker> workers_;
    std::uint64_t given_ = 0;
    Counts counts_;
};

}  // namespace qb::cluster
