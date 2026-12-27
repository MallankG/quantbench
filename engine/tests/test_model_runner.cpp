// The whole network: against the plain version, in groups, and without memory.
#include <bit>
#include <filesystem>

#include "model_testing.hpp"
#include "qb/model/made_up.hpp"
#include "qb/model/memory_counter.hpp"
#include "qb/model/predictor.hpp"
#include "qb/model/reference.hpp"
#include "qb/model/vectors.hpp"

namespace {
using namespace qb::model;
using namespace qb::model::testing;

template <class V>
class ModelRunner : public ::testing::Test {};
TYPED_TEST_SUITE(ModelRunner, Simds);

// The last block shrinks both sides to a quarter. Keep at least 4 numbers there: a
// layer normalisation over 2 numbers always gives +1 and -1, whatever comes in.
const std::vector<Config> kShapes{
    {16, 5, 16, 1}, {18, 40, 20, 2}, {33, 7, 20, 3}, {100, 46, 40, 2}, {384, 40, 40, 3}};

TYPED_TEST(ModelRunner, MatchesThePlainVersion) {
    for (const Config& c : kShapes) {
        const ModelFile file(make_model(c, c.window).file());
        const ReferenceRunner slow(file);
        Runner<TypeParam> fast(file);
        float low = 1, high = 0;
        for (std::uint64_t i = 0; i < (c.window > 200 ? 3U : 20U); ++i) {
            const auto x = random_floats(fast.input_size(), i, i % 2 ? 1.0F : 30.0F);
            const auto want = slow.predict(x);
            const auto got = fast.predict(x);
            for (std::size_t k = 0; k < 3; ++k)
                ASSERT_NEAR(got[k], want[k], 5e-6) << "window " << c.window << ", input " << i;
            low = std::min(low, got[0]), high = std::max(high, got[0]);
        }
        EXPECT_GT(high - low, 1e-4F) << "the input makes no difference, so this test shows nothing";
    }
}

// 1 and 64 at a time, and an odd group in which the rows sit in other tiles.
TYPED_TEST(ModelRunner, TheSizeOfTheGroupDoesNotChangeOneBit) {
    const ModelFile file(make_model({100, 46, 40, 2}, 5).file());
    Runner<TypeParam> one(file), many(file, 64);
    const std::size_t size = one.input_size();
    const auto x = random_floats(64 * size, 9);
    std::vector<Probabilities> together(64);
    many.predict(x, together);
    for (std::size_t i = 0; i < 64; ++i)
        ASSERT_EQ(one.predict(std::span(x).subspan(i * size, size)), together[i]) << "row " << i;
    std::vector<Probabilities> odd(7);
    many.predict(std::span(x).subspan(3 * size, 7 * size), odd);
    for (std::size_t i = 0; i < 7; ++i) ASSERT_EQ(odd[i], together[i + 3]);
}

// A second look at the first window must not see traces of the others.
TYPED_TEST(ModelRunner, KeepsNothingBetweenCalls) {
    const ModelFile file(make_model({33, 7, 20, 3}, 5).file());
    Runner<TypeParam> r(file);
    const auto a = random_floats(r.input_size(), 1), b = random_floats(r.input_size(), 2);
    const auto first = r.predict(a);
    EXPECT_NE(r.predict(b), first);
    EXPECT_EQ(r.predict(a), first);
}

TYPED_TEST(ModelRunner, TakesNoMemoryWhileRunning) {
    const ModelFile file(make_model({100, 46, 40, 2}, 5).file());
    const std::uint64_t before_setup = g_memory_requests;
    Runner<TypeParam> r(file, 8);
    EXPECT_GT(g_memory_requests, before_setup)
        << "the counter does not count, so this test shows nothing";
    const auto x = random_floats(8 * r.input_size(), 1);
    std::vector<Probabilities> out(8);
    const std::uint64_t before = g_memory_requests;
    for (int i = 0; i < 100; ++i) {
        (void)r.predict(std::span(x).first(r.input_size()));
        r.predict(x, out);
    }
    EXPECT_EQ(g_memory_requests, before);
}

TYPED_TEST(ModelRunner, RefusesTheWrongNumberOfValues) {
    const ModelFile file(make_model({8, 5, 8, 1}, 1).file());
    Runner<TypeParam> r(file, 2);
    std::vector<float> x(3 * r.input_size());
    std::vector<Probabilities> out(3);
    EXPECT_THROW((void)r.predict(std::span(x).first(39)), std::invalid_argument);
    EXPECT_THROW(r.predict(x, out), std::invalid_argument);  // room for 2, not 3
    EXPECT_THROW(r.predict({}, {}), std::invalid_argument);
}
// Prices that do not move at all, as in a halt: no division by zero.
TYPED_TEST(ModelRunner, AFlatWindowGivesProbabilities) {
    const ModelFile file(make_model({100, 46, 40, 2}, 5).file());
    Runner<TypeParam> r(file);
    const auto p = r.predict(std::vector<float>(r.input_size(), 0.25F));
    EXPECT_NEAR(p[0] + p[1] + p[2], 1.0F, 1e-6F);
}

// The model and the answers that the Python side exported. PyTorch adds in another
// order, so its last digits differ, but every decision must be the same.
TYPED_TEST(ModelRunner, DecidesLikePyTorch) {
    const auto folder = std::filesystem::path(__FILE__).parent_path() / "../../models";
    std::size_t files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() != ".qbv") continue;
        ++files;
        auto model = entry.path();
        const ModelFile file = ModelFile::load(model.replace_extension(".qbm"));
        const TestVectors answers = TestVectors::load(entry.path(), file.config());
        Runner<TypeParam> r(file);
        std::vector<float> x(r.input_size());
        for (std::size_t i = 0; i < answers.size(); ++i) {
            normalise(file, answers.window(i), x.data());
            const Probabilities got = r.predict(x);
            const auto want = answers.probabilities(i);
            EXPECT_EQ(std::ranges::max_element(got) - got.begin(),
                      std::ranges::max_element(want) - want.begin());
            for (std::size_t k = 0; k < 3; ++k) EXPECT_NEAR(got[k], want[k], 1e-5) << entry.path();
        }
    }
    EXPECT_GT(files, 0U);
}

// One number for the bits of 20 answers. It must be the same from gcc and clang,
// with AVX2 and AVX-512. Whole numbers make the weights and the input, because the
// standard library's random floats already differ between compilers.
TYPED_TEST(ModelRunner, GivesTheSameBitsFromEveryCompiler) {
    std::mt19937_64 random(11);
    const auto number = [&] { return static_cast<float>(random() % 4'001) / 2'000.0F - 1.0F; };
    MadeUp made = make_model({32, 9, 24, 2}, 1);
    for (float& w : made.area) w = 0.25F * number();
    for (const auto& t : made.header["tensors"])
        if (t["shape"] == json({1})) made.area[t["offset"].get<std::size_t>() / 4] = 0.5F;
    Runner<TypeParam> r(ModelFile(made.file()));
    std::vector<float> x(r.input_size());
    std::uint64_t bits = 0;
    float low = 1, high = 0;
    for (int i = 0; i < 20; ++i) {
        for (float& v : x) v = number();
        for (const float p : r.predict(x)) {
            bits = bits * 1'000'003 + std::bit_cast<std::uint32_t>(p);
            low = std::min(low, p), high = std::max(high, p);
        }
    }
    EXPECT_GT(high - low, 1e-3F);
    EXPECT_EQ(bits, 12515418915291704244U);
}

#if defined(__AVX512F__)
TEST(ModelRunnerSimd, Avx2AndAvx512GiveTheSameBits) {
    for (const Config& c : kShapes) {
        const ModelFile file(make_model(c, 3).file());
        Runner<qb::simd::Avx2> narrow(file);
        Runner<qb::simd::Avx512> wide(file);
        for (std::uint64_t i = 0; i < 10; ++i) {
            const auto x = random_floats(narrow.input_size(), i);
            ASSERT_EQ(narrow.predict(x), wide.predict(x)) << "window " << c.window;
        }
    }
}
#endif
}  // namespace
