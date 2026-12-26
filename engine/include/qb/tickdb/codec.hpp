#pragma once
// Turns one block of one column (up to 65,536 int64 values) into bytes and back.
//
// Six ways to store a block. The encoder works out the size of each and takes
// the smallest. Byte 0 of a block says which one it is.
//
//   Plain       the values themselves
//   Constant    one value, for a block where nothing changes
//   Packed      per miniblock of 256 values: the smallest value (base), and how
//               far each value is above it, bit-packed (frame of reference)
//   Delta       the same, but on the steps from one value to the next
//   Dictionary  a list of the distinct values, most frequent first, then Packed
//               places in that list
//   Sparse      one bit per row for "not 0", then the other values as any of
//               the above
//
// Packed and Delta are PATCHED: a few large values must not make all 256 wide.
// They are stored on the side as exceptions, and the width fits the rest.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

#include "qb/tickdb/bitpack.hpp"
#include "qb/tickdb/schema.hpp"

namespace qb::codec {

using bitpack::kMini;
using Bytes = std::vector<std::uint8_t>;

enum class Kind : std::uint8_t {
    Plain = 0, Constant = 1, Packed = 2, Delta = 3, Dictionary = 4, Sparse = 5,
    // Written by order_ids.hpp: they need other columns of the same block.
    OrderIds = 6, Aux = 7,
};
inline const char* kind_name(Kind k) noexcept {
    static constexpr const char* names[] = {"plain",      "constant", "packed",    "delta",
                                            "dictionary", "sparse",   "order_ids", "aux"};
    const auto i = static_cast<std::size_t>(k);
    return i < std::size(names) ? names[i] : "?";
}

inline constexpr std::uint32_t kRawWidth = 64;       // a miniblock that is not packed at all
inline constexpr std::size_t kMaxDictionary = 1024;  // 8 KB: stays in the fastest cache
// Zero bytes at the end of Packed and Delta, so that the decoder may read whole
// registers without leaving the block.
inline constexpr std::size_t kPadding = bitpack::kReadPast;

namespace detail {

inline std::uint64_t u(std::int64_t v) noexcept { return static_cast<std::uint64_t>(v); }
inline std::int64_t s(std::uint64_t v) noexcept { return static_cast<std::int64_t>(v); }
// Wraps around: a block may hold INT64_MIN next to INT64_MAX. Adding back wraps too.
inline std::int64_t minus(std::int64_t a, std::int64_t b) noexcept { return s(u(a) - u(b)); }

// Bytes needed to store v with its sign, 0 to 8.
inline std::uint32_t signed_bytes(std::int64_t v) noexcept {
    const std::uint64_t magnitude = u(v < 0 ? ~v : v);
    return v == 0 ? 0 : static_cast<std::uint32_t>(std::bit_width(magnitude)) / 8 + 1;
}
// The same for a - b. When that does not fit an int64, the wrapped difference
// can look small while others in between are not, so then all 8 bytes are used.
inline std::uint32_t distance_bytes(std::int64_t a, std::int64_t b) noexcept {
    std::int64_t d;
    return __builtin_sub_overflow(a, b, &d) ? 8 : signed_bytes(d);
}
inline void put_signed(Bytes& out, std::int64_t v, std::uint32_t bytes) {
    std::uint8_t b[8];
    std::memcpy(b, &v, 8);
    out.insert(out.end(), b, b + bytes);
}
// Reads 8 bytes, uses the first 1 to 8 of them.
inline std::int64_t get_signed(const std::uint8_t* p, std::uint32_t bytes) noexcept {
    std::uint64_t v;
    std::memcpy(&v, p, 8);
    const std::uint32_t unused = 64 - 8 * bytes;
    return s(v << unused) >> unused;
}

struct PackedHead {
    Kind kind = Kind::Packed;
    std::uint8_t base_bytes = 0;    // for each miniblock's base, minus `reference`
    std::uint16_t scale = 1;
    std::uint32_t reserved = 0;
    std::int64_t reference = 0;
    std::int64_t start = 0;         // Delta: the value before the first step
};
static_assert(sizeof(PackedHead) == 24);

// How one miniblock will be stored: value = base + scale * number, except for
// `exceptions` of them, which are stored as value - base in `exception_bytes`.
struct MiniPlan {
    std::int64_t base = 0;
    std::uint8_t width = 0;
    std::uint8_t exceptions = 0;
    std::uint8_t exception_bytes = 0;
    std::uint32_t bytes() const noexcept {
        if (width == kRawWidth) return kMini * 8;
        return static_cast<std::uint32_t>(bitpack::packed_bytes(width)) +
               exceptions * (1U + exception_bytes);
    }
};

// Scale is 1, or 100 for prices that move in whole cents. It is a template
// parameter so that dividing by it is a multiplication.
template <std::uint32_t Scale>
MiniPlan plan_mini(const std::int64_t* v) noexcept {
    std::int64_t base = std::numeric_limits<std::int64_t>::max(), odd_low = base;
    std::int64_t top = std::numeric_limits<std::int64_t>::min(), odd_high = top;
    std::uint32_t odd = 0;  // values that are not a multiple of Scale
    for (std::uint32_t i = 0; i < kMini; ++i) {
        if (Scale == 1 || v[i] % Scale == 0) {
            base = std::min(base, v[i]), top = std::max(top, v[i]);
        } else {
            odd_low = std::min(odd_low, v[i]), odd_high = std::max(odd_high, v[i]);
            ++odd;
        }
    }
    const MiniPlan raw{.base = std::min(base, odd_low), .width = kRawWidth};
    if (odd == kMini) return raw;

    std::uint32_t count[65] = {};  // how many numbers need exactly this many bits
    for (std::uint32_t i = 0; i < kMini; ++i) {
        if (Scale != 1 && v[i] % Scale != 0) continue;
        const std::uint64_t number = (u(v[i]) - u(base)) / Scale;
        ++count[std::bit_width(number)];
    }
    const auto widest = static_cast<std::uint32_t>(std::bit_width((u(top) - u(base)) / Scale));
    // The largest exception decides how many bytes each of them gets.
    std::uint32_t odd_bytes = 0;
    if (odd > 0) odd_bytes = std::max(distance_bytes(odd_low, base), distance_bytes(odd_high, base));
    const std::uint32_t wide_bytes = std::max(odd_bytes, distance_bytes(top, base));

    MiniPlan best = raw;
    std::uint32_t exceptions = odd;
    for (std::uint32_t width = widest;; --width) {
        if (exceptions > 255) break;
        if (width <= bitpack::kMaxWidth) {
            const MiniPlan p{base, static_cast<std::uint8_t>(width),
                             static_cast<std::uint8_t>(exceptions),
                             static_cast<std::uint8_t>(width == widest ? odd_bytes : wide_bytes)};
            if (p.bytes() < best.bytes()) best = p;
        }
        if (width == 0) break;
        exceptions += count[width];
    }
    return best;
}

struct Plan {
    std::uint32_t scale = 1;
    std::int64_t reference = 0;
    std::uint32_t base_bytes = 0;
    std::vector<MiniPlan> minis;
    std::size_t bytes = 0;
};

// `v` is padded to whole miniblocks.
template <std::uint32_t Scale>
void make_plan(std::span<const std::int64_t> v, Plan& plan) {
    plan.scale = Scale;
    plan.minis.clear();
    plan.bytes = sizeof(PackedHead) + kPadding;
    std::int64_t low = std::numeric_limits<std::int64_t>::max();
    for (std::size_t at = 0; at < v.size(); at += kMini) {
        plan.minis.push_back(plan_mini<Scale>(v.data() + at));
        plan.bytes += plan.minis.back().bytes();
        low = std::min(low, plan.minis.back().base);
    }
    plan.reference = low;
    plan.base_bytes = 0;
    for (const MiniPlan& m : plan.minis)
        plan.base_bytes = std::max(plan.base_bytes, distance_bytes(m.base, low));
    plan.bytes += plan.minis.size() * (3 + plan.base_bytes);
}

template <bool Simd>
void write_packed(std::span<const std::int64_t> v, const Plan& plan, Kind kind, std::int64_t start,
                  Bytes& out) {
    const PackedHead head{kind, static_cast<std::uint8_t>(plan.base_bytes),
                          static_cast<std::uint16_t>(plan.scale), 0, plan.reference, start};
    const auto* h = reinterpret_cast<const std::uint8_t*>(&head);
    out.insert(out.end(), h, h + sizeof head);
    for (const MiniPlan& m : plan.minis) out.push_back(m.width);
    for (const MiniPlan& m : plan.minis) out.push_back(m.exceptions);
    for (const MiniPlan& m : plan.minis) out.push_back(m.exception_bytes);
    for (const MiniPlan& m : plan.minis)
        put_signed(out, minus(m.base, plan.reference), plan.base_bytes);

    for (std::size_t k = 0; k < plan.minis.size(); ++k) {
        const std::int64_t* in = v.data() + k * kMini;
        const MiniPlan& m = plan.minis[k];
        if (m.width == kRawWidth) {
            for (std::uint32_t i = 0; i < kMini; ++i) put_signed(out, minus(in[i], m.base), 8);
            continue;
        }
        std::uint32_t numbers[kMini];
        std::uint8_t where[kMini];
        std::uint32_t exceptions = 0;
        for (std::uint32_t i = 0; i < kMini; ++i) {
            const std::uint64_t above = u(in[i]) - u(m.base);
            const std::uint64_t number = plan.scale == 1 ? above : above / 100;
            const bool fits = number >> m.width == 0 && number * plan.scale == above;
            numbers[i] = fits ? static_cast<std::uint32_t>(number) : 0;
            where[exceptions] = static_cast<std::uint8_t>(i);
            exceptions += !fits;
        }
        const std::size_t at = out.size();
        out.resize(at + bitpack::packed_bytes(m.width));
        bitpack::pack<Simd>(numbers, m.width, out.data() + at);
        out.insert(out.end(), where, where + exceptions);
        for (std::uint32_t e = 0; e < exceptions; ++e)
            put_signed(out, minus(in[where[e]], m.base), m.exception_bytes);
    }
    out.insert(out.end(), kPadding, 0);
}

template <bool Simd>
bool read_packed(std::span<const std::uint8_t> bytes, std::uint32_t rows, std::int64_t* out) {
    PackedHead head;
    const std::size_t minis = (rows + kMini - 1) / kMini;
    if (bytes.size() < sizeof head) return false;
    std::memcpy(&head, bytes.data(), sizeof head);
    if (head.base_bytes > 8 || head.scale == 0) return false;
    std::size_t at = sizeof head + minis * (3U + head.base_bytes);
    if (bytes.size() < at + kPadding) return false;
    // From here on, `at` never passes `end`, and kPadding bytes follow `end`.
    const std::size_t end = bytes.size() - kPadding;
    const std::uint8_t* p = bytes.data();
    const std::uint8_t *widths = p + sizeof head, *counts = widths + minis,
                       *sizes = counts + minis, *bases = sizes + minis;
    std::int64_t last = head.start;
    for (std::size_t k = 0; k < minis; ++k, out += kMini) {
        const std::uint32_t width = widths[k], exceptions = counts[k], size = sizes[k];
        const std::int64_t offset =
            head.base_bytes ? get_signed(bases + k * head.base_bytes, head.base_bytes) : 0;
        const std::uint64_t base = u(head.reference) + u(offset);
        if (width == kRawWidth) {
            if (end - at < kMini * 8) return false;
            for (std::uint32_t i = 0; i < kMini; ++i)
                out[i] = s(base + u(get_signed(p + at + i * 8, 8)));
            at += kMini * 8;
        } else {
            const std::size_t packed = bitpack::packed_bytes(width);
            if (width > bitpack::kMaxWidth || size > 8 || (exceptions > 0 && size == 0) ||
                end - at < packed + exceptions * (1U + size))
                return false;
            bitpack::unpack<Simd>(p + at, width, s(base), head.scale, out);
            const std::uint8_t *where = p + at + packed, *values = where + exceptions;
            for (std::uint32_t e = 0; e < exceptions; ++e)
                out[where[e]] = s(base + u(get_signed(values + e * size, size)));
            at += packed + exceptions * (1U + size);
        }
        if (head.kind == Kind::Delta) last = bitpack::prefix_sum<Simd>(out, last);
    }
    return at == end;
}

// The distinct values of a block, most frequent first, and each row's place in
// that list. Gives up as soon as there are too many.
class DictionaryBuilder {
public:
    bool build(std::span<const std::int64_t> v) {
        std::fill(slots_.begin(), slots_.end(), Slot{});
        values_.clear();
        places_.clear();
        for (const std::int64_t x : v) {
            Slot& slot = find(x);
            if (slot.count == 0) {
                if (values_.size() == kMaxDictionary) return false;
                slot.value = x;
                values_.push_back(x);
            }
            ++slot.count;
        }
        // Equal counts: the smaller value first, so the same block always gives
        // the same bytes.
        std::sort(values_.begin(), values_.end(), [&](std::int64_t a, std::int64_t b) {
            const std::uint32_t ca = find(a).count, cb = find(b).count;
            return ca != cb ? ca > cb : a < b;
        });
        for (std::size_t i = 0; i < values_.size(); ++i)
            find(values_[i]).place = static_cast<std::uint32_t>(i);
        for (const std::int64_t x : v) places_.push_back(find(x).place);
        return true;
    }
    const std::vector<std::int64_t>& values() const noexcept { return values_; }
    std::vector<std::int64_t>& places() noexcept { return places_; }

private:
    struct Slot {
        std::int64_t value = 0;
        std::uint32_t count = 0, place = 0;
    };
    // Four slots per value at most, so a free one is always close.
    static constexpr std::size_t kSlots = kMaxDictionary * 4;
    Slot& find(std::int64_t x) noexcept {
        std::size_t i = u(x) * 0x9E37'79B9'7F4A'7C15U >> 52;
        static_assert(kSlots == std::size_t{1} << (64 - 52));
        while (slots_[i].count != 0 && slots_[i].value != x) i = (i + 1) % kSlots;
        return slots_[i];
    }
    std::vector<Slot> slots_ = std::vector<Slot>(kSlots);
    std::vector<std::int64_t> values_, places_;
};

}  // namespace detail

// Keeps its working memory between blocks. One per thread.
template <bool Simd = true>
class Encoder {
public:
    // Appends the block to `out`. Any values are allowed.
    void encode(std::span<const std::int64_t> v, Bytes& out) { encode(v, out, true); }

private:
    void encode(std::span<const std::int64_t> v, Bytes& out, bool may_be_sparse) {
        if (v.empty()) return;
        const auto [low, high] = std::minmax_element(v.begin(), v.end());
        if (*low == *high) {
            out.push_back(static_cast<std::uint8_t>(Kind::Constant));
            return detail::put_signed(out, *low, 8);
        }
        const auto zeros = static_cast<std::size_t>(std::count(v.begin(), v.end(), 0));
        if (may_be_sparse && zeros > v.size() / 16) return encode_with_zeros(v, zeros, out);

        // In the order of decoding speed. A slower one must save at least 1/32.
        std::size_t best = 1 + v.size_bytes();
        Kind kind = Kind::Plain;
        const auto offer = [&](Kind k, std::size_t bytes) {
            if (bytes >= best - best / 32) return false;
            best = bytes, kind = k;
            return true;
        };
        copy_padded(v, padded_);
        plan_both(padded_, plan_);
        offer(Kind::Packed, plan_.bytes);
        deltas(padded_, steps_);
        plan_both(steps_, step_plan_);
        offer(Kind::Delta, step_plan_.bytes);
        if (dictionary_.build(v)) {
            pad(dictionary_.places());
            detail::make_plan<1>(dictionary_.places(), place_plan_);
            offer(Kind::Dictionary, 3 + dictionary_.values().size() * 8 + place_plan_.bytes);
        }
        switch (kind) {
            case Kind::Packed:
                return detail::write_packed<Simd>(padded_, plan_, Kind::Packed, 0, out);
            case Kind::Delta:
                return detail::write_packed<Simd>(steps_, step_plan_, Kind::Delta, v[0], out);
            case Kind::Dictionary: {
                const auto n = static_cast<std::uint16_t>(dictionary_.values().size());
                out.push_back(static_cast<std::uint8_t>(Kind::Dictionary));
                out.push_back(static_cast<std::uint8_t>(n & 0xFF));
                out.push_back(static_cast<std::uint8_t>(n >> 8));
                for (const std::int64_t x : dictionary_.values()) detail::put_signed(out, x, 8);
                return detail::write_packed<Simd>(dictionary_.places(), place_plan_, Kind::Packed,
                                                  0, out);
            }
            default:
                out.push_back(static_cast<std::uint8_t>(Kind::Plain));
                for (const std::int64_t x : v) detail::put_signed(out, x, 8);
        }
    }

    // Tries it with and without the zeros and keeps the smaller one.
    void encode_with_zeros(std::span<const std::int64_t> v, std::size_t zeros, Bytes& out) {
        const std::size_t at = out.size();
        encode(v, out, false);
        const std::size_t dense = out.size() - at;
        Bytes sparse;
        sparse.push_back(static_cast<std::uint8_t>(Kind::Sparse));
        std::vector<std::uint64_t> mask((v.size() + 63) / 64);
        std::vector<std::int64_t> rest;
        rest.reserve(v.size() - zeros);
        for (std::size_t i = 0; i < v.size(); ++i)
            if (v[i] != 0) {
                mask[i / 64] |= std::uint64_t{1} << (i % 64);
                rest.push_back(v[i]);
            }
        const auto* m = reinterpret_cast<const std::uint8_t*>(mask.data());
        sparse.insert(sparse.end(), m, m + mask.size() * 8);
        encode(rest, sparse, false);
        if (sparse.size() < dense - dense / 32) {
            out.resize(at);
            out.insert(out.end(), sparse.begin(), sparse.end());
        }
    }

    // The last miniblock is filled up with its last value, which costs nothing
    // in Packed and nothing in Delta.
    static void pad(std::vector<std::int64_t>& v) {
        v.resize((v.size() + kMini - 1) / kMini * kMini, v.back());
    }
    static void copy_padded(std::span<const std::int64_t> v, std::vector<std::int64_t>& to) {
        to.assign(v.begin(), v.end());
        pad(to);
    }
    // The first step is 0: the first value is kept as `start`.
    static void deltas(const std::vector<std::int64_t>& v, std::vector<std::int64_t>& to) {
        to.resize(v.size());
        to[0] = 0;
        for (std::size_t i = 1; i < v.size(); ++i) to[i] = detail::minus(v[i], v[i - 1]);
    }
    void plan_both(const std::vector<std::int64_t>& v, detail::Plan& plan) {
        detail::make_plan<1>(v, plan);
        detail::make_plan<100>(v, cents_plan_);
        if (cents_plan_.bytes < plan.bytes) std::swap(plan, cents_plan_);
    }

    std::vector<std::int64_t> padded_, steps_;
    detail::Plan plan_, step_plan_, place_plan_, cents_plan_;
    detail::DictionaryBuilder dictionary_;
};

// False when the bytes cannot be a block of `rows` values (at most kBlockRows).
// Never reads outside `bytes`, whatever they hold. `out` always needs room for
// kBlockRows + kDecodeSlack values: whole miniblocks are written.
template <bool Simd = true>
bool decode(std::span<const std::uint8_t> bytes, std::uint32_t rows, std::int64_t* out,
            bool may_be_sparse = true) {
    if (rows == 0) return bytes.empty();
    if (bytes.empty() || rows > kBlockRows) return false;
    const auto rest = bytes.subspan(1);
    switch (static_cast<Kind>(bytes[0])) {
        case Kind::Plain:
            if (rest.size() != std::size_t{rows} * 8) return false;
            std::memcpy(out, rest.data(), rest.size());
            return true;
        case Kind::Constant:
            if (rest.size() != 8) return false;
            std::fill_n(out, rows, detail::get_signed(rest.data(), 8));
            return true;
        case Kind::Packed:
        case Kind::Delta: return detail::read_packed<Simd>(bytes, rows, out);
        case Kind::Dictionary: {
            if (rest.size() < 2) return false;
            const std::size_t n = rest[0] | static_cast<std::size_t>(rest[1]) << 8;
            if (n > kMaxDictionary || rest.size() < 2 + n * 8) return false;
            // Always 1,024 entries and a mask, so a damaged place reads a 0 and
            // never other memory.
            std::int64_t values[kMaxDictionary] = {};
            std::memcpy(values, rest.data() + 2, n * 8);
            const auto places = rest.subspan(2 + n * 8);
            if (places.empty() || static_cast<Kind>(places[0]) != Kind::Packed ||
                !detail::read_packed<Simd>(places, rows, out))
                return false;
            for (std::uint32_t i = 0; i < rows; ++i)
                out[i] = values[detail::u(out[i]) % kMaxDictionary];
            return true;
        }
        case Kind::Sparse: {
            const std::size_t words = (rows + 63) / 64;
            if (!may_be_sparse || rest.size() < words * 8) return false;
            std::uint64_t mask[kBlockRows / 64];
            std::memcpy(mask, rest.data(), words * 8);
            if (rows % 64 != 0 && mask[words - 1] >> (rows % 64) != 0) return false;
            std::uint32_t count = 0;
            for (std::size_t i = 0; i < words; ++i)
                count += static_cast<std::uint32_t>(std::popcount(mask[i]));
            if (!decode<Simd>(rest.subspan(words * 8), count, out, false)) return false;
            bitpack::spread<Simd>(out, count, mask, rows);
            return true;
        }
        default: return false;
    }
}

}  // namespace qb::codec
