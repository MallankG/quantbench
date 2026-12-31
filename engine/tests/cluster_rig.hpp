#pragma once
// Starts the real programs of a distributed run, and is unkind to them. Shared by the test
// and by bench_cluster_chaos.
#include <signal.h>
#include <sys/wait.h>

#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <thread>

#include "qb/cluster/result_log.hpp"

namespace qb::cluster::rig {

using namespace std::chrono_literals;

// A program of its own, killed at the latest when this goes away.
class Program {
public:
    // `env`: "NAME=value" to add. What it prints goes to `output`.
    Program(std::vector<std::string> args, const std::string& output, const std::string& env = "") {
        std::vector<char*> argv;
        for (std::string& a : args) argv.push_back(a.data());
        argv.push_back(nullptr);
        std::string extra = env;
        std::vector<char*> envp;
        for (char** e = environ; *e; ++e) envp.push_back(*e);
        if (!extra.empty()) envp.push_back(extra.data());
        envp.push_back(nullptr);
        pid_ = ::fork();
        if (pid_ < 0) throw_errno("fork");
        if (pid_ == 0) {
            const int fd = ::open(output.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
            ::dup2(fd, 1);
            ::dup2(fd, 2);
            ::execve(argv[0], argv.data(), envp.data());
            ::_exit(127);
        }
    }
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    ~Program() { kill(); }
    void send(int signal) const {
        if (!ended_) ::kill(pid_, signal);
    }
    void kill() {
        send(SIGKILL);
        wait();
    }
    int wait() {  // the exit code, or minus the signal
        if (!ended_) {
            ::waitpid(pid_, &status_, 0);
            ended_ = true;
        }
        return code();
    }
    bool running() {
        if (!ended_ && ::waitpid(pid_, &status_, WNOHANG) == pid_) ended_ = true;
        return !ended_;
    }
    int code() const { return WIFEXITED(status_) ? WEXITSTATUS(status_) : -WTERMSIG(status_); }

private:
    pid_t pid_ = -1;
    int status_ = 0;
    bool ended_ = false;
};

inline std::string read_text(const std::string& path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Files {  // all in one folder
    std::string apps, folder;
    std::string db() const { return folder + "/db"; }
    std::string plan() const { return folder + "/plan.json"; }
    std::string truth() const { return folder + "/one.json"; }  // from one machine

    // Made-up days, the plan, and the answers of one machine.
    void prepare(const std::string& plan_text, const std::string& days) const {
        std::ofstream(plan()) << plan_text;
        const std::string out = folder + "/prepare.txt";
        if (Program({apps + "/qb_make_demo", "--out", db(), "--stocks", "3", "--days", days,
                     "--minutes", "20"},
                    out)
                    .wait() != 0 ||
            Program({apps + "/qb_sweep", "--db", db(), "--plan", plan(), "--out", truth()}, out)
                    .wait() != 0)
            throw std::runtime_error("cannot prepare: " + read_text(out));
    }
};
inline constexpr const char* kPlan = R"({"base": {"to": "09:49"},
    "grid": {"strategy": ["maker", "maker_ofi", "avellaneda_stoikov"], "latency_us": [50, 200, 1000],
             "params": {"half_spread": [0.005, 0.01, 0.015, 0.02]}}})";

// One run with its own log. Workers and the coordinator can be started, hurt and replaced.
class Trial {
public:
    Trial(const Files& files, std::string name, std::string lease_ms = "400")
        : files_(files), base_(files.folder + "/" + name), lease_(std::move(lease_ms)) {
        std::filesystem::remove_all(base_);
        std::filesystem::create_directories(base_);
    }
    // The first start takes any free port, and later ones the same.
    void start_coordinator() {
        const std::string printed = base_ + "/coordinator.txt";
        const std::size_t before = read_text(printed).size();
        coordinator = std::make_unique<Program>(
            std::vector<std::string>{files_.apps + "/qb_coordinator", "--db", files_.db(), "--plan",
                                     files_.plan(), "--log", log(), "--out", out(), "--story",
                                     base_ + "/story.jsonl", "--stats", base_ + "/stats.json",
                                     "--port", port_, "--lease", lease_},
            printed);
        while (port_ == "0") {
            const std::string text = read_text(printed).substr(before);
            if (const auto at = text.find("on port "); at != text.npos && text.back() == '\n')
                port_ = std::to_string(std::stoi(text.substr(at + 8)));
            else if (!coordinator->running()) throw std::runtime_error("no coordinator: " + text);
            else std::this_thread::sleep_for(5ms);
        }
    }
    void add_worker(const std::string& env = "", const std::string& threads = "1") {
        const std::string name = "w" + std::to_string(++names_);
        workers.push_back(std::make_unique<Program>(
            std::vector<std::string>{files_.apps + "/qb_worker", "--at", "127.0.0.1:" + port_,
                                     "--name", name, "--threads", threads, "--cache",
                                     base_ + "/cache-" + name, "--patience", "20"},
            base_ + "/" + name + ".txt", env));
    }
    std::string log() const { return base_ + "/log"; }
    std::string out() const { return base_ + "/many.json"; }
    json stats() const { return json::parse(read_text(base_ + "/stats.json")); }
    std::string worker_text(int n) const {
        return read_text(base_ + "/w" + std::to_string(n) + ".txt");
    }
    std::string story() const { return read_text(base_ + "/story.jsonl"); }
    // What is on the disk now. Only while no coordinator runs.
    std::map<std::string, std::string> stored() const {
        std::map<std::string, std::string> rows;
        if (std::filesystem::exists(log()))
            read_log(log(), [&](const wal::Record& r) {
                const json j = json::parse(r.data, r.data + r.len);
                if (!rows.emplace(j[0], j[1]).second)
                    throw std::runtime_error("counted twice: " + j[0].get<std::string>());
            });
        return rows;
    }

    std::unique_ptr<Program> coordinator;
    std::vector<std::unique_ptr<Program>> workers;

private:
    Files files_;
    std::string base_, port_ = "0", lease_;
    int names_ = 0;
};

struct Harm {
    int worker_kills = 0, worker_freezes = 0, slow_workers = 0, coordinator_kills = 0,
        coordinator_freezes = 0;
};

// Four workers, and something bad every few hundredths of a second for up to `trouble`.
// Throws when a rule is broken. Returns what was done to them.
inline Harm be_unkind(Trial& run, const Files& files, std::uint64_t seed,
                      std::chrono::milliseconds trouble) {
    std::mt19937_64 rng(seed);
    const auto below = [&](std::uint64_t n) { return rng() % n; };
    const auto check = [](bool good, const std::string& what) {
        if (!good) throw std::runtime_error(what);
    };
    Harm harm;
    std::map<std::string, std::string> safe;  // stored at the latest crash
    // Freezes `pid` for a while. A slow worker is one that is frozen most of the time.
    struct Frozen {
        Program* program;
        std::chrono::steady_clock::time_point until;
    };
    std::vector<Frozen> frozen;
    std::set<Program*> slow;
    const auto forget = [&](Program* p) {
        slow.erase(p);
        std::erase_if(frozen, [p](const Frozen& f) { return f.program == p; });
    };
    using Clock = std::chrono::steady_clock;
    run.start_coordinator();
    for (int i = 0; i < 4; ++i) run.add_worker();
    const auto start = Clock::now();
    auto next = start + 50ms;
    for (bool beat = false; run.coordinator->running(); beat = !beat) {
        check(Clock::now() - start < trouble + 60s, "the run does not end");
        std::this_thread::sleep_for(5ms);
        const auto now = Clock::now();
        for (Program* p : slow) p->send(beat ? SIGCONT : SIGSTOP);  // half the speed, or less
        std::erase_if(frozen, [&](const Frozen& f) {
            if (now < f.until) return f.program->send(SIGSTOP), false;
            f.program->send(SIGCONT);
            return true;
        });
        if (now - start > trouble) {
            for (Program* p : slow) p->send(SIGCONT);
            slow.clear();
            continue;
        }
        if (now < next) continue;
        next = now + std::chrono::milliseconds(20 + below(120));
        auto& worker = run.workers[below(run.workers.size())];
        const auto pause = std::chrono::milliseconds(20 + below(1'000));  // the lease is 400
        switch (below(8)) {
            case 0:
            case 1:
                ++harm.worker_kills;
                forget(worker.get());
                worker->kill();
                std::swap(worker, run.workers.back());
                run.workers.pop_back();
                run.add_worker();
                break;
            case 2:
            case 3:
            case 4:
                ++harm.worker_freezes;
                frozen.push_back({worker.get(), now + pause});
                break;
            case 5:
                ++harm.slow_workers;
                slow.insert(worker.get());
                break;
            case 6:
                ++harm.coordinator_freezes;
                frozen.push_back({run.coordinator.get(), now + pause});
                break;
            default: {
                if (!run.coordinator->running()) break;
                forget(run.coordinator.get());
                run.coordinator->kill();
                if (run.coordinator->code() != -SIGKILL) break;  // it ended just before
                ++harm.coordinator_kills;
                auto rows = run.stored();  // throws when a job was counted twice
                for (const auto& [key, answer] : safe)
                    check(rows.contains(key) && rows.at(key) == answer,
                          "a stored answer is gone: " + key);
                safe = std::move(rows);
                std::this_thread::sleep_for(std::chrono::milliseconds(below(300)));
                run.start_coordinator();
            }
        }
    }
    check(run.coordinator->code() == 0, "the coordinator ended with an error");
    const auto rows = run.stored();
    for (const auto& [key, answer] : safe)
        check(rows.contains(key) && rows.at(key) == answer, "a stored answer is gone: " + key);
    const std::string truth = read_text(files.truth());
    check(rows.size() == json::parse(truth)["jobs"].get<std::size_t>(), "not one row for each job");
    check(read_text(run.out()) == truth, "the answers are not those of one machine");
    return harm;
}

}  // namespace qb::cluster::rig
