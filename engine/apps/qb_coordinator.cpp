// Splits one big run of backtests over several workers, and writes one file at the end.
//   qb_coordinator --db demo-db --plan plan.json --log results.log --out results.json
//   qb_worker --at 127.0.0.1:7070        as many as you like, on any machine
// Kill it and start it again with the same options: it goes on where it was.
#include <csignal>

#include "qb/backtest/day_file.hpp"  // write_file
#include "qb/cluster/coordinator.hpp"
#include "qb/query/options.hpp"

int main(int argc, char** argv) try {
    using namespace qb::cluster;
    const qb::query::Options args(
        argc, argv, "Hands out the backtests of a plan to workers and collects the answers.",
        {{"db", {"demo-db", "folder of the database"}},
         {"plan", {"", "JSON file with stocks, days and settings (cluster/job.hpp)"}},
         {"log", {"results.log", "folder for the answers, safe from crashes; kept between runs"}},
         {"out", {"results.json", "file for all answers, written at the end"}},
         {"story", {"", "file for a record of who did what"}},
         {"stats", {"", "file for the counts at the end"}},
         {"host", {"127.0.0.1", "address to listen on; everybody who reaches it is trusted"}},
         {"port", {"7070", "port to listen on, 0 for any"}},
         {"lease", {"5000", "milliseconds of silence before a worker counts as dead"}}});
    std::signal(SIGPIPE, SIG_IGN);
    const qb::Database db(args.text("db"));
    const Work work = make_work(db, load_plan(args.text("plan")), code_version());

    Coordinator::Setup setup;
    setup.log = args.text("log");
    setup.story = args.text("story");
    setup.rules.lease_ms = std::max<std::uint64_t>(args.number("lease"), 50);
    Coordinator c(work, setup);
    const int port = c.bind(args.text("host"), static_cast<int>(args.number("port")));
    std::cerr << work.jobs.size() << " jobs on " << work.datasets.size() << " stocks and days, "
              << c.book().counts().from_log << " answers known already\nlistening on port " << port
              << std::endl;
    c.run(true);

    const auto errors = c.book().errors();
    write_results(args.text("out"), results_file(work, c.book().answers(), errors));
    const json stats = c.status();
    if (args.on("stats")) qb::backtest::write_file(args.text("stats"), stats);
    std::cerr << stats.dump() << '\n';
    for (const auto& [key, why] : errors) std::cerr << "job " << key << ": " << why << '\n';
    return errors.empty() ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << "qb_coordinator: " << e.what() << '\n';
    return 1;
}
