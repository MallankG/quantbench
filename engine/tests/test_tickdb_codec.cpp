// Compression: every block must come back exactly, and the scalar and the SIMD
// version must agree on every byte.
#include <gtest/gtest.h>

#include "le/demo/replay.hpp"
#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/crc32c.hpp"
#include "qb/tickdb/order_ids.hpp"
#include "tickdb_blocks.hpp"

namespace {
using namespace qb;
using codec::Bytes;
using codec::Kind;
using test::Values;

template <bool Simd>
Bytes encode(const Values& v) {
    codec::Encoder<Simd> encoder;
    Bytes out;
    encoder.encode(v, out);
    return out;
}
template <bool Simd>
Values decode(const Bytes& b, std::size_t rows) {
    Values out(kBlockRows + kDecodeSlack);
    EXPECT_TRUE(codec::decode<Simd>(b, static_cast<std::uint32_t>(rows), out.data()));
    out.resize(rows);
    return out;
}

TEST(Bitpack, EveryWidthBothWays) {
    std::mt19937_64 rng(1);
    for (std::uint32_t width = 0; width <= bitpack::kMaxWidth; ++width) {
        std::uint32_t in[bitpack::kMini];
        const std::uint64_t biggest = (std::uint64_t{1} << width) - 1;
        for (auto& x : in) x = static_cast<std::uint32_t>(rng() & biggest);
        in[0] = in[255] = static_cast<std::uint32_t>(biggest);
        std::vector<std::uint8_t> slow(bitpack::packed_bytes(width) + bitpack::kReadPast), fast = slow;
        bitpack::pack<false>(in, width, slow.data());
        bitpack::pack<true>(in, width, fast.data());
        ASSERT_EQ(slow, fast) << width;
        for (const std::uint32_t scale : {1U, 100U}) {
            std::int64_t a[bitpack::kMini], b[bitpack::kMini];
            bitpack::unpack<false>(slow.data(), width, -77, scale, a);
            bitpack::unpack<true>(slow.data(), width, -77, scale, b);
            for (std::uint32_t i = 0; i < bitpack::kMini; ++i) {
                ASSERT_EQ(a[i], -77 + std::int64_t{scale} * in[i]) << width << " at " << i;
                ASSERT_EQ(a[i], b[i]) << width << " at " << i;
            }
        }
    }
}
TEST(Bitpack, LayoutIsTheOneInTheComment) {
    std::uint32_t in[bitpack::kMini] = {};
    in[1] = 1, in[8] = 1;  // lane 1, row 0; and lane 0, row 1
    std::uint8_t out[bitpack::packed_bytes(4)];
    bitpack::pack(in, 4, out);
    EXPECT_EQ(out[4], 1);     // the second 32-bit lane starts at byte 4
    EXPECT_EQ(out[0], 0x10);  // row 1 sits above the 4 bits of row 0
}
TEST(Bitpack, SumsAndSpread) {
    std::mt19937_64 rng(2);
    std::int64_t a[bitpack::kMini], b[bitpack::kMini];
    for (std::uint32_t i = 0; i < bitpack::kMini; ++i) a[i] = b[i] = static_cast<std::int64_t>(rng());
    EXPECT_EQ(bitpack::prefix_sum<false>(a, 42), bitpack::prefix_sum<true>(b, 42));
    EXPECT_TRUE(std::equal(a, a + bitpack::kMini, b));

    for (const std::uint64_t mask : {0ULL, ~0ULL, 1ULL, 1ULL << 63, 0xF0F0'1234'5678'9ABCULL}) {
        const auto count = static_cast<std::uint32_t>(std::popcount(mask));
        Values x(64 + 3), y;
        for (std::uint32_t i = 0; i < count; ++i) x[i] = i + 1;
        y = x;
        bitpack::spread<false>(x.data(), count, &mask, 64);
        bitpack::spread<true>(y.data(), count, &mask, 64);
        std::int64_t next = 1;
        for (std::size_t i = 0; i < 64; ++i) {
            EXPECT_EQ(x[i], mask >> i & 1 ? next++ : 0);
            EXPECT_EQ(x[i], y[i]);
        }
    }
}

TEST(Codec, EveryHabitAndLengthComesBack) {
    for (const std::size_t n : {1U, 2U, 63U, 64U, 65U, 255U, 256U, 257U, 1000U, 65'535U, 65'536U})
        for (const auto& [name, v] : test::make_blocks(n, n)) {
            const Bytes slow = encode<false>(v), fast = encode<true>(v);
            ASSERT_EQ(slow, fast) << name << ", " << n;
            ASSERT_LE(fast.size(), 1 + n * 8) << name << ", " << n << ": larger than the values";
            ASSERT_EQ(decode<false>(fast, n), v) << name << ", " << n;
            ASSERT_EQ(decode<true>(fast, n), v) << name << ", " << n;
        }
}
TEST(Codec, PicksTheRightWay) {
    std::map<std::string, Bytes> packed;
    for (const auto& [name, v] : test::make_blocks(kBlockRows, 3)) packed[name] = encode<true>(v);
    const auto kind = [&](const char* name) { return static_cast<Kind>(packed.at(name)[0]); };
    const auto bits = [&](const char* name) {
        return static_cast<double>(packed.at(name).size()) * 8 / kBlockRows;
    };
    EXPECT_EQ(kind("highest"), Kind::Constant);
    EXPECT_EQ(packed.at("highest").size(), 9U);
    EXPECT_EQ(kind("any 64 bits"), Kind::Plain);
    EXPECT_EQ(kind("7 bits"), Kind::Packed);
    EXPECT_NEAR(bits("7 bits"), 7, 0.15);
    EXPECT_EQ(kind("a counter"), Kind::Delta);
    EXPECT_LT(bits("a counter"), 0.15);
    EXPECT_EQ(kind("times"), Kind::Delta);
    EXPECT_LT(bits("times"), 15.5);  // most steps are below 20,000, which needs 14.3 bits
    EXPECT_EQ(kind("1,024 values"), Kind::Dictionary);
    EXPECT_NE(kind("1,025 values"), Kind::Dictionary);
    EXPECT_EQ(kind("prices or nothing"), Kind::Sparse);
    EXPECT_NEAR(bits("prices or nothing"), 1 + 12 * 2.0 / 3, 0.3);  // 4,096 prices, 12 bits
    EXPECT_LT(bits("one in a thousand"), 0.2);
}
TEST(Codec, DamagedBlocksAreRefused) {
    for (const auto& [name, v] : test::make_blocks(1000, 4)) {
        Bytes b = encode<true>(v);
        Values out(kBlockRows + kDecodeSlack);
        const auto refused = [&](const Bytes& x, std::uint32_t rows) {
            return !codec::decode(x, rows, out.data());
        };
        EXPECT_TRUE(refused({}, 1000)) << name;
        for (const std::size_t cut : {std::size_t{1}, b.size() / 2, b.size() - 1})
            EXPECT_TRUE(refused(Bytes(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(cut)), 1000))
                << name << " cut to " << cut;
        EXPECT_TRUE(refused(b, kBlockRows + 1)) << name;
        b[0] = 200;
        EXPECT_TRUE(refused(b, 1000)) << name;
    }
}

TEST(Crc32c, KnownAnswersAndTheSimpleVersion) {
    const std::string digits = "123456789";
    const auto* p = reinterpret_cast<const std::uint8_t*>(digits.data());
    EXPECT_EQ(crc32c(p, 9), 0xE3069283U);  // the check value every CRC-32C table lists
    const std::vector<std::uint8_t> zeros(32);
    EXPECT_EQ(crc32c(zeros.data(), 32), 0x8A9136AAU);  // RFC 3720, appendix B.4
    std::mt19937_64 rng(5);
    for (std::size_t n = 0; n < 70; ++n) {
        std::vector<std::uint8_t> v(n);
        for (auto& x : v) x = static_cast<std::uint8_t>(rng());
        EXPECT_EQ(crc32c(v.data(), n), crc32c_simple(v.data(), n)) << n;
    }
}

struct Ids {
    Values type, id, aux;
};
template <bool Simd>
void expect_ids_come_back(const Ids& in) {
    order_ids::Encoder<Simd> encoder;
    Bytes ids, aux;
    ASSERT_TRUE(encoder.encode(in.type, in.id, in.aux, ids, aux));
    order_ids::Scratch s;
    std::copy(in.type.begin(), in.type.end(), s.type.begin());
    const auto rows = static_cast<std::uint32_t>(in.type.size());
    Values out(kBlockRows + kDecodeSlack);
    ASSERT_TRUE(order_ids::decode_ids<Simd>(ids, rows, s, out.data()));
    EXPECT_TRUE(std::equal(in.id.begin(), in.id.end(), out.begin()));
    ASSERT_TRUE(order_ids::decode_aux<Simd>(aux, ids, rows, s, out.data()));
    EXPECT_TRUE(std::equal(in.aux.begin(), in.aux.end(), out.begin()));
}
TEST(OrderIds, MadeUpDaysComeBackAndGetSmall) {
    const auto day = le::demo::make_day(21, 30);
    for (const char* ticker : {"ACME", "BOLT", "CRUX"}) {
        const auto events = events_of(day.data(), day.size(), ticker);
        for (std::size_t from = 0; from < events.size(); from += kBlockRows) {
            Ids in;
            for (std::size_t i = from; i < std::min(events.size(), from + kBlockRows); ++i) {
                const EventRow r = to_row(events[i]);
                in.type.push_back(r[kTypeColumn]);
                in.id.push_back(r[kIdColumn]);
                in.aux.push_back(r[kAuxColumn]);
            }
            expect_ids_come_back<true>(in);
            expect_ids_come_back<false>(in);
            order_ids::Encoder<> encoder;
            Bytes ids, aux;
            ASSERT_TRUE(encoder.encode(in.type, in.id, in.aux, ids, aux));
            EXPECT_LT(ids.size() + aux.size(),
                      encode<true>(in.id).size() + encode<true>(in.aux).size());
        }
    }
}
TEST(OrderIds, AnyNumbersComeBack) {  // ids no exchange would send, but still lossless
    std::mt19937_64 rng(6);
    for (int round = 0; round < 50; ++round) {
        Ids in;
        const bool wild = round % 2 == 0;
        for (std::size_t i = 0; i < 1 + rng() % 3000; ++i) {
            const auto t = static_cast<EventType>(1 + rng() % 10);
            const auto number = [&] {
                return static_cast<std::int64_t>(wild ? rng() : 500 + rng() % 40);
            };
            const bool has_id = static_cast<int>(t) <= 6;
            in.type.push_back(static_cast<std::int64_t>(t));
            in.id.push_back(has_id ? number() : 0);
            in.aux.push_back(number());
        }
        expect_ids_come_back<true>(in);
        expect_ids_come_back<false>(in);
    }
}
TEST(OrderIds, RefusesAnIdWhereTheTypeHasNone) {
    order_ids::Encoder<> encoder;
    Bytes ids, aux;
    const Values type{static_cast<std::int64_t>(EventType::Hidden)}, id{5}, zero{0};
    EXPECT_FALSE(encoder.encode(type, id, zero, ids, aux));
    EXPECT_TRUE(ids.empty() && aux.empty());
}
}  // namespace
