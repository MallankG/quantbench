// The small functions of the model against slow, simple, double precision ones.
#include <bit>
#include <cmath>
#include <cstdio>

#include "model_testing.hpp"
#include "qb/model/math.hpp"

namespace {
using namespace qb::model;
using namespace qb::model::testing;

template <class V>
class ModelMath : public ::testing::Test {};
TYPED_TEST_SUITE(ModelMath, Simds);

double true_gelu(double x) { return x * 0.5 * std::erfc(-x / std::sqrt(2.0)); }

// Every 1,000th float from 1e-9 to 20, both signs: about 280,000 values.
TYPED_TEST(ModelMath, GeluIsAsExactAsWeSay) {
    std::vector<float> x;
    for (auto b = std::bit_cast<std::uint32_t>(1e-9F); b < std::bit_cast<std::uint32_t>(20.0F);
         b += 1'000) {
        x.push_back(std::bit_cast<float>(b));
        x.push_back(-x.back());
    }
    std::vector<float> y = x;
    gelu<TypeParam>(y.data(), y.size());
    double worst = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double error = std::abs(double{y[i]} - true_gelu(double{x[i]}));
        worst = std::max(worst, error / std::max(1.0, std::abs(double{x[i]})));
    }
    EXPECT_LT(worst, 1.3e-7);
    std::printf("worst error: %.2e\n", worst);
}
TYPED_TEST(ModelMath, GeluAtTheEdges) {
    std::vector<float> x{0.0F, -0.0F, 1e30F, -1e30F, 13.0F, -13.0F, 1e-40F, 1.0F};
    gelu<TypeParam>(x.data(), x.size());
    EXPECT_EQ(x[0], 0.0F);
    EXPECT_EQ(x[1], 0.0F);
    EXPECT_EQ(x[2], 1e30F);
    EXPECT_NEAR(x[3], 0.0F, 1e-3F);
    EXPECT_EQ(x[4], 13.0F);
    EXPECT_NEAR(x[5], 0.0F, 1e-30F);
    EXPECT_NEAR(x[6], 0.0F, 1e-39F);
    EXPECT_NEAR(x[7], 0.8413447F, 1e-7F);  // the chance that a bell curve stays below 1
}
TYPED_TEST(ModelMath, ExpIsAsExactAsWeSay) {
    double worst = 0;
    for (float x = -86.9F; x < 87.9F; x += 0.00137F) {
        float y[16];
        qb::model::exp(TypeParam::set(x)).store(y);
        const double want = std::exp(double{x});
        worst = std::max(worst, std::abs(double{y[7]} - want) / want);
    }
    EXPECT_LT(worst, 2e-7);
}

// All row lengths around one and two registers, so that every tail is used. The
// numbers after the row must stay as they were.
TYPED_TEST(ModelMath, LayerNormMatchesTheSlowOne) {
    for (std::size_t n = 2; n <= 50; ++n) {
        const auto x = random_floats(n + 16, n, 3.0F);
        const auto scale = random_floats(n + 16, n + 100), shift = random_floats(n + 16, n + 200);
        auto y = x;
        layer_norm<TypeParam>(y.data(), n, scale.data(), shift.data());
        double mean = 0, variance = 0;
        for (std::size_t i = 0; i < n; ++i) mean += double{x[i]} / static_cast<double>(n);
        for (std::size_t i = 0; i < n; ++i)
            variance += std::pow(double{x[i]} - mean, 2) / static_cast<double>(n);
        for (std::size_t i = 0; i < n; ++i) {
            const double want =
                (double{x[i]} - mean) / std::sqrt(variance + 1e-5) * double{scale[i]} +
                double{shift[i]};
            ASSERT_NEAR(y[i], want, 2e-6) << "row of " << n << ", place " << i;
        }
        for (std::size_t i = n; i < x.size(); ++i) ASSERT_EQ(y[i], x[i]);
    }
}
// A flat row has no spread. It must become the shift, not a division by zero.
TYPED_TEST(ModelMath, LayerNormOfAFlatRow) {
    std::vector<float> x(40, 7.0F);
    const std::vector<float> scale(40, 2.0F), shift(40, 0.5F);
    layer_norm<TypeParam>(x.data(), x.size(), scale.data(), shift.data());
    for (const float v : x) EXPECT_EQ(v, 0.5F);
}
TYPED_TEST(ModelMath, AddAndGeluStopWhereTheyShould) {
    for (std::size_t n = 0; n <= 35; ++n) {
        const auto a = random_floats(n + 16, n), b = random_floats(n + 16, n + 1);
        auto sum = b, g = b;
        add<TypeParam>(a.data(), sum.data(), n);
        gelu<TypeParam>(g.data(), n);
        for (std::size_t i = 0; i < b.size(); ++i) {
            ASSERT_EQ(sum[i], i < n ? a[i] + b[i] : b[i]);
            ASSERT_NEAR(g[i], i < n ? true_gelu(double{b[i]}) : double{b[i]}, 5e-7);
        }
    }
}

TEST(ModelMathPlain, TransposeSwapsSides) {
    for (const auto& [rows, columns] : std::vector<std::pair<std::size_t, std::size_t>>{
             {1, 1}, {1, 40}, {17, 3}, {16, 16}, {40, 33}, {384, 40}}) {
        const auto x = random_floats(rows * columns, rows);
        std::vector<float> y(x.size());
        transpose(x.data(), rows, columns, y.data());
        for (std::size_t r = 0; r < rows; ++r)
            for (std::size_t c = 0; c < columns; ++c)
                ASSERT_EQ(y[c * rows + r], x[r * columns + c]);
    }
}
TEST(ModelMathPlain, SoftmaxByHand) {
    const float even[3] = {5, 5, 5};
    for (const float p : softmax(even)) EXPECT_FLOAT_EQ(p, 1.0F / 3);
    const float half[3] = {std::log(2.0F), std::log(1.0F), std::log(1.0F)};  // 2 : 1 : 1
    EXPECT_NEAR(softmax(half)[0], 0.5F, 1e-7F);
    const float huge[3] = {1000, -1000, 0};  // e^1000 does not fit a float
    EXPECT_EQ(softmax(huge)[0], 1.0F);
    EXPECT_EQ(softmax(huge)[1], 0.0F);
}
}  // namespace
