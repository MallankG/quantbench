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
#include "qb/tickdb/codec.hpp"

namespace qb::order_ids {

namespace detail {

inline bool refers(std::int64_t type) noexcept {  // order_id is an order that already exists
    const auto t = static_cast<EventType>(type);
    return t == EventType::Execute || t == EventType::ExecuteAt || t == EventType::Cancel ||
           t == EventType::Delete || t == EventType::Replace;
}
inline bool is(std::int64_t type, EventType t) noexcept {
    return type == static_cast<std::int64_t>(t);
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
            if (detail::refers(type[i])) {
                const std::uint32_t place = places_.get(order_id[i]);
                back_.push_back(place == 0 ? 0 : n - place + 1);
                if (place == 0)
                    older_.push_back(codec::detail::minus(n ? created_[n - 1] : 0, order_id[i]));
            }
            if (detail::is(type[i], EventType::Add)) {
                create(order_id[i]);
            } else if (detail::is(type[i], EventType::Replace)) {
                create(aux[i]);
                other_aux_[i] = 0;
            } else if (!detail::refers(type[i]) && order_id[i] != 0) {
                return false;
            }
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
    std::uint32_t n = 0, back = 0, older = 0;  // how many of each we have used
    for (std::uint32_t i = 0; i < rows; ++i) {
        const std::int64_t type = s.type[i];
        std::int64_t id = 0;
        if (detail::refers(type)) {
            if (back == head.back) return false;
            const auto steps = static_cast<std::uint64_t>(s.back[back++]);
            if (steps > n) return false;
            if (steps > 0) {
                id = s.created[n - steps];
            } else {
                if (older == head.older) return false;
                id = codec::detail::minus(n ? s.created[n - 1] : 0, s.older[older++]);
            }
        }
        if (detail::is(type, EventType::Add) || detail::is(type, EventType::Replace)) {
            if (n == head.created) return false;
            if (detail::is(type, EventType::Add)) id = s.created[n];
            ++n;
        }
        out[i] = id;
    }
    return n == head.created && back == head.back && older == head.older;
}

template <bool Simd = true>
bool decode_aux(std::span<const std::uint8_t> bytes, std::span<const std::uint8_t> id_bytes,
                std::uint32_t rows, Scratch& s, std::int64_t* out) {
    detail::Head head;
    if (bytes.empty() || !detail::read_created<Simd>(id_bytes, rows, head, s) ||
        !codec::decode<Simd>(bytes.subspan(1), rows, out))
        return false;
    std::uint32_t n = 0;
    for (std::uint32_t i = 0; i < rows; ++i) {
        const bool replace = detail::is(s.type[i], EventType::Replace);
        if (replace || detail::is(s.type[i], EventType::Add)) {
            if (n == head.created) return false;
            if (replace) out[i] = s.created[n];
            ++n;
        }
    }
    return n == head.created;
}

}  // namespace qb::order_ids
