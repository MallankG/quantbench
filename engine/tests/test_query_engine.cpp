// The fast engine against answers worked out by hand, and against the slow one.
#include <gtest/gtest.h>
#include <sys/resource.h>

#include "qb/query/engine.hpp"
#include "qb/query/reference.hpp"
#include "query_util.hpp"

namespace {
using namespace qb;
using namespace qb::query;
using nlohmann::json;
using util::MemoryDb;

constexpr std::int64_t kSec = 1'000'000'000;
constexpr std::int64_t kOpen = 34'200 * kSec;  // 09:30

Pool& pool() {
    static Pool p(4);
    return p;
}
Result ask(const MemoryDb& db, const json& plan, RunOptions options = {}) {
    return run(db, parse_plan(plan, catalog_of(db)), pool(), options);
}
double number(const Cell& c) {
    if (const auto* i = std::get_if<std::int64_t>(&c)) return static_cast<double>(*i);
    return std::get<double>(c);
}

// Two stocks, eight quotes, five trades: small enough to work out on paper.
MemoryDb small_db(std::uint32_t block_rows = 2) {
    MemoryDb db(block_rows);
    auto& q = db.make("2030-01-07", "ACME", "quotes");
    //            seq  ts             bid     ask     bid_qty ask_qty
    q.add(QuoteRow{10, kOpen - kSec, 100'000, 100'300, 100, 300});
    q.add(QuoteRow{20, kOpen + kSec, 100'100, 100'200, 200, 200});
    q.add(QuoteRow{30, kOpen + 4 * kSec, 100'100, 0, 200, 0});  // no seller left
    q.add(QuoteRow{40, kOpen + 5 * kSec, 100'100, 100'500, 200, 600});
    auto& t = db.make("2030-01-07", "ACME", "trades");
    //            seq  ts            qty price   aggressor kind cross
    t.add(TradeRow{5, kOpen - 2 * kSec, 10, 99'000, 0, 1, 0});
    t.add(TradeRow{15, kOpen, 1000, 100'000, 0, 2, 'O'});
    t.add(TradeRow{20, kOpen + kSec, 100, 100'300, 1, 0, 0});  // seq 20: this trade made quote 20
    t.add(TradeRow{35, kOpen + 4 * kSec, 300, 100'100, -1, 0, 0});
    auto& u = db.make("2030-01-07", "BOLT", "trades");
    u.add(TradeRow{16, kOpen, 50, 200'000, 1, 0, 0});
    return db;
}

TEST(QueryEngine, CountSumAndVwap) {
    const auto db = small_db();
    const Result r = ask(db, {{"table", "trades"},
                              {"day", "2030-01-07"},
                              {"symbol", "ACME"},
                              {"from", "09:30"},
                              {"to", "16:00"},
                              {"select",
                               {{{"fn", "count"}},
                                {{"fn", "sum"}, {"col", "qty"}},
                                {{"fn", "vwap"}},
                                {{"fn", "sum"}, {"col", "notional"}},
                                {{"fn", "avg"}, {"col", "price"}}}}});
    ASSERT_EQ(r.rows.size(), 1U);
    EXPECT_EQ(number(r.rows[0][0]), 3);
    EXPECT_EQ(number(r.rows[0][1]), 1400);
    // 1000 at 10.00, 100 at 10.03, 300 at 10.01
    EXPECT_DOUBLE_EQ(number(r.rows[0][2]), (10'000 + 1'003 + 3'003) / 1400.0);
    EXPECT_DOUBLE_EQ(number(r.rows[0][3]), 14'006);
    EXPECT_DOUBLE_EQ(number(r.rows[0][4]), (10.00 + 10.03 + 10.01) / 3);
    EXPECT_EQ(r.columns[1].name, "sum_qty");
    EXPECT_EQ(r.stats.rows_matched, 3U);
    EXPECT_NE(r.notes.at(0).find("Auctions are included"), std::string::npos);
}
TEST(QueryEngine, FromIsIncludedAndToIsNot) {
    const auto db = small_db();
    const auto count = [&](const char* from, const char* to) {
        return number(ask(db, {{"table", "trades"},
                               {"day", "2030-01-07"},
                               {"symbol", "ACME"},
                               {"from", from},
                               {"to", to},
                               {"select", {{{"fn", "count"}}}}})
                          .rows[0][0]);
    };
    EXPECT_EQ(count("09:30", "09:30:01"), 1);
    EXPECT_EQ(count("09:30", "09:30:01.000000001"), 2);
    EXPECT_EQ(count("09:30:00.000000001", "09:30:01"), 0);
}
// The quote before the trade by seq, never the one that the trade itself made.
TEST(QueryEngine, AsOfJoinTakesTheQuoteStrictlyBefore) {
    const auto db = small_db();
    const Result r =
        ask(db, {{"table", "trades"},
                 {"day", "2030-01-07"},
                 {"symbol", "ACME"},
                 {"asof", {{"table", "quotes"}, {"cols", {"bid", "ask", "mid", "seq"}}}},
                 {"select", {"seq", "quote.seq", "quote.bid", "quote.mid"}}});
    ASSERT_EQ(r.rows.size(), 4U);
    EXPECT_EQ(r.rows[0][1], Cell{});  // before the first quote
    EXPECT_EQ(r.rows[0][3], Cell{});
    EXPECT_EQ(number(r.rows[1][1]), 10);
    EXPECT_EQ(number(r.rows[2][1]), 10);  // not 20
    EXPECT_DOUBLE_EQ(number(r.rows[2][3]), 10.015);
    EXPECT_EQ(number(r.rows[3][1]), 30);
    EXPECT_DOUBLE_EQ(number(r.rows[3][2]), 10.01);
    EXPECT_EQ(r.rows[3][3], Cell{});  // nobody was selling
}
// 09:30:00 to 01: 0.03 (from before the start). 01 to 04: 0.01. 04 to 05: none. 05 to 10: 0.04.
TEST(QueryEngine, TimeWeightedAverage) {
    const auto db = small_db();
    json plan{
        {"table", "quotes"},
        {"day", "2030-01-07"},
        {"symbol", "ACME"},
        {"from", "09:30"},
        {"to", "09:30:10"},
        {"select",
         {{{"fn", "twavg"}, {"col", "spread"}, {"as", "s"}}, {{"fn", "count"}, {"as", "n"}}}}};
    EXPECT_NEAR(number(ask(db, plan).rows[0][0]), (0.03 * 1 + 0.01 * 3 + 0.04 * 5) / 9, 1e-12);
    EXPECT_EQ(number(ask(db, plan).rows[0][1]), 3);
    plan["group_by"] = {"bucket:2s"};
    const Result r = ask(db, plan);
    ASSERT_EQ(r.rows.size(), 5U);  // also the buckets in which nothing changed
    EXPECT_NEAR(number(r.rows[0][1]), (0.03 + 0.01) / 2, 1e-12);
    EXPECT_NEAR(number(r.rows[1][1]), 0.01, 1e-12);
    EXPECT_EQ(number(r.rows[1][2]), 0);
    EXPECT_NEAR(number(r.rows[2][1]), 0.04, 1e-12);  // half of this bucket had no seller
    EXPECT_NEAR(number(r.rows[4][1]), 0.04, 1e-12);
}
TEST(QueryEngine, FirstAndLastGoBySeqAcrossStocks) {
    const auto db = small_db();
    json plan{{"table", "trades"},
              {"day", "2030-01-07"},
              {"symbol", "all"},
              {"from", "09:30"},
              {"select",
               {{{"fn", "first"}, {"col", "price"}},
                {{"fn", "last"}, {"col", "seq"}},
                {{"fn", "max"}, {"col", "price"}},
                {{"fn", "last"}, {"col", "aggressor"}}}}};
    const Result r = ask(db, plan);
    EXPECT_EQ(number(r.rows[0][0]), 10);  // seq 15 of ACME, not 16 of BOLT
    EXPECT_EQ(number(r.rows[0][1]), 35);
    EXPECT_EQ(number(r.rows[0][2]), 20);
    EXPECT_EQ(std::get<std::string>(r.rows[0][3]), "sell");
}
TEST(QueryEngine, MissingPricesDoNotCount) {
    const auto db = small_db();
    const Result r = ask(db, {{"table", "quotes"},
                              {"day", "2030-01-07"},
                              {"symbol", "ACME"},
                              {"select",
                               {{{"fn", "count"}},
                                {{"fn", "count"}, {"col", "ask"}},
                                {{"fn", "min"}, {"col", "ask"}},
                                {{"fn", "avg"}, {"col", "spread"}},
                                {{"fn", "stddev"}, {"col", "spread"}}}}});
    EXPECT_EQ(number(r.rows[0][0]), 4);
    EXPECT_EQ(number(r.rows[0][1]), 3);
    EXPECT_DOUBLE_EQ(number(r.rows[0][2]), 10.02);
    EXPECT_DOUBLE_EQ(number(r.rows[0][3]), 0.08 / 3);
    EXPECT_NEAR(number(r.rows[0][4]), 0.015275252316519466, 1e-15);  // of 0.03 0.01 0.04
}
TEST(QueryEngine, NoRowsStillGivesOneLineWithoutGroups) {
    const auto db = small_db();
    json plan{{"table", "trades"},
              {"day", "2030-01-07"},
              {"symbol", "ACME"},
              {"from", "12:00"},
              {"select", {{{"fn", "count"}}, {{"fn", "sum"}, {"col", "qty"}}, {{"fn", "vwap"}}}}};
    const Result r = ask(db, plan);
    ASSERT_EQ(r.rows.size(), 1U);
    EXPECT_EQ(r.rows[0], (std::vector<Cell>{std::int64_t{0}, Cell{}, Cell{}}));
    EXPECT_EQ(r.stats.blocks_read, 0U);
    plan["group_by"] = {"kind"};
    EXPECT_TRUE(ask(db, plan).rows.empty());
}
// The statistics must save work, not only be there.
TEST(QueryEngine, SkipsBlocksThatCannotMatch) {
    const auto db = small_db();
    const Result r = ask(db, {{"table", "trades"},
                              {"day", "2030-01-07"},
                              {"symbol", "ACME"},
                              {"where", {{{"col", "qty"}, {"op", ">"}, {"value", 900}}}},
                              {"select", {"seq"}}});
    ASSERT_EQ(r.rows.size(), 1U);
    EXPECT_EQ(number(r.rows[0][0]), 15);
    EXPECT_EQ(r.stats.blocks_read, 1U);
    EXPECT_EQ(r.stats.blocks_skipped, 1U);
}
TEST(QueryEngine, ConditionsCompareExactMoney) {
    const auto db = small_db();
    const auto count = [&](const char* op, json value) {
        return number(ask(db, {{"table", "quotes"},
                               {"day", "2030-01-07"},
                               {"symbol", "ACME"},
                               {"where", {{{"col", "spread"}, {"op", op}, {"value", value}}}},
                               {"select", {{{"fn", "count"}}}}})
                          .rows[0][0]);
    };
    EXPECT_EQ(count(">", 0.01), 2);
    EXPECT_EQ(count(">=", 0.01), 3);
    EXPECT_EQ(count("=", 0.03), 1);
    EXPECT_EQ(count("<", 0.03), 1);
    EXPECT_EQ(count("!=", 0.03), 2);    // the quote without a seller has no spread
    EXPECT_EQ(count("=", 0.03005), 0);  // between two units
    EXPECT_EQ(count("!=", 0.03005), 3);
    EXPECT_EQ(count("in", {0.01, 0.04, 0.035}), 2);
}
TEST(QueryEngine, LimitsAreKept) {
    const auto db = small_db();
    const json plan{{"table", "quotes"},          {"day", "2030-01-07"},
                    {"symbol", "ACME"},           {"to", "10:00"},
                    {"group_by", {"bucket:1ms"}}, {"select", {{{"fn", "twavg"}, {"col", "mid"}}}}};
    const auto code = [&](RunOptions o) {
        try {
            ask(db, plan, o);
        } catch (const Refusal& e) {
            return e.code;
        }
        return std::string("none");
    };
    EXPECT_EQ(code({.max_cells = 100'000}), "too_many_groups");
    EXPECT_EQ(code({.max_rows_scanned = 3}), "too_much_work");
    EXPECT_EQ(code({}), "none");
}

// One quote can last for hours, so a single block can make millions of groups. They
// must be refused while they are made, not after they have filled the memory.
TEST(QueryEngine, TooManyGroupsNeverFillTheMemory) {
    const auto db = small_db(100);  // all quotes in one block
    const json plan{{"table", "quotes"},          {"day", "2030-01-07"},
                    {"symbol", "ACME"},           {"to", "09:50"},
                    {"group_by", {"bucket:1ms"}}, {"select", {{{"fn", "twavg"}, {"col", "mid"}}}}};
    const auto peak = [] {  // in KB
        rusage r{};
        getrusage(RUSAGE_SELF, &r);
        return r.ru_maxrss;
    };
    const long before = peak();
    EXPECT_THROW(ask(db, plan, {.max_cells = 1'000}), Refusal);
    EXPECT_LT(peak() - before, 40'000);
}

void expect_same(const Result& a, const Result& b, bool exact, const std::string& what) {
    ASSERT_EQ(a.columns, b.columns) << what;
    ASSERT_EQ(a.rows.size(), b.rows.size()) << what;
    for (std::size_t r = 0; r < a.rows.size(); ++r)
        for (std::size_t c = 0; c < a.columns.size(); ++c) {
            const Cell &x = a.rows[r][c], &y = b.rows[r][c];
            const auto *p = std::get_if<double>(&x), *q = std::get_if<double>(&y);
            if (!exact && p && q) {
                // Fractions add up in another order, and a stddev loses digits near zero.
                ASSERT_NEAR(*p, *q, 1e-9 * std::max(1.0, std::abs(*q)))
                    << what << "\nrow " << r << " column " << c;
            } else {
                ASSERT_EQ(x, y) << what << "\nrow " << r << " column " << c;
            }
        }
}

// Sorting by a rounded number may put two nearly equal rows in another order.
bool sorts_by_fraction(const Plan& p, const Result& r) {
    return std::any_of(p.order_by.begin(), p.order_by.end(), [&](const OrderBy& o) {
        const Select* s =
            o.output < p.group_by.size() ? nullptr : &p.select[o.output - p.group_by.size()];
        return s && !p.rows() &&
               (r.columns[o.output].type == CellType::Money ||
                r.columns[o.output].type == CellType::Real) &&
               s->fn != Fn::Min && s->fn != Fn::Max && s->fn != Fn::First && s->fn != Fn::Last;
    });
}

TEST(QueryEngine, SameAsTheSlowEngineOnRandomPlans) {
    int with_rows = 0, joins = 0, weighted = 0;
    for (std::uint64_t seed = 1; seed <= 60; ++seed) {
        const MemoryDb db = util::random_db(seed);
        const Catalog catalog = catalog_of(db);
        std::mt19937_64 rng(seed * 31);
        for (int i = 0; i < 50; ++i) {
            json j = util::random_plan(rng, catalog);
            Plan plan = parse_plan(j, catalog);
            const Result one = run(db, plan, pool(), {.threads = 1});
            if (sorts_by_fraction(plan, one)) {
                j.erase("order_by");
                plan = parse_plan(j, catalog);
            }
            const std::string what = "seed " + std::to_string(seed) + " " + j.dump();
            const Result fast = run(db, plan, pool(), {.threads = 1}),
                         slow = run_reference(db, plan);
            expect_same(fast, slow, false, what);
            // Any number of threads: the same bits.
            expect_same(run(db, plan, pool(), {.threads = 4}), fast, true, what);
            expect_same(run(db, plan, pool(), {.threads = 3, .split = Split::Even}), fast, true,
                        what);
            if (HasFatalFailure()) return;
            with_rows += !fast.rows.empty(), joins += !plan.asof.empty(),
                weighted += plan.uses(Fn::Twavg);
        }
    }
    // The generator must not drift into questions that are all empty.
    EXPECT_GT(with_rows, 1500);
    EXPECT_GT(joins, 500);
    EXPECT_GT(weighted, 150);
}

TEST(Pool, EveryJobOnceAndTheFirstErrorWins) {
    Pool p(4);
    for (const Split split : {Split::Steal, Split::Even})
        for (const std::size_t n : {0U, 1U, 3U, 1000U}) {
            std::vector<std::atomic<int>> seen(n);
            p.run(
                4, n,
                [&](std::size_t i) {
                    if (i < 3)
                        std::this_thread::sleep_for(
                            std::chrono::milliseconds(1));  // one slow corner
                    ++seen[i];
                },
                split);
            for (auto& s : seen) EXPECT_EQ(s, 1);
        }
    for (int round = 0; round < 50; ++round) {
        try {
            p.run(4, 100, [](std::size_t i) {
                if (i % 7 == 3) throw std::runtime_error(std::to_string(i));
            });
            FAIL();
        } catch (const std::runtime_error& e) {
            EXPECT_STREQ(e.what(), "3");
        }
    }
}
TEST(Pool, ManyCallersAtOnce) {
    Pool p(3);
    std::atomic<int> total{0};
    std::vector<std::thread> callers;
    for (int c = 0; c < 4; ++c)
        callers.emplace_back([&] {
            for (int i = 0; i < 100; ++i) p.run(3, 20, [&](std::size_t) { ++total; });
        });
    for (auto& t : callers) t.join();
    EXPECT_EQ(total, 4 * 100 * 20);
}
TEST(Kernels, SimdSelectionIsTheSameAsTheLoop) {
    std::mt19937_64 rng(5);
    std::vector<std::int64_t> v(kBatch);
    std::vector<std::uint32_t> a(kBatch + 4), b(kBatch + 4);
    for (int round = 0; round < 500; ++round) {
        for (auto& x : v)
            x = rng() % 50 == 0 ? kMissing : static_cast<std::int64_t>(rng() % 100) - 50;
        const auto n = static_cast<std::uint32_t>(rng() % (kBatch + 1));
        const std::int64_t lo = static_cast<std::int64_t>(rng() % 120) - 60,
                           hi = lo + static_cast<std::int64_t>(rng() % 60) - 5;
        const std::uint32_t k = kernel::select_range_scalar(v.data(), n, lo, hi, a.data());
        ASSERT_EQ(kernel::select_range(v.data(), n, lo, hi, b.data()), k);
        ASSERT_TRUE(std::equal(a.begin(), a.begin() + k, b.begin()));
    }
}
}  // namespace
