// The front door: requests, answers, parallel runs, and the simulated market.
#include <gtest/gtest.h>

#include "backtest_tape.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

TEST(BacktestRequest, RoundTripAndDefaults) {
    const json in = json::parse(R"({"day":"2025-12-09","symbol":"BOLT","strategy":"maker_ofi",
        "params":{"quote_qty":200,"half_spread":0.02,"signal_move":0.004},
        "latency_us":250,"fee_per_share":0.001,"fill_rule":"strict","from":"09:40","to":"09:50"})");
    const auto r = BacktestRequest::from_json(in);
    EXPECT_EQ(r.quote_qty, 200);
    EXPECT_EQ(r.fill_rule, FillRule::Strict);
    EXPECT_EQ(r.session().desk.latency_ns, 250'000U);
    EXPECT_EQ(maker_params(r).half_spread, 200);
    EXPECT_EQ(BacktestRequest::from_json(r.to_json()).to_json(), r.to_json());
    EXPECT_EQ(BacktestRequest::from_json(json::object()).to_json(), BacktestRequest{}.to_json());
}
TEST(BacktestRequest, RefusesNonsenseWithAReason) {
    const auto code = [](const char* text) {
        try {
            BacktestRequest::from_json(json::parse(text));
        } catch (const BadRequest& e) {
            EXPECT_GT(std::string(e.what()).size(), 10U);
            return e.code;
        }
        return std::string("accepted");
    };
    EXPECT_EQ(code("[]"), "bad_request");
    EXPECT_EQ(code(R"({"strategy":"moon"})"), "unknown_strategy");
    EXPECT_EQ(code(R"({"strategy":7})"), "bad_value");
    EXPECT_EQ(code(R"({"stratgy":"maker"})"), "unknown_field");
    EXPECT_EQ(code(R"({"params":{"size":1}})"), "unknown_param");
    EXPECT_EQ(code(R"({"params":[1]})"), "bad_value");
    EXPECT_EQ(code(R"({"params":{"quote_qty":0}})"), "bad_value");
    EXPECT_EQ(code(R"({"params":{"quote_qty":1.5}})"), "bad_value");
    EXPECT_EQ(code(R"({"params":{"gamma":0}})"), "bad_value");
    EXPECT_EQ(code(R"({"latency_us":-1})"), "bad_value");
    EXPECT_EQ(code(R"({"latency_us":1e300})"), "bad_value");
    EXPECT_EQ(code(R"({"latency_us":"fast"})"), "bad_value");
    EXPECT_EQ(code(R"({"fill_rule":"kind"})"), "bad_value");
    EXPECT_EQ(code(R"({"from":"10:00","to":"09:00"})"), "bad_time");
    EXPECT_EQ(code(R"({"from":"noon"})"), "bad_time");
    BacktestRequest r;
    r.strategy = "moon";  // built in code, not from JSON
    EXPECT_THROW(run_backtest([](auto&&) {}, r), BadRequest);
}
TEST(BacktestResult, HasTheShapeOfTheContract) {
    const std::vector<Event> day = made_up(2, 25);
    BacktestRequest r;
    r.to = "09:54";
    r.half_spread = 0.01;
    const json j = run_backtest(
                       [&](auto&& f) {
                           for (const Event& e : day) f(e);
                       },
                       r)
                       .to_json();
    for (const char* key :
         {"pnl_before", "pnl_after", "fills", "shares", "max_position", "rejected"})
        EXPECT_TRUE(j["summary"][key].is_number()) << key;
    EXPECT_GT(j["curve"].size(), 400U);
    EXPECT_LE(j["curve"].size(), 600U);
    for (const char* key : {"t", "before", "after", "position", "mid"})
        EXPECT_TRUE(j["curve"][5].contains(key)) << key;
    EXPECT_EQ(j["curve"].back()["before"], j["summary"]["pnl_before"]);
    EXPECT_EQ(j["curve"].back()["after"], j["summary"]["pnl_after"]);
    EXPECT_LE(j["fills"].size(), 200U);
    EXPECT_EQ(j["hash"].get<std::string>().size(), 16U);
    EXPECT_FALSE(j["caveat"].get<std::string>().empty());
    EXPECT_GT(j["micros"].get<double>(), 0);
}
TEST(BacktestResult, ADayWithNothingInItIsNotAnError) {
    const auto r = run_backtest([](auto&&) {}, BacktestRequest{});
    EXPECT_EQ(r.gross, 0);
    EXPECT_EQ(r.curve.size(), 1U);
    (void)r.to_json().dump();
}
TEST(BacktestResult, ABrokenDayIsAnErrorAndNotAResult) {
    Tape t;
    t.at(1).trade(7, 100);  // nobody ever added order 7
    EXPECT_THROW(run_backtest(
                     [&](auto&& f) {
                         for (const Event& e : t.events) f(e);
                     },
                     BacktestRequest{}),
                 std::runtime_error);
}
TEST(BacktestSweep, ThreadsChangeNothing) {
    const std::vector<Event> day = made_up(2, 8);
    std::vector<BacktestRequest> requests;
    for (const double half : {0.005, 0.01, 0.02})
        for (const double latency : {0.0, 100.0, 5'000.0}) {
            BacktestRequest r;
            r.to = "09:37";
            r.half_spread = half;
            r.latency_us = latency;
            requests.push_back(r);
        }
    const auto scan_for = [&](const BacktestRequest&) {
        return [&](auto&& f) {
            for (const Event& e : day) f(e);
        };
    };
    const auto one = sweep(requests, scan_for, 1), four = sweep(requests, scan_for, 4);
    for (std::size_t i = 0; i < requests.size(); ++i) {
        EXPECT_EQ(one[i].hash, four[i].hash);
        EXPECT_EQ(one[i].request.half_spread, requests[i].half_spread);
    }
    EXPECT_NE(one[0].hash, one[4].hash);
    requests[3].strategy = "moon";
    EXPECT_THROW(sweep(requests, scan_for, 4), BadRequest);
}

// ---------------------------------------------------------- simulated market

SessionConfig simulated_session() {
    BacktestRequest r;
    r.from = "10:00";
    r.to = "10:05";
    return r.session();
}
template <class S>
SimulatedMarket<S> simulate(S s, std::uint64_t seed) {
    return SimulatedMarket<S>(simulated_session(), std::move(s), CrowdConfig{.seed = seed});
}
TEST(SimulatedMarketTest, TradesForRealAndTheBooksAgree) {
    BacktestRequest r;
    r.half_spread = 0.01;
    auto m = simulate(Maker(maker_params(r)), 3);
    m.run();
    const auto& d = m.desk();
    EXPECT_GT(d.stats().passive_shares, 500U);
    std::int64_t cash = 0, held = 0;
    for (const Fill& f : d.fills()) {
        EXPECT_TRUE(f.cause == Cause::Matched || f.cause == Cause::Closing);
        const std::int64_t q = f.side == Side::Buy ? f.qty : -std::int64_t{f.qty};
        held += q;
        cash -= q * f.price;
    }
    EXPECT_EQ(held, 0);
    EXPECT_EQ(d.position(), 0);
    EXPECT_EQ(cash, d.cash());
    // Nothing of ours is left in the engine's book.
    for (const auto& side : m.engine().book(0).sides)
        side.for_each([&](std::int32_t, const le::Level& l) {
            for (le::OrderIdx i = l.head; i != le::kNil; i = m.engine().pool()[i].next)
                EXPECT_NE(m.engine().pool()[i].owner, SimulatedMarket<Maker>::kUs);
            return true;
        });
}
TEST(SimulatedMarketTest, SameSeedSameRun) {
    const Maker maker(maker_params(BacktestRequest{}));
    auto a = simulate(maker, 5), b = simulate(maker, 5), c = simulate(maker, 6);
    a.run();
    b.run();
    c.run();
    EXPECT_EQ(a.desk().hash(), b.desk().hash());
    EXPECT_EQ(a.engine().state_hash(), b.engine().state_hash());
    EXPECT_NE(a.desk().hash(), c.desk().hash());
}
TEST(SimulatedMarketTest, TheCrowdReactsToUs) {
    // The same crowd with and without us must end in another place. In the past market
    // our orders can never do that.
    auto with = simulate(Maker(maker_params(BacktestRequest{})), 8);
    auto without = simulate(always(le::Quotes{}), 8);
    with.run();
    without.run();
    EXPECT_NE(with.engine().state_hash(), without.engine().state_hash());
    EXPECT_TRUE(without.desk().fills().empty());
}
}  // namespace
