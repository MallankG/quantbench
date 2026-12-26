#pragma once
// Order ids, stored by what they mean.
//
// An order id is a number near 300 million that looks random when an order is
// executed or deleted, because orders leave in any order. Bit-packed by itself
// that costs about 25 bits a row, more than any other column.
//
// But there are only two cases. An id is NEW (an Add, or the new id of a
// Replace), and new ids only grow, so the step from the last one is small. Or
// it is OLD, and most orders live for a short time, so the Add is only a few
// orders back. We store "the 12th newest order", not the id. An order from
// before this block is stored as its distance from the newest id.
//
// The event type says which case a row is, so it is not stored again. The
// price: order_id cannot be read without `type`, nor `aux` without both.
#include <array>

#include "qb/tickdb/codec.hpp"

namespace qb::order_ids {

namespace detail {

// What a row does with order ids. Two of these are true for a Replace.
struct Rule {
    bool refers = false;  // order_id is an order that already exists
    bool creates = false; // order_id (Add) or aux (Replace) is a new order
    bool in_aux = false;  // ... and it is aux
};
inline constexpr auto kRules = [] {
    std::array<Rule, 16> r{};
    const auto at = [&](EventType t) -> Rule& { return r[static_cast<std::size_t>(t)]; };
    for (const EventType t : {EventType::Execute, EventType::ExecuteAt, EventType::Cancel,
                              EventType::Delete, EventType::Replace})
        at(t).refers = true;
    at(EventType::Add).creates = at(EventType::Replace).creates = true;
    at(EventType::Replace).in_aux = true;
    return r;
}();
// Any number is allowed: a damaged block can hold types that do not exist.
inline Rule rule_of(std::int64_t type) noexcept {
    return kRules[std::min<std::uint64_t>(static_cast<std::uint64_t>(type), kRules.size() - 1)];
}

struct Head {
    codec::Kind kind = codec::Kind::OrderIds;
    std::uint8_t reserved[3] = {};
    std::uint32_t created = 0, back = 0, older = 0;                    // how many of each
    std::uint32_t created_bytes = 0, back_bytes = 0, older_bytes = 0;  // and their sizes
};
static_assert(sizeof(Head) == 28);

// Order id to place in `created`, for one block. Open addressing, at most half full.
class Places {
public:
    Places() : slots_(kSlots) {}
    void clear() { std::fill(slots_.begin(), slots_.end(), Slot{}); }
    void set(std::int64_t id, std::uint32_t place) {
        Slot& s = find(id);
        s = {id, place + 1};
    }
    // Place + 1, or 0 when this block did not create the order.
    std::uint32_t get(std::int64_t id) { return find(id).place; }

private:
    struct Slot {
        std::int64_t id = 0;
        std::uint32_t place = 0;
    };
    static constexpr std::size_t kSlots = 2 * kBlockRows;
    Slot& find(std::int64_t id) {
        std::size_t i = static_cast<std::uint64_t>(id) * 0x9E37'79B9'7F4A'7C15U >> 47;
        static_assert(kSlots == std::size_t{1} << (64 - 47));
        while (slots_[i].place != 0 && slots_[i].id != id) i = (i + 1) % kSlots;
        return slots_[i];
    }
    std::vector<Slot> slots_;
};

}  // namespace detail

template <bool Simd = true>
class Encoder {
public:
    // Appends the two blocks. False, and nothing appended, when a row does not
    // follow the rules above (an id where the type has none): then the caller
    // stores both columns the ordinary way.
    bool encode(std::span<const std::int64_t> type, std::span<const std::int64_t> order_id,
                std::span<const std::int64_t> aux, codec::Bytes& id_out, codec::Bytes& aux_out) {
        created_.clear(), back_.clear(), older_.clear();
        places_.clear();
        other_aux_.assign(aux.begin(), aux.end());
        for (std::size_t i = 0; i < type.size(); ++i) {
            const auto n = static_cast<std::uint32_t>(created_.size());
            const detail::Rule rule = detail::rule_of(type[i]);
            if (rule.refers) {
                const std::uint32_t place = places_.get(order_id[i]);
                back_.push_back(place == 0 ? 0 : n - place + 1);
                if (place == 0)
                    older_.push_back(codec::detail::minus(n ? created_[n - 1] : 0, order_id[i]));
            } else if (!rule.creates && order_id[i] != 0) {
                return false;
            }
            if (rule.creates) create(rule.in_aux ? aux[i] : order_id[i]);
            if (rule.in_aux) other_aux_[i] = 0;
        }
        const std::size_t at = id_out.size();
        id_out.resize(at + sizeof(detail::Head));
        detail::Head head;
        const auto add = [&](const std::vector<std::int64_t>& v, std::uint32_t& count,
                             std::uint32_t& bytes) {
            const std::size_t before = id_out.size();
            codec_.encode(v, id_out);
            count = static_cast<std::uint32_t>(v.size());
            bytes = static_cast<std::uint32_t>(id_out.size() - before);
        };
        add(created_, head.created, head.created_bytes);
        add(back_, head.back, head.back_bytes);
        add(older_, head.older, head.older_bytes);
        std::memcpy(id_out.data() + at, &head, sizeof head);

        aux_out.push_back(static_cast<std::uint8_t>(codec::Kind::Aux));
        codec_.encode(other_aux_, aux_out);
        return true;
    }

private:
    void create(std::int64_t id) {
        places_.set(id, static_cast<std::uint32_t>(created_.size()));
        created_.push_back(id);
    }
    codec::Encoder<Simd> codec_;
    detail::Places places_;
    std::vector<std::int64_t> created_, back_, older_, other_aux_;
};

// Working memory for decoding. One per thread.
struct Scratch {
    using Block = std::vector<std::int64_t>;
    Block type = Block(kBlockRows + kDecodeSlack), created = type, back = type, older = type;
};

namespace detail {
template <bool Simd>
bool read_created(std::span<const std::uint8_t> bytes, std::uint32_t rows, Head& head,
                  Scratch& s) {
    if (bytes.size() < sizeof head) return false;
    std::memcpy(&head, bytes.data(), sizeof head);
    return head.kind == codec::Kind::OrderIds && head.created <= rows && head.back <= rows &&
           head.older <= head.back &&
           bytes.size() == sizeof head + std::uint64_t{head.created_bytes} + head.back_bytes +
                               head.older_bytes &&
           codec::decode<Simd>(bytes.subspan(sizeof head, head.created_bytes), head.created,
                               s.created.data());
}
}  // namespace detail

// `s.type` must hold the block's `type` column. False when the bytes cannot
// belong to it.
template <bool Simd = true>
bool decode_ids(std::span<const std::uint8_t> bytes, std::uint32_t rows, Scratch& s,
                std::int64_t* out) {
    detail::Head head;
    if (!detail::read_created<Simd>(bytes, rows, head, s)) return false;
    const auto rest = bytes.subspan(sizeof head + head.created_bytes);
    if (!codec::decode<Simd>(rest.first(head.back_bytes), head.back, s.back.data()) ||
        !codec::decode<Simd>(rest.subspan(head.back_bytes), head.older, s.older.data()))
        return false;
    // The types come in no pattern that a CPU could guess, and a wrong guess
    // costs more than all the work here. So there are no branches: every row
    // looks up all its possible answers and keeps one of them with a mask.
    // No index can leave its array: `n`, `back` and `older` grow by at most 1 a
    // row, and `steps` is cut to `n`. Wrong counts show at the end.
    std::uint64_t n = 0, back = 0, older = 0;  // how many of each we have used
    std::uint64_t newest = 0, bad = 0;
    const auto mask = [](bool b) { return std::uint64_t{0} - std::uint64_t{b}; };
    for (std::uint32_t i = 0; i < rows; ++i) {
        const detail::Rule rule = detail::rule_of(s.type[i]);
        const auto steps = static_cast<std::uint64_t>(s.back[back]);
        const auto here = static_cast<std::uint64_t>(s.created[n]);
        const auto earlier = static_cast<std::uint64_t>(s.created[n - std::min(steps, n)]);
        const std::uint64_t before = newest - static_cast<std::uint64_t>(s.older[older]);
        const std::uint64_t in_block = mask(steps != 0), refers = mask(rule.refers),
                            creates = mask(rule.creates);
        const std::uint64_t old_id = (earlier & in_block) | (before & ~in_block);
        out[i] = static_cast<std::int64_t>((old_id & refers) | (here & creates & ~refers));
        bad |= refers & mask(steps > n);
        newest = (here & creates) | (newest & ~creates);
        back += rule.refers;
        older += rule.refers & (steps == 0);
        n += rule.creates;
    }
    return !bad && n == head.created && back == head.back && older == head.older;
}

template <bool Simd = true>
bool decode_aux(std::span<const std::uint8_t> bytes, std::span<const std::uint8_t> id_bytes,
                std::uint32_t rows, Scratch& s, std::int64_t* out) {
    detail::Head head;
    if (bytes.empty() || !detail::read_created<Simd>(id_bytes, rows, head, s) ||
        !codec::decode<Simd>(bytes.subspan(1), rows, out))
        return false;
    std::uint64_t n = 0;
    for (std::uint32_t i = 0; i < rows; ++i) {
        const detail::Rule rule = detail::rule_of(s.type[i]);
        const std::int64_t take = -std::int64_t{rule.in_aux};  // all ones or all zeros
        out[i] = (s.created[n] & take) | (out[i] & ~take);
        n += rule.creates;
    }
    return n == head.created;
}

}  // namespace qb::order_ids
