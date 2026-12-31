#pragma once
// The one message between a worker and the coordinator, and the answer to it.
//
// A worker says everything at once: I am alive, this is finished, this is what I hold, and
// I have room for more. So there is only one thing that can get lost, and only one repair:
// say it again. `turn` counts the messages of one worker, and an old one that arrives late
// is ignored.
#include "qb/cluster/job.hpp"

namespace qb::cluster {

struct Finished {
    std::string key, answer;
};
struct Failed {
    std::string key, error;
};
struct Sync {
    std::string worker, name, version;
    std::uint64_t turn = 0;
    std::vector<Finished> finished;
    std::vector<Failed> failed;
    std::vector<std::string> holding;  // every job it has and has not finished
    std::vector<std::string> loaded;   // the data it has in memory, latest first
    std::uint32_t want = 0;            // how many more jobs it has room for
    std::uint32_t idle = 0;            // how many of its threads have nothing to do
};
struct Reply {
    enum class State { Go, Done, Refused, Stale } state = State::Go;
    std::string message;         // why it was refused
    std::uint64_t lease_ms = 0;  // be silent for longer than this, and your jobs are gone
    std::vector<Job> jobs;
    std::vector<std::string> drop;  // somebody else was faster
};

inline json to_json(const Sync& s) {
    json finished = json::array(), failed = json::array();
    for (const Finished& f : s.finished) finished.push_back({f.key, f.answer});
    for (const Failed& f : s.failed) failed.push_back({f.key, f.error});
    return {{"worker", s.worker},   {"name", s.name},       {"version", s.version},
            {"turn", s.turn},       {"finished", finished}, {"failed", failed},
            {"holding", s.holding}, {"loaded", s.loaded},   {"want", s.want},
            {"idle", s.idle}};
}
// Throws a json exception when something is missing or has the wrong type.
inline Sync sync_from_json(const json& j) {
    Sync s;
    j.at("worker").get_to(s.worker);
    j.at("name").get_to(s.name);
    j.at("version").get_to(s.version);
    j.at("turn").get_to(s.turn);
    for (const json& f : j.at("finished"))
        s.finished.push_back({f.at(0).get<std::string>(), f.at(1).get<std::string>()});
    for (const json& f : j.at("failed"))
        s.failed.push_back({f.at(0).get<std::string>(), f.at(1).get<std::string>()});
    j.at("holding").get_to(s.holding);
    j.at("loaded").get_to(s.loaded);
    j.at("want").get_to(s.want);
    j.at("idle").get_to(s.idle);
    return s;
}
inline json to_json(const Reply& r) {
    static constexpr const char* names[] = {"go", "done", "refused", "stale"};
    json jobs = json::array();
    for (const Job& job : r.jobs) jobs.push_back({job.key, job.data, job.request});
    return {{"state", names[static_cast<int>(r.state)]},
            {"message", r.message},
            {"lease_ms", r.lease_ms},
            {"jobs", jobs},
            {"drop", r.drop}};
}
inline Reply reply_from_json(const json& j) {
    Reply r;
    const auto state = j.at("state").get<std::string>();
    r.state = state == "go"        ? Reply::State::Go
              : state == "done"    ? Reply::State::Done
              : state == "refused" ? Reply::State::Refused
                                   : Reply::State::Stale;
    j.at("message").get_to(r.message);
    j.at("lease_ms").get_to(r.lease_ms);
    for (const json& job : j.at("jobs"))
        r.jobs.push_back({job.at(0).get<std::string>(), job.at(1).get<std::string>(), job.at(2)});
    j.at("drop").get_to(r.drop);
    return r;
}

}  // namespace qb::cluster
