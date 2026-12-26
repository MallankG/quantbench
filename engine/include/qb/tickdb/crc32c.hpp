#pragma once
// CRC32C, the checksum that iSCSI, ext4 and Btrfs use. x86 has an instruction
// for it (SSE4.2). The table version gives the same answer and is there to
// check the fast one.
#include <nmmintrin.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace qb {

inline std::uint32_t crc32c_simple(const std::uint8_t* p, std::size_t n) noexcept {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) c = (c >> 1) ^ (c & 1 ? 0x82F63B78U : 0U);
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = ~0U;
    for (std::size_t i = 0; i < n; ++i) c = (c >> 8) ^ table[(c ^ p[i]) & 0xFF];
    return ~c;
}

inline std::uint32_t crc32c(const std::uint8_t* p, std::size_t n) noexcept {
    std::uint64_t c = 0xFFFFFFFFU;
    for (; n >= 8; p += 8, n -= 8) {
        std::uint64_t word;
        std::memcpy(&word, p, 8);
        c = _mm_crc32_u64(c, word);
    }
    auto c32 = static_cast<std::uint32_t>(c);
    for (; n > 0; ++p, --n) c32 = _mm_crc32_u8(c32, *p);
    return ~c32;
}

}  // namespace qb
