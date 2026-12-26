#pragma once
// Turns one block of one column into bytes and back.
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "qb/tickdb/schema.hpp"

namespace qb::codec {

// Appends the block to `out`.
inline void encode(std::span<const std::int64_t> values, std::vector<std::uint8_t>& out) {
    const std::size_t at = out.size();
    out.resize(at + values.size_bytes());
    if (!values.empty()) std::memcpy(out.data() + at, values.data(), values.size_bytes());
}

// False when the bytes cannot be a block of `rows` values. Never reads outside
// `bytes`, whatever they hold.
inline bool decode(std::span<const std::uint8_t> bytes, std::uint32_t rows, std::int64_t* out) {
    if (bytes.size() != rows * sizeof(std::int64_t)) return false;
    if (rows > 0) std::memcpy(out, bytes.data(), bytes.size());
    return true;
}

}  // namespace qb::codec
