// One backtest for each line on the standard input, for programs that share out the work
// themselves. The race against Ray uses it, so that both sides run the same code.
//   echo '["events.qbt", {"strategy": "maker"}]' | qb_job
//   qb_job --jobs plan.json --db demo-db      prints the jobs of a plan as such lines
// Keeps the latest file in memory. An answer is one line, with "error" when it failed.
#include <iostream>

#include "qb/cluster/job.hpp"
#include "qb/query/options.hpp"

int main(int argc, char** argv) try {
    using namespace qb::cluster;
    const qb::query::Options args(argc, argv, "Runs one backtest for each line that it reads.",
                                  {{"db", {"demo-db", "folder of the database, for --jobs"}},
                                   {"jobs", {"", "print the jobs of this plan instead"}}});
    if (args.on("jobs")) {
        const qb::Database db(args.text("db"));
        const Work work = make_work(db, load_plan(args.text("jobs")), code_version());
        for (std::size_t i = 0; i < work.jobs.size(); ++i) {
            const Dataset& d = work.datasets[work.dataset_of[i]];
            std::cout << json{d.path, work.jobs[i].request, work.jobs[i].key, d.events} << '\n';
        }
        return 0;
    }
    std::string path;
    std::vector<qb::Event> events;
    for (std::string line; std::getline(std::cin, line);) {
        try {
            const json job = json::parse(line);
            if (const auto wanted = job.at(0).get<std::string>(); wanted != path) {
                path.clear();
                events = load_events(wanted);
                path = wanted;
            }
            std::cout << answer_of(job.at(1), [&](auto&& f) {
                for (const qb::Event& e : events) f(e);
            }) << std::endl;
        } catch (const std::exception& e) {
            std::cout << json{{"error", e.what()}} << std::endl;
        }
    }
} catch (const std::exception& e) {
    std::cerr << "qb_job: " << e.what() << '\n';
    return 1;
}
