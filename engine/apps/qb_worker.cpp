// Runs backtests for a coordinator until there are none left.
//   qb_worker --at 10.0.0.1:7070 --threads 8
#include <csignal>

#include "qb/cluster/worker.hpp"
#include "qb/query/options.hpp"

int main(int argc, char** argv) try {
    using namespace qb::cluster;
    char host[64] = "worker";
    ::gethostname(host, sizeof host - 1);
    const qb::query::Options args(
        argc, argv, "Borrows backtests from a coordinator, runs them and sends the answers.",
        {{"at", {"127.0.0.1:7070", "address of the coordinator"}},
         {"name",
          {std::string(host) + "-" + std::to_string(::getpid()), "how the records call it"}},
         {"threads", {"1", "backtests at the same time"}},
         {"ahead", {"1", "jobs that wait here, so that no thread waits for the network"}},
         {"keep", {"2", "stocks and days in memory, 50 to 500 MB each on a busy day"}},
         {"cache", {"/tmp/qb-worker", "folder for stocks and days that were fetched"}},
         {"patience", {"60", "seconds without a coordinator before giving up"}}});
    std::signal(SIGPIPE, SIG_IGN);
    const std::string at = args.text("at");
    const std::size_t colon = at.rfind(':');
    if (colon == at.npos)
        throw std::invalid_argument("--at needs an address such as 10.0.0.1:7070");
    Worker::Setup s;
    s.host = at.substr(0, colon);
    s.port = std::stoi(at.substr(colon + 1));
    s.name = args.text("name");
    s.version = code_version();
    s.cache = args.text("cache");
    s.threads =
        static_cast<std::uint32_t>(std::clamp<std::uint64_t>(args.number("threads"), 1, 1'024));
    s.ahead = static_cast<std::uint32_t>(std::min<std::uint64_t>(args.number("ahead"), 1'024));
    s.keep = args.number("keep");
    s.patience = std::chrono::seconds(args.number("patience"));
    Worker(s).run();
} catch (const std::exception& e) {
    std::cerr << "qb_worker: " << e.what() << '\n';
    return 1;
}
