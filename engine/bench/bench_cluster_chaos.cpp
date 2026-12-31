// Many distributed runs in which workers and the coordinator are killed, frozen and slowed
// at random. The test does four of them, this does a hundred.
//   bench_cluster_chaos --apps engine/build/apps --rounds 100 --out results/part.json
// Prints the sums. A round that breaks a rule is reported with its seed.
#include <iostream>
#include <mutex>

#include "../tests/cluster_rig.hpp"
#include "qb/backtest/day_file.hpp"  // write_file
#include "qb/query/options.hpp"

int main(int argc, char** argv) try {
    using namespace qb::cluster;
    using namespace qb::cluster::rig;
    const qb::query::Options args(argc, argv, "Distributed runs with a lot of bad luck.",
                                  {{"apps", {"engine/build/apps", "folder of the programs"}},
                                   {"rounds", {"100", "how many runs"}},
                                   {"together", {"2", "runs at the same time"}},
                                   {"first", {"1000", "first seed"}},
                                   {"out", {"", "file for the sums"}}});
    const std::string folder =
        std::filesystem::temp_directory_path() / ("cluster-chaos-" + std::to_string(::getpid()));
    std::filesystem::create_directories(folder);
    const Files files{args.text("apps"), folder};
    files.prepare(kPlan, "2");
    std::mutex mutex;
    Harm all;
    int good = 0;
    std::vector<std::string> bad;
    const std::size_t rounds = args.number("rounds");
    qb::backtest::run_parallel(
        rounds, static_cast<unsigned>(args.number("together")), [&](std::size_t i) {
            const std::uint64_t seed = args.number("first") + i;
            const std::string name = "seed" + std::to_string(seed);
            Harm h;
            std::string error;
            try {
                Trial run(files, name);
                h = be_unkind(run, files, seed, 4s);
            } catch (const std::exception& e) {
                error = e.what();
            }
            const std::scoped_lock lock(mutex);
            all.worker_kills += h.worker_kills;
            all.worker_freezes += h.worker_freezes;
            all.slow_workers += h.slow_workers;
            all.coordinator_kills += h.coordinator_kills;
            all.coordinator_freezes += h.coordinator_freezes;
            if (error.empty()) {
                ++good;
                std::filesystem::remove_all(files.folder + "/" + name);
            } else {
                bad.push_back(name + ": " + error);
                std::cerr << bad.back() << " (its files stay in " << folder << ")\n";
            }
        });
    if (bad.empty()) std::filesystem::remove_all(folder);
    const json sums{{"rounds", rounds},
                    {"good", good},
                    {"jobs", 216},
                    {"worker_kills", all.worker_kills},
                    {"worker_freezes", all.worker_freezes},
                    {"slow_workers", all.slow_workers},
                    {"coordinator_kills", all.coordinator_kills},
                    {"coordinator_freezes", all.coordinator_freezes},
                    {"bad", bad}};
    std::cout << sums.dump(1) << '\n';
    if (args.on("out")) qb::backtest::write_file(args.text("out"), sums);
    return bad.empty() ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << "bench_cluster_chaos: " << e.what() << '\n';
    return 1;
}
