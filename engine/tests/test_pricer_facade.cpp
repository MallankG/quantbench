// The one call behind POST /price and POST /implied-vol.
#include <gtest/gtest.h>

#include "qb/pricer/price_all.hpp"

namespace {
using namespace qb;
using nlohmann::json;

const json kBody = {{"type", "put"}, {"style", "american"}, {"spot", 36},
                    {"strike", 40},  {"rate", 0.06},        {"vol", 0.2},
                    {"years", 1},    {"steps", 200},        {"paths", 5'000}};

std::string code_of(const json& body, json (*answer)(const json&) = answer_price) {
    try {
        answer(body);
    } catch (const PricerError& e) {
        return e.code;
    }
    return "";
}

TEST(PriceAll, AmericanAnswerHasTheContractsShape) {
    const json a = answer_price(kBody);
    ASSERT_EQ(a["methods"].size(), 4U);
    EXPECT_NEAR(a["reference"].get<double>(), 4.486674, 2e-6);  // QuantLib's value
    for (const json& m : a["methods"]) {
        for (const char* key :
             {"name", "price", "error", "micros", "delta", "gamma", "vega", "theta", "note"})
            ASSERT_TRUE(m.contains(key)) << key;
        EXPECT_GT(m["micros"].get<double>(), 0);
        EXPECT_FALSE(m["note"].get<std::string>().empty());
    }
    EXPECT_EQ(a["methods"][0]["error"], nullptr);  // the formula answers another question here
    EXPECT_LT(a["methods"][0]["price"].get<double>(), 4);
    EXPECT_NEAR(a["methods"][1]["price"].get<double>(), 4.4867, 0.005);
    EXPECT_NEAR(a["methods"][2]["price"].get<double>(), 4.4867, 0.002);
    EXPECT_NEAR(a["methods"][3]["price"].get<double>(), 4.478, 0.1);
    EXPECT_EQ(a["methods"][3]["gamma"], nullptr);
}

TEST(PriceAll, EuropeanMethodsAgreeWithinTheirErrors) {
    for (const auto type : {OptionType::Put, OptionType::Call}) {
        const OptionSpec o{type, ExerciseStyle::European, 100, 110, 0.04, 0.02, 0.3, 0.8};
        const PriceReport r = price_all(o);
        const Greeks g = bs_greeks(o);
        ASSERT_EQ(r.methods.size(), 4U);
        EXPECT_EQ(r.reference, bs_price(o));
        for (const MethodPrice& m : r.methods) {
            EXPECT_NEAR(m.price, r.reference, 2 * m.error.value() + 1e-12) << m.name;
            EXPECT_NEAR(m.greeks.delta, g.delta, 5e-3) << m.name;
            EXPECT_NEAR(m.greeks.gamma, g.gamma, 5e-4) << m.name;
            EXPECT_NEAR(m.greeks.vega, g.vega, 0.5) << m.name;
            EXPECT_NEAR(m.greeks.theta, g.theta, 0.1) << m.name;
        }
    }
}

// Whoever claims an error must be about that close, up to a tenth of a cent.
TEST(PriceAll, ErrorsAreHonestAtTheEdges) {
    const auto check = [](const OptionSpec& o, const PriceSettings& s) {
        const PriceReport r = price_all(o, s);
        for (const MethodPrice& m : r.methods)
            if (m.error) {
                EXPECT_NEAR(m.price, r.reference, 3 * *m.error + 0.001)
                    << m.name << ", vol " << o.vol << ", steps " << s.steps;
            }
    };
    for (const auto type : {OptionType::Put, OptionType::Call}) {
        for (const double vol : {0.2, 1.0, 3.0})
            check({type, ExerciseStyle::European, 100, 100, 0.05, 0.02, vol, 10}, {});
        for (const int steps : {10, 15, 20, 39, 40})  // here both grids once had the same size
            check({type, ExerciseStyle::European, 100, 100, 0.05, 0.02, 0.2, 1}, {steps});
    }
}
TEST(PriceAll, GreeksOfAWildCallAreRight) {
    const OptionSpec o{OptionType::Call, ExerciseStyle::European, 100, 100, 0.05, 0.02, 3, 4};
    const Greeks g = bs_greeks(o), mc = price_monte_carlo(o, 100'000, 1).greeks;
    EXPECT_NEAR(mc.delta, g.delta, 0.01);
    EXPECT_NEAR(mc.gamma, g.gamma, 2e-6);
    EXPECT_NEAR(mc.vega, g.vega, 0.3);
    EXPECT_NEAR(mc.theta, g.theta, 0.1);
}
TEST(PriceAll, NoErrorIsClaimedWhenNoPathPays) {
    for (const auto style : {ExerciseStyle::European, ExerciseStyle::American}) {
        const OptionSpec o{OptionType::Put, style, 100, 50, 0.05, 0, 0.2, 0.2};
        const MethodPrice m = price_all(o).methods[3];
        EXPECT_EQ(m.price, 0);
        EXPECT_FALSE(m.error.has_value()) << m.name;
    }
}
// Without dividends a call is never used early, so the formula is the truth here too.
TEST(PriceAll, ReferenceHoldsWhenInterestDwarfsVolatility) {
    const OptionSpec o{OptionType::Call, ExerciseStyle::American, 100, 2'000, 0.3, 0, 0.01, 10};
    EXPECT_NEAR(price_all(o).reference, bs_price(o), 1e-3);
    EXPECT_NEAR(implied_vol(o, bs_price(o)).vol, o.vol, 1e-5);
}

TEST(PriceAll, RefusesBadRequestsWithACode) {
    const auto with = [](const char* key, json value) {
        json b = kBody;
        b[key] = std::move(value);
        return code_of(b);
    };
    EXPECT_EQ(code_of(kBody), "");
    EXPECT_EQ(with("type", "straddle"), "bad_field");
    EXPECT_EQ(with("style", 5), "bad_field");
    EXPECT_EQ(with("spot", "36"), "bad_field");
    EXPECT_EQ(with("spot", nullptr), "bad_field");
    EXPECT_EQ(with("spot", -36), "bad_spot");
    EXPECT_EQ(with("strike", 1e300), "bad_strike");
    EXPECT_EQ(with("vol", 0), "bad_vol");
    EXPECT_EQ(with("years", 1'000), "bad_years");
    EXPECT_EQ(with("rate", -0.01), "bad_rate");
    EXPECT_EQ(with("dividend", 7), "bad_dividend");
    for (const json& n :
         {json(0), json(-5), json(1e300), json(2'001), json(18'446'744'073'709'551'615U)}) {
        EXPECT_EQ(with("steps", n), "bad_steps");
        if (n != 2'001) {
            EXPECT_EQ(with("paths", n), "bad_paths");
        }
    }
    json missing = kBody;
    missing.erase("vol");
    EXPECT_EQ(code_of(missing), "missing_field");
    for (const json& junk : {json(nullptr), json::array({1, 2}), json("x"), json(3)})
        EXPECT_EQ(code_of(junk), "bad_body");
}

TEST(PriceAll, WorkIsLimited) {
    json b = kBody;
    b["years"] = 10;
    b["paths"] = kMaxPaths;
    const json a = answer_price(b);
    const std::string note = a["methods"][3]["note"];
    EXPECT_TRUE(note.starts_with("20000 random paths (cut")) << note;
}

TEST(ImpliedVolAnswer, HasTheTrail) {
    json b = kBody;
    b.erase("vol");
    b["price"] = 4.486674;
    const json a = answer_implied_vol(b);
    EXPECT_NEAR(a["vol"].get<double>(), 0.2, 2e-5);
    ASSERT_GT(a["iterations"].size(), 2U);
    EXPECT_EQ(a["iterations"][0]["step"], "start");
    EXPECT_NEAR(a["iterations"].back()["price"].get<double>(), 4.486674, 1e-5);
    b["price"] = 3;
    EXPECT_EQ(code_of(b, answer_implied_vol), "price_too_low");
    b["price"] = 41;
    EXPECT_EQ(code_of(b, answer_implied_vol), "price_too_high");
    b.erase("price");
    EXPECT_EQ(code_of(b, answer_implied_vol), "missing_field");
}
}  // namespace
