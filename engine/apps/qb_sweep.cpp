// The same plans as qb_coordinator, on the threads of this computer alone. Writes the same
// file, byte for byte. For anything that takes minutes, this is the one to use.
//   qb_sweep --db demo-db --plan plan.json --out results.json --threads 4
#include <iostream>
#include <mutex>

#include "qb/cluster/job.hpp"
#include "qb/query/options.hpp"

int main(int argc, char** argv) try {
    using namespace qb::cluster;
    const qb::query::Options args(
        argc, argv, "Runs all backtests of a plan on this computer.",
        {{"db", {"demo-db", "folder of the database"}},
         {"plan", {"", "JSON file with stocks, days and settings (cluster/job.hpp)"}},
         {"out", {"results.json", "file for all answers"}},
         {"threads",
          {std::to_string(std::max(std::thread::hardware_concurrency(), 1U)),
           "backtests at the same time"}}});
    const qb::Database db(args.text("db"));
    const Work work = make_work(db, load_plan(args.text("plan")), code_version());

    std::vector<std::string> answers(work.jobs.size());
    std::map<std::string, std::string> done, errors;
    std::size_t from = 0;
    for (const Dataset& d : work.datasets) {  // its jobs stand together
        std::size_t to = from;
        while (to < work.jobs.size() && work.jobs[to].data == d.data) ++to;
        const std::vector<qb::Event> events = load_events(d.path);
        std::mutex mutex;
        qb::backtest::run_parallel(
            to - from, static_cast<unsigned>(args.number("threads")), [&](std::size_t i) {
                const Job& job = work.jobs[from + i];
                try {
                    answers[from + i] = answer_of(job.request, [&](auto&& f) {
                        for (const qb::Event& e : events) f(e);
                    });
                } catch (const std::bad_alloc&) {
                    throw;
                } catch (const std::exception& e) {
                    const std::scoped_lock lock(mutex);
                    errors.emplace(job.key, e.what());
                }
            });
        from = to;
    }
    for (std::size_t i = 0; i < answers.size(); ++i)
        if (!answers[i].empty()) done.emplace(work.jobs[i].key, std::move(answers[i]));
    write_results(args.text("out"), results_file(work, done, errors));
    for (const auto& [key, why] : errors) std::cerr << "job " << key << ": " << why << '\n';
    return errors.empty() ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << "qb_sweep: " << e.what() << '\n';
    return 1;
}
