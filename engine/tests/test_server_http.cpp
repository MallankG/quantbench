// A real server on a real socket, with a real (small) database on disk.
#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>

#include "le/demo/replay.hpp"
#include "le/net/socket.hpp"
#include "qb/query/reference.hpp"
#include "qb/server/lab_routes.hpp"
#include "qb/server/market_routes.hpp"
#include "qb/server/query_routes.hpp"

namespace {
using namespace qb;
using namespace qb::server;

class ServerTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        root_ = std::filesystem::temp_directory_path() /
                ("qb_server_test_" + std::to_string(::getpid()));
        const auto bytes = le::demo::make_day(11, 3);
        DayWriter writer(root_, "2030-01-07");
        std::map<le::SymbolId, std::string> names;
        ItchDecoder d(
            [&](le::SymbolId s, const Event& e) {
                writer.append(e.type == EventType::System ? std::string(kMarketSymbol) : names[s],
                              e);
            },
            [&](le::SymbolId s, const std::string& name) { names[s] = name; });
        d.buffer(bytes.data(), bytes.size());
        writer.finish();

        service_ = std::make_unique<Service>(root_, 2);
        service_->limits.max_time = std::chrono::seconds(30);  // tests also run on slow, busy machines
        service_->questions = json::array({{{"id", "one"}}});
        http_ = std::make_unique<httplib::Server>();
        api_ = std::make_unique<Api>(*http_, *service_);
        add_query_routes(*api_, "abc123");
        add_market_routes(*api_);
        add_lab_routes(*api_, workshop_, nullptr);
        api_->get("/api/broken",
                  [](const Params&) -> json { throw std::runtime_error("secret /path/to/file"); });
        api_->finish();
        port_ = http_->bind_to_any_port("127.0.0.1");
        thread_ = std::thread([] { http_->listen_after_bind(); });
        http_->wait_until_ready();
    }
    static void TearDownTestSuite() {
        http_->stop();
        thread_.join();
        api_.reset(), http_.reset(), service_.reset();
        std::filesystem::remove_all(root_);
    }

    struct Answer {
        int status;
        json body;
        httplib::Headers headers;
    };
    static Answer read(const httplib::Result& r) {
        EXPECT_TRUE(r) << httplib::to_string(r.error());
        if (!r) return {0, {}, {}};
        EXPECT_EQ(r->get_header_value("Content-Type"), "application/json");
        EXPECT_EQ(r->get_header_value("X-Content-Type-Options"), "nosniff");
        EXPECT_EQ(r->get_header_value_count("EXCEPTION_WHAT"), 0U);
        return {r->status, json::parse(r->body, nullptr, false), r->headers};
    }
    static httplib::Client client() { return httplib::Client("127.0.0.1", port_); }
    static Answer get(const std::string& path) { return read(client().Get(path)); }
    static Answer post(const std::string& path, const std::string& body) {
        return read(client().Post(path, body, "application/json"));
    }
    static std::string code(const Answer& a) { return a.body["error"]["code"]; }

    static inline Workshop workshop_;
    static inline std::string root_;
    static inline std::unique_ptr<Service> service_;
    static inline std::unique_ptr<httplib::Server> http_;
    static inline std::unique_ptr<Api> api_;
    static inline std::thread thread_;
    static inline int port_ = 0;
};

TEST_F(ServerTest, HealthSchemaAndQuestions) {
    const Answer h = get("/api/health");
    EXPECT_EQ(h.status, 200);
    EXPECT_EQ(h.body["commit"], "abc123");
    EXPECT_EQ(h.body["data"], "made-up");
    EXPECT_EQ(h.body["symbols"], json({"ACME", "BOLT", "CRUX"}));
    EXPECT_EQ(get("/api/schema").body["tables"].size(), 3U);
    EXPECT_EQ(get("/api/ask").body[0]["id"], "one");
}
TEST_F(ServerTest, AnswersAQuery) {
    const json plan{{"table", "trades"},
                    {"day", "2030-01-07"},
                    {"symbol", "all"},
                    {"group_by", {"symbol"}},
                    {"select", {{{"fn", "sum"}, {"col", "qty"}, {"as", "shares"}}}}};
    const Answer a = post("/api/query", plan.dump());
    ASSERT_EQ(a.status, 200) << a.body;
    EXPECT_EQ(
        a.body["columns"],
        json::parse(R"([{"name": "symbol", "type": "text"}, {"name": "shares", "type": "int"}])"));
    const query::Plan p = query::parse_plan(plan, service_->catalog);
    const query::Result slow = query::run_reference(service_->db, p);
    ASSERT_EQ(a.body["rows"].size(), 3U);
    EXPECT_EQ(a.body["rows"], to_json(slow, p)["rows"]);
    EXPECT_EQ(a.body["plan"]["limit"], 1000);
}
TEST_F(ServerTest, RefusalsAreJsonAndSayWhy) {
    const Answer a = post("/api/query", R"({"table": "tapes"})");
    EXPECT_EQ(a.status, 400);
    EXPECT_EQ(code(a), "unknown_table");
    EXPECT_EQ(a.body["error"]["choices"].size(), 3U);
    EXPECT_EQ(code(post("/api/query", "{nonsense")), "bad_json");
    EXPECT_EQ(code(post("/api/query", "")), "bad_json");
    EXPECT_EQ(code(post("/api/query", "{\"table\": \"\xff\xfe\"}")), "bad_json");
    EXPECT_EQ(get("/api/nothing").status, 404);
    EXPECT_EQ(code(get("/api/nothing")), "not_found");
    EXPECT_EQ(get("/").status, 404);
    EXPECT_EQ(post("/api/nothing", "{}").status, 404);
    EXPECT_EQ(read(client().Delete("/api/query")).status, 405);
    EXPECT_EQ(read(client().Put("/api/query", "{}", "application/json")).status, 405);
    EXPECT_EQ(code(get("/api/book?day=2030-01-07&symbol=ACME")), "missing_key");
    EXPECT_EQ(code(get("/api/book?day=2030-01-07&symbol=ACME&time=soon")), "bad_value");
    EXPECT_EQ(code(get("/api/book?day=2030-01-07&symbol=ACME&time=09:31&levels=1000")),
              "bad_value");
    EXPECT_EQ(code(get("/api/book?day=..&symbol=ACME&time=09:31")), "unknown_day");
    EXPECT_EQ(code(get("/api/candles?day=2030-01-07&symbol=%2e%2e%2f_MARKET")), "unknown_symbol");
    EXPECT_EQ(code(get("/api/candles?day=2030-01-07&symbol=ACME&bucket=soon")), "bad_value");
}
TEST_F(ServerTest, AFaultOfOursStaysInTheLog) {
    const Answer a = get("/api/broken");
    EXPECT_EQ(a.status, 500);
    EXPECT_EQ(a.body.dump().find("secret"), std::string::npos);
}
TEST_F(ServerTest, LargeBodiesAreRefusedHoweverTheyCome) {
    EXPECT_EQ(post("/api/query", std::string(64 * 1024, ' ')).status, 400);  // allowed, but no JSON
    EXPECT_EQ(post("/api/query", std::string(64 * 1024 + 1, ' ')).status, 413);
    std::size_t sent = 0;
    const auto pieces = client().Post(
        "/api/query",
        [&](std::size_t, httplib::DataSink& sink) {
            const std::string piece(8'000, ' ');
            sink.write(piece.data(), piece.size());
            if ((sent += piece.size()) >= 80'000) sink.done();
            return true;
        },
        "application/json");
    // The server hangs up while the rest is still on its way, so on a busy machine the
    // visitor may lose the answer. Being let in is the only wrong outcome.
    if (pieces) {
        EXPECT_EQ(pieces->status, 413);
    }
    EXPECT_EQ(get("/api/health").status, 200);
}
// A visitor who never finishes a line, or never stops sending lines, must be sent
// away before the server's memory is full.
TEST_F(ServerTest, EndlessHeadersAreCutOff) {
#ifndef CPPHTTPLIB_HEADER_MAX_COUNT
    GTEST_SKIP() << "this cpp-httplib is older than the one in CMakeLists.txt and has no such limit";
#endif
    const auto taken = [&](const std::string& start, const std::string& piece) {
        const le::net::Fd fd = le::net::tcp_connect({"127.0.0.1", static_cast<std::uint16_t>(port_)});
        ::fcntl(fd.get(), F_SETFL, 0);  // wait for room
        const timeval patience{2, 0};
        ::setsockopt(fd.get(), SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
        std::size_t all = 0;
        for (std::string next = start; all < 64'000'000; next = piece) {
            const ssize_t n = ::send(fd.get(), next.data(), next.size(), MSG_NOSIGNAL);
            if (n <= 0) break;
            all += static_cast<std::size_t>(n);
        }
        return all;
    };
    const std::string start = "GET /api/health HTTP/1.1\r\n";
    EXPECT_LT(taken(start, std::string(10'000, 'x')), 16'000'000U);
    std::string lines;
    for (int i = 0; i < 1000; ++i) lines += "a: b\r\n";
    EXPECT_LT(taken(start, lines), 16'000'000U);
    EXPECT_LT(taken("POST /api/query HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",
                    std::string(10'000, '1')),
              16'000'000U);
    EXPECT_EQ(get("/api/health").status, 200);
}
TEST_F(ServerTest, OneRequestPerConnection) {
    httplib::Client c = client();
    c.set_keep_alive(true);
    const auto r = c.Get("/api/health");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->get_header_value("Connection"), "close");
}
// The same book as LatencyEngine builds from the raw file, at a moment in the middle.
TEST_F(ServerTest, BookIsTheMarketAtThatMoment) {
    const auto bytes = le::demo::make_day(11, 3);
    std::uint64_t until = 0;
    ASSERT_TRUE(parse_time("09:31:30", until));
    le::MarketBook raw(1U << 16);
    for (std::size_t at = 0; at + 2 <= bytes.size();) {
        const std::size_t len = le::itch::load_be<std::uint16_t>(&bytes[at]);
        if (le::itch::load_be48(&bytes[at + 2 + 5]) >= until) break;
        raw.apply(&bytes[at + 2], len);
        at += 2 + len;
    }
    const le::Bbo best = raw.bbo(raw.find_symbol("BOLT"));
    const json b = get("/api/book?day=2030-01-07&symbol=BOLT&time=09:31:30&levels=4").body;
    ASSERT_EQ(b["bids"].size(), 4U);
    EXPECT_EQ(b["bids"][0][0], best.bid / 10'000.0);
    EXPECT_EQ(b["bids"][0][1], best.bid_qty);
    EXPECT_EQ(b["asks"][0][0], best.ask / 10'000.0);
    EXPECT_EQ(b["asks"][0][1], best.ask_qty);
    EXPECT_GE(b["bids"][0][2].get<int>(), 1);
    EXPECT_GT(b["bids"][0][0], b["bids"][1][0]);
    EXPECT_LT(b["asks"][0][0], b["asks"][1][0]);
    EXPECT_TRUE(b["trading"]);
    EXPECT_LT(b["ts"].get<std::string>(), "09:31:30");
    // Before the first event there is nothing.
    const json empty = get("/api/book?day=2030-01-07&symbol=BOLT&time=04:00").body;
    EXPECT_TRUE(empty["bids"].empty() && empty["last_trade"].is_null());
}
TEST_F(ServerTest, CandlesAddUpToTheDay) {
    const json c = get("/api/candles?day=2030-01-07&symbol=ACME&bucket=1m").body;
    ASSERT_EQ(c.size(), 3U);
    std::int64_t shares = 0;
    for (const json& k : c) {
        shares += k["v"].get<std::int64_t>();
        EXPECT_LE(k["l"], k["o"]);
        EXPECT_GE(k["h"], k["c"]);
    }
    EXPECT_EQ(c[0]["t"], "09:30:00");
    const json total =
        post("/api/query", R"({"table": "trades", "day": "2030-01-07", "symbol": "ACME",
        "select": [{"fn": "sum", "col": "qty"}]})")
            .body;
    EXPECT_EQ(total["rows"][0][0], shares);
}
TEST_F(ServerTest, ManyVisitorsAtOnce) {
    const std::string plan =
        R"({"table": "quotes", "day": "all", "symbol": "all", "to": "10:30", "group_by": ["bucket:1s", "symbol"],
        "select": [{"fn": "twavg", "col": "mid"}, {"fn": "count"}], "limit": 1000})";
    const json expected = post("/api/query", plan).body["rows"];
    std::vector<std::thread> visitors;
    std::atomic<int> right{0};
    for (int v = 0; v < 8; ++v)
        visitors.emplace_back([&] {
            for (int i = 0; i < 10; ++i) right += post("/api/query", plan).body["rows"] == expected;
        });
    for (auto& v : visitors) v.join();
    EXPECT_EQ(right, 80);
}
TEST_F(ServerTest, LabsAnswer) {
    const Answer price = post("/api/price", R"({"type":"put","style":"american","spot":36,
        "strike":40,"rate":0.06,"vol":0.2,"years":1,"dividend":0})");
    ASSERT_EQ(price.status, 200) << price.body;
    EXPECT_NEAR(price.body["reference"].get<double>(), 4.48, 0.02) << price.body;

    const Answer vol = post("/api/implied-vol", R"({"type":"call","style":"european","spot":100,
        "strike":100,"rate":0.03,"price":7.485087593912603,"years":1,"dividend":0})");
    ASSERT_EQ(vol.status, 200) << vol.body;
    EXPECT_NEAR(vol.body["vol"].get<double>(), 0.15, 1e-6);

    const json run{{"day", "2030-01-07"}, {"symbol", "ACME"}, {"strategy", "maker"},
                   {"from", "09:30"},     {"to", "09:32"}};
    const Answer test = post("/api/backtest", run.dump());
    ASSERT_EQ(test.status, 200) << test.body;
    EXPECT_GT(test.body["events"].get<int>(), 1000);
    EXPECT_EQ(test.body["hash"], post("/api/backtest", run.dump()).body["hash"]);

    const Answer hedge = post("/api/hedge", R"({"source":"simulated","rebalances":[21,84],"paths":2000})");
    ASSERT_EQ(hedge.status, 200) << hedge.body;
    EXPECT_EQ(hedge.body["points"].size(), 2U);
}
TEST_F(ServerTest, LabsRefuseNonsense) {
    EXPECT_EQ(post("/api/price", R"({"type":"put"})").status, 400);
    EXPECT_EQ(post("/api/price", "[]").status, 400);
    EXPECT_EQ(post("/api/implied-vol", R"({"price":"x"})").status, 400);
    EXPECT_EQ(code(post("/api/backtest", R"({"day":"../../etc","symbol":"ACME"})")), "unknown_day");
    EXPECT_EQ(code(post("/api/backtest", R"({"strategy":"rich"})")), "unknown_strategy");
    EXPECT_EQ(post("/api/hedge", R"({"source":"tape"})").status, 400);
    EXPECT_EQ(code(post("/api/hedge", R"({"source":"tape","day":"2030-01-07","symbol":"NOPE"})")),
              "unknown_symbol");
    EXPECT_EQ(code(post("/api/predict", "{}")), "no_model");
}

// A trade can come without a price. Then its bucket has none, and still an answer.
TEST(Candles, ATradeWithoutAPrice) {
    const std::string root = std::filesystem::temp_directory_path() /
                             ("qb_candles_" + std::to_string(::getpid()));
    {
        DayWriter w(root, "2030-01-07");
        Event e;
        e.type = EventType::Hidden, e.ts = 34'200 * kNanos, e.qty = 5;
        w.append("ACME", e);
        w.finish();
    }
    const Service s(root, 1);
    const json c = candles(s, "2030-01-07", "ACME", "1m");
    ASSERT_EQ(c.size(), 1U);
    EXPECT_TRUE(c[0]["o"].is_null());
    EXPECT_EQ(c[0]["v"], 5);
    std::filesystem::remove_all(root);
}

// Slow questions must not take all of the server's 8 threads just by waiting in line.
TEST(Workshop, OnlyAFewWaitInLine) {
    Workshop shop;
    std::atomic<bool> stop{false};
    std::atomic<int> served{0}, busy{0};
    std::vector<std::jthread> visitors;
    for (int i = 0; i < 8; ++i)
        visitors.emplace_back([&] {
            try {
                shop.with_a_place([&] {
                    while (!stop) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    return json();
                });
                ++served;
            } catch (const ApiError& e) {
                EXPECT_EQ(e.status, 503);
                ++busy;
            }
        });
    const auto start = std::chrono::steady_clock::now();
    while (busy < 4 && std::chrono::steady_clock::now() - start < std::chrono::seconds(3))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(busy, 4);
    stop = true;
    visitors.clear();
    EXPECT_EQ(served, 4);
}

TEST(Questions, EveryPlanIsCheckedAtTheStart) {
    const std::string path =
        std::filesystem::temp_directory_path() / ("qb_ask_" + std::to_string(::getpid()) + ".json");
    const query::Catalog c{{"2030-01-07"}, {{"2030-01-07", {"ACME"}}}};
    const auto load = [&](const std::string& text) {
        std::ofstream(path) << text;
        return load_questions(path, c);
    };
    const std::string plan =
        R"({"table": "trades", "day": "2030-01-07", "symbol": "ACME", "select": [{"fn": "count"}]})";
    EXPECT_EQ(load(R"([{"id": "a", "question": "How many?", "plan": )" + plan + "}]").size(), 1U);
    EXPECT_THROW(load(R"([{"id": "a", "question": "How many?", "plan": {}}])"), std::runtime_error);
    EXPECT_THROW(load(R"([{"id": "a", "plan": )" + plan + "}]"), std::runtime_error);
    EXPECT_THROW(load("{}"), std::runtime_error);
    // A question that the data cannot answer: only when it says so itself.
    const std::string no = R"([{"id": "a", "question": "Profit?", "plan": {"table": "earnings"})";
    EXPECT_THROW(load(no + "}]"), std::runtime_error);
    EXPECT_EQ(load(no + R"(, "refused": true}])")[0]["refused"], true);
    EXPECT_THROW(load(R"([{"id": "a", "question": "?", "refused": true, "plan": )" + plan + "}]"),
                 std::runtime_error);
    std::filesystem::remove(path);
}
}  // namespace
