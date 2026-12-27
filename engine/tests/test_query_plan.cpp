// The way in from JSON: what is accepted, what is refused, and with which words.
#include <gtest/gtest.h>
#include <pthread.h>

#include <functional>

#include "qb/query/describe.hpp"
#include "query_util.hpp"

namespace {
using namespace qb;
using namespace qb::query;
using nlohmann::json;

const Catalog& catalog() {
    static const Catalog c{{"2030-01-07", "2030-01-08"},
                           {{"2030-01-07", {"ACME", "BOLT"}}, {"2030-01-08", {"ACME"}}}};
    return c;
}
json good() {
    return json::parse(
        R"({"table": "quotes", "day": "2030-01-07", "symbol": "ACME", "from": "09:30", "to": "16:00",
        "where": [{"col": "spread", "op": ">", "value": 0.01}], "asof": {"table": "quotes", "cols": ["bid", "ask", "mid"]},
        "group_by": ["bucket:1m"], "select": [{"fn": "avg", "col": "spread", "as": "avg_spread"}],
        "order_by": [{"col": "avg_spread", "dir": "desc"}], "limit": 1})");
}
// The code of the refusal, or "ok".
std::string outcome(const json& j, std::vector<std::string>* choices = nullptr) {
    try {
        parse_plan(j, catalog());
        return "ok";
    } catch (const Refusal& e) {
        EXPECT_STRNE(e.what(), "");
        if (choices) *choices = e.choices;
        return e.code;
    }
}
std::string with(const char* key, json value) {
    json j = good();
    j[key] = std::move(value);
    return outcome(j);
}

TEST(QueryPlan, TheExampleOfTheContract) {
    const Plan p = parse_plan(good(), catalog());
    EXPECT_EQ(p.table, TableId::Quotes);
    EXPECT_EQ(p.from, 34'200 * kNanos);
    EXPECT_EQ(p.where[0].test.lo, 101);  // more than 100 units of 1/10000 dollar
    EXPECT_EQ(p.group_by[0].width, 60 * kNanos);
    EXPECT_EQ(p.order_by[0].output, 1U);
    EXPECT_TRUE(p.order_by[0].descending);
    EXPECT_EQ(p.asof.size(), 3U);
}
TEST(QueryPlan, UnknownNamesAreRefusedWithTheValidOnes) {
    std::vector<std::string> ok;
    json j = good();
    j["select"][0]["col"] = "sprd";
    EXPECT_EQ(outcome(j, &ok), "unknown_column");
    EXPECT_NE(std::find(ok.begin(), ok.end(), "spread"), ok.end());
    EXPECT_NE(std::find(ok.begin(), ok.end(), "quote.mid"), ok.end());
    j = good(), j["symbol"] = "MSFT";
    EXPECT_EQ(outcome(j, &ok), "unknown_symbol");
    EXPECT_EQ(ok, (std::vector<std::string>{"ACME", "BOLT"}));
    j = good(), j["day"] = "2030-01-08", j["symbol"] = "BOLT";  // only there on the other day
    EXPECT_EQ(outcome(j, &ok), "unknown_symbol");
    EXPECT_EQ(ok, std::vector<std::string>{"ACME"});
    j = good(), j["select"][0]["fn"] = "median";
    EXPECT_EQ(outcome(j, &ok), "unknown_function");
    EXPECT_EQ(ok.size(), 10U);
    EXPECT_EQ(with("table", "orders"), "unknown_table");
    EXPECT_EQ(with("day", "2030-01-09"), "unknown_day");
    EXPECT_EQ(with("day", "../2030-01-07"), "unknown_day");
    EXPECT_EQ(with("symbol", {"ACME", "../../etc/passwd"}), "unknown_symbol");
    EXPECT_EQ(with("filter", 1), "unknown_key");
    EXPECT_EQ(with("group_by", {"spread"}), "bad_group");
    EXPECT_EQ(with("group_by", {"minute"}), "unknown_column");
    EXPECT_EQ(with("order_by", {{{"col", "spread"}}}), "unknown_column");  // not an output column
    EXPECT_EQ(with("where", {{{"col", "spread"}, {"op", "like"}, {"value", 1}}}), "unknown_op");
    EXPECT_EQ(with("where", {{{"col", "spread"}, {"op", ">"}, {"value", 1}, {"or", 2}}}),
              "unknown_key");
    EXPECT_EQ(with("asof", {{"table", "trades"}, {"cols", {"price"}}}), "unknown_table");
}
TEST(QueryPlan, WrongTypesAndValuesAreRefused) {
    EXPECT_EQ(outcome(json::array()), "bad_type");
    EXPECT_EQ(outcome(json::object()), "missing_key");
    EXPECT_EQ(with("day", 5), "bad_type");
    EXPECT_EQ(with("day", json::array()), "bad_value");
    EXPECT_EQ(with("from", "half past nine"), "bad_value");
    EXPECT_EQ(with("from", "16:00"), "bad_value");  // not before "to"
    EXPECT_EQ(with("limit", 0), "bad_value");
    EXPECT_EQ(with("limit", 1001), "bad_value");
    EXPECT_EQ(with("limit", -1), "bad_value");
    EXPECT_EQ(with("limit", 2.5), "bad_value");
    EXPECT_EQ(with("limit", 1e300), "bad_value");
    EXPECT_EQ(with("where", {{{"col", "spread"}, {"op", ">"}, {"value", "wide"}}}), "bad_type");
    EXPECT_EQ(with("where", {{{"col", "spread"}, {"op", ">"}, {"value", 1e300}}}), "bad_value");
    EXPECT_EQ(with("where", {{{"col", "bid_qty"}, {"op", ">"}, {"value", 18446744073709551615U}}}),
              "bad_value");
    EXPECT_EQ(with("where", {{{"col", "symbol"}, {"op", "="}, {"value", "ACME"}}}), "bad_value");
    for (const char* bucket : {"bucket:", "bucket:0s", "bucket:1", "bucket:1d", "bucket:-1s",
                               "bucket:25h", "bucket:1.5s", "bucket:99999999999s", "bucket:1s ",
                               // hours whose nanoseconds are just past 2^64
                               "bucket:5124096h"})
        EXPECT_EQ(with("group_by", {bucket}), "bad_value") << bucket;
    json j = good();
    j["select"].push_back(j["select"][0]);
    EXPECT_EQ(outcome(j), "bad_value");  // two outputs with one name
    j = good(), j["select"].push_back("bid");
    EXPECT_EQ(outcome(j), "bad_value");  // functions and plain columns
    j = good(), j["select"][0]["as"] = "a b";
    EXPECT_EQ(outcome(j), "bad_value");
}
TEST(QueryPlan, FunctionsThatMeanNothingAreRefused) {
    EXPECT_EQ(with("select", {{{"fn", "sum"}, {"col", "ts"}, {"as", "avg_spread"}}}),
              "bad_function");
    EXPECT_EQ(with("select", {{{"fn", "vwap"}, {"as", "avg_spread"}}}),
              "bad_value");  // quotes have no trades
    EXPECT_EQ(with("select", {{{"fn", "sum"}, {"as", "avg_spread"}}}), "missing_key");
    json trades{{"table", "trades"},
                {"day", "2030-01-07"},
                {"symbol", "ACME"},
                {"select", {{{"fn", "twavg"}, {"col", "price"}}}}};
    EXPECT_EQ(outcome(trades), "bad_value");
    trades["select"] = {"price", "quote.bid"};
    EXPECT_EQ(outcome(trades), "unknown_column");  // there is no join
}
TEST(QueryPlan, SizesHaveLimits) {
    json j = good();
    j["where"] = json(17, j["where"][0]);
    EXPECT_EQ(outcome(j), "too_many");
    j = good(), j["where"][0] = {{"col", "bid_qty"}, {"op", "in"}, {"value", json(257, 1)}};
    EXPECT_EQ(outcome(j), "too_many");
    j = good(), j["day"] = json(65, "2030-01-07");
    EXPECT_EQ(outcome(j), "too_many");
    EXPECT_THROW(parse_plan_text(std::string(64 * 1024 + 1, ' '), catalog()), Refusal);
    EXPECT_THROW(parse_plan_text(std::string(60'000, '['), catalog()),
                 Refusal);  // deep, but no crash
    EXPECT_THROW(parse_plan_text("{\"table\": ", catalog()), Refusal);
    // A list in a list in a list ..., where a name belongs. On a small stack, as threads can have.
    const std::string deep = std::string(32'000, '[') + std::string(32'000, ']');
    std::string code;
    pthread_attr_t small;
    pthread_attr_init(&small);
    pthread_attr_setstacksize(&small, 1U << 20);
    pthread_t thread;
    const std::function<void()> ask = [&] {
        try {
            parse_plan_text(R"({"table": "events", "day": "2030-01-07", "symbol": "ACME",
                "select": ["seq"], "where": [{"col": "type", "op": "=", "value": )" + deep + "}]}",
                            catalog());
        } catch (const Refusal& e) {
            code = e.code;
        }
    };
    ASSERT_EQ(pthread_create(&thread, &small, [](void* f) -> void* {
        (*static_cast<const std::function<void()>*>(f))();
        return nullptr;
    }, const_cast<std::function<void()>*>(&ask)), 0);
    pthread_join(thread, nullptr);
    pthread_attr_destroy(&small);
    EXPECT_EQ(code, "bad_value");
    // A long name from outside is cut short in the message.
    try {
        json k = good();
        k["table"] = std::string(50'000, 'x') + "\n\x01";
        parse_plan(k, catalog());
        FAIL();
    } catch (const Refusal& e) {
        EXPECT_LT(std::string(e.what()).size(), 200U);
    }
}
// What we echo is exactly what ran, so it can be sent again.
TEST(QueryPlan, ThereAndBackAgain) {
    std::mt19937_64 rng(3);
    const Catalog c = catalog_of(util::random_db(1));
    for (int i = 0; i < 3000; ++i) {
        const json first = to_json(parse_plan(util::random_plan(rng, c), c));
        ASSERT_EQ(to_json(parse_plan(first, c)), first) << first;
    }
}
TEST(QueryPlan, AllMeansEverythingThatIsThere) {
    json j = good();
    j["day"] = "all", j["symbol"] = "all";
    const Plan p = parse_plan(j, catalog());
    EXPECT_EQ(p.days.size(), 2U);
    EXPECT_EQ(p.symbols, (std::vector<std::string>{"ACME", "BOLT"}));
}
TEST(QueryPlan, TheDictionaryIsComplete) {
    const json d = describe(catalog());
    ASSERT_EQ(d["tables"].size(), 3U);
    for (const json& t : d["tables"])
        for (const json& c : t["columns"]) {
            EXPECT_GT(c["text"].get<std::string>().size(), 10U) << c;
            EXPECT_FALSE(c["unit"].get<std::string>().empty()) << c;
        }
    // Every stored column of the database is explained, in the same order.
    const auto same = [](const auto& stored, std::span<const ColumnDef> described) {
        for (std::size_t i = 0; i < stored.size(); ++i) EXPECT_EQ(stored[i], described[i].name);
    };
    same(qb::kEventColumns, query::kEventColumns);
    same(qb::kQuoteColumns, query::kQuoteColumns);
    same(qb::kTradeColumns, query::kTradeColumns);
}
}  // namespace
