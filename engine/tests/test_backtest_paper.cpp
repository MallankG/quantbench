// Avellaneda and Stoikov's own simulation, against the tables in their paper.
#include <gtest/gtest.h>

#include "qb/backtest/paper_simulation.hpp"

namespace {
using namespace qb::backtest;

struct Row {
    double gamma;
    bool follow;
    double spread, profit, profit_sd, inventory_sd;
};
// Tables 1, 2 and 3.
class PaperTables : public testing::TestWithParam<Row> {};
TEST_P(PaperTables, WithinTheRandomErrorOfTheirThousandPaths) {
    const Row r = GetParam();
    const PaperOutcome o = simulate_paper(r.gamma, r.follow, 20'000, 7);
    const double n = 1'000;  // their number of paths decides how exact their numbers are
    // They seem to average the quotes at both ends of the day too, 201 instead of our 200.
    EXPECT_NEAR(o.spread.mean, r.spread, 0.005 + 0.01 * r.gamma);
    EXPECT_NEAR(o.profit.mean, r.profit, 3.5 * r.profit_sd / std::sqrt(n));
    EXPECT_NEAR(o.profit.sd(), r.profit_sd, 3.5 * r.profit_sd / std::sqrt(2 * n) + 0.05);
    EXPECT_NEAR(o.inventory.sd(), r.inventory_sd, 3.5 * r.inventory_sd / std::sqrt(2 * n) + 0.05);
    EXPECT_NEAR(o.inventory.mean, 0, 4 * o.inventory.sd() / std::sqrt(20'000.0));
}
INSTANTIATE_TEST_SUITE_P(
    AllSixRows, PaperTables,
    testing::Values(Row{0.1, true, 1.49, 65.0, 6.6, 2.9}, Row{0.1, false, 1.49, 68.4, 12.7, 8.4},
                    Row{0.01, true, 1.35, 68.6, 8.7, 5.1}, Row{0.01, false, 1.35, 68.8, 12.8, 8.7},
                    Row{1.0, true, 3.02, 31.4, 5.0, 1.7}, Row{1.0, false, 3.02, 44.0, 11.0, 5.1}));
TEST(PaperSimulation, SameSeedSameNumbers) {
    EXPECT_EQ(simulate_paper(0.1, true, 100, 3).profit.mean,
              simulate_paper(0.1, true, 100, 3).profit.mean);
}
}  // namespace
