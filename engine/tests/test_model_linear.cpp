// The tiled matrix kernel against the plain definition. Not "close": the same bits.
#include <cmath>

#include "model_testing.hpp"
#include "qb/model/linear.hpp"

namespace {
using namespace qb::model;
using namespace qb::model::testing;

template <class V>
class ModelLinear : public ::testing::Test {};
TYPED_TEST_SUITE(ModelLinear, Simds);

struct Layer {
    std::size_t in, out;
    std::vector<float> weights, shift;
    Layer(std::size_t i, std::size_t o)
        : in(i), out(o), weights(random_floats(i * o, i)), shift(random_floats(o, o)) {}

    // The chain that linear.hpp promises, one number at a time.
    float slow(const float* x, std::size_t j) const {
        float s = shift[j];
        for (std::size_t k = 0; k < in; ++k) s = std::fma(x[k], weights[j * in + k], s);
        return s;
    }
};
template <class V>
struct Packed {
    std::vector<float> strips, shift;
    Linear<V> linear;
    explicit Packed(const Layer& l) : strips(l.in * Linear<V>::padded(l.out)), shift(l.shift) {
        shift.resize(Linear<V>::padded(l.out));
        Linear<V>::pack(l.weights.data(), l.in, l.out, strips.data());
        linear = {l.in, l.out, strips.data(), shift.data()};
    }
};

TYPED_TEST(ModelLinear, SameBitsAsThePlainLoop) {
    // Around the tile sizes (6 and 10 rows, 16 and 32 columns), and the real layers.
    using Sizes = std::vector<std::size_t>;
    for (const auto out : Sizes{1, 3, 10, 15, 16, 17, 31, 32, 33, 40, 48, 60, 80, 96, 160})
        for (const auto in : Sizes{1, 2, 40, 60})
            for (const auto rows : Sizes{1, 2, 5, 6, 7, 9, 10, 11, 13, 21, 40}) {
                const Layer l(in, out);
                const Packed<TypeParam> fast(l);
                const auto x = random_floats(rows * in, rows);
                std::vector<float> y(rows * out + 16, 99.0F);
                fast.linear.apply(x.data(), rows, y.data());
                for (std::size_t r = 0; r < rows; ++r)
                    for (std::size_t j = 0; j < out; ++j)
                        ASSERT_EQ(y[r * out + j], l.slow(&x[r * in], j))
                            << in << " to " << out << ", row " << r << " of " << rows << ", output "
                            << j;
                for (std::size_t i = rows * out; i < y.size(); ++i) ASSERT_EQ(y[i], 99.0F);
            }
}
TYPED_TEST(ModelLinear, ByHand) {
    Layer l(2, 3);
    l.weights = {1, 2, /**/ 0, -1, /**/ 0.5F, 0};
    l.shift = {10, 20, 30};
    const Packed<TypeParam> p(l);
    const std::vector<float> x{3, 4, /**/ -2, 0};
    std::vector<float> y(6);
    p.linear.apply(x.data(), 2, y.data());
    EXPECT_EQ(y, (std::vector<float>{21, 16, 31.5F, /**/ 8, 20, 29}));
}
}  // namespace
