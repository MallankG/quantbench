// The HTTP server behind the website. Read-only.
#include <csignal>

#include "qb/commit.hpp"
#include "qb/query/options.hpp"
#include "qb/server/lab_routes.hpp"
#include "qb/server/market_routes.hpp"
#include "qb/server/query_routes.hpp"

int main(int argc, char** argv) try {
    const char* port = std::getenv("PORT");  // the hosting service chooses it
    const qb::query::Options args(
        argc, argv, "Serves a tick database over HTTP, for the website.",
        {{"db", {"demo-db", "folder of the database"}},
         {"ask", {"", "JSON file with the prepared questions"}},
         {"model", {"", "price-move model (.qbm) for /predict"}},
         {"host", {"0.0.0.0", "address to listen on"}},
         {"port", {port ? port : "8080", "port to listen on"}},
         {"threads", {"", "threads per question (all cores, at most 4)"}}});
    // The first program in a container ignores SIGTERM unless somebody waits for
    // it. Blocked here, so that every thread that starts later has it blocked too.
    sigset_t stop;
    sigemptyset(&stop);
    sigaddset(&stop, SIGTERM);
    sigaddset(&stop, SIGINT);
    pthread_sigmask(SIG_BLOCK, &stop, nullptr);
    std::signal(SIGPIPE, SIG_IGN);  // a visitor who hangs up must not end the program

    const std::uint64_t cores = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
    const std::uint64_t threads =
        args.on("threads") ? std::clamp<std::uint64_t>(args.number("threads"), 1, 64) : cores;
    qb::server::Service service(args.text("db"), static_cast<unsigned>(threads));
    if (args.on("ask"))
        service.questions = qb::server::load_questions(args.text("ask"), service.catalog);

    httplib::Server server;
    qb::server::Api api(server, service);
    // Where there is no git folder to ask during the build, the host says it at run time.
    const char* told = std::getenv("VERCEL_GIT_COMMIT_SHA");
    const std::string commit = std::string_view(qb::kCommit) == "unknown" && told != nullptr
                                   ? std::string(told).substr(0, 12)
                                   : std::string(qb::kCommit);
    qb::server::add_query_routes(api, commit);
    qb::server::add_market_routes(api);
    std::optional<qb::model::ModelFile> model;
    if (args.on("model")) model = qb::model::ModelFile::load(args.text("model"));
    qb::server::Workshop workshop;
    qb::server::add_lab_routes(api, workshop, model ? &*model : nullptr);
    api.finish();

    if (!server.bind_to_port(args.text("host"), static_cast<int>(args.number("port"))))
        throw std::runtime_error("cannot listen on port " + args.text("port"));
    std::thread waiter([&] {
        int signal = 0;
        sigwait(&stop, &signal);
        server.stop();
    });
    std::cerr << "listening on port " << args.text("port") << std::endl;
    const bool ok = server.listen_after_bind();
    if (!ok) pthread_kill(waiter.native_handle(), SIGTERM);  // it still waits
    waiter.join();
    return ok ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << "qb_server: " << e.what() << '\n';
    return 1;
}
