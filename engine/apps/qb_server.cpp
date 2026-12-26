// The HTTP server behind the website. Read-only.
#include <cstdlib>

#include "httplib.h"
#include "nlohmann/json.hpp"
#include "qb/commit.hpp"

int main() {
    httplib::Server server;
    server.Get("/api/health", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(nlohmann::json{{"ok", true}, {"commit", qb::kCommit}}.dump(),
                        "application/json");
    });
    const char* port = std::getenv("PORT");
    return server.listen("0.0.0.0", port ? std::atoi(port) : 8080) ? 0 : 1;
}
