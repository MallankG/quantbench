#pragma once
// One linear layer: every output is a weighted sum of all inputs, plus a shift.
// Nearly all the time of a prediction is spent in this file.
//
// One rule decides the design: output j of a row is ALWAYS this chain,
//     s = shift[j];  s = fma(x[0], w[j][0], s);  s = fma(x[1], w[j][1], s);  ...
// one rounding per step, in this order. We may work on many rows and many
// outputs at the same time, and in any grouping, because two outputs never
// share a sum. So the bits cannot depend on the number of rows, on the width of
// the registers, or on where a row lies in its group. A library that splits one
// sum into parts, and picks the split by the size of the group, loses that.
#include <algorithm>
#include <array>
#include <utility>

#include "qb/model/simd.hpp"

namespace qb::model {

using simd::kLanes;

// Weights are stored in strips as wide as one tile: first the weights of input 0
// for all outputs of the strip, then of input 1, and so on. The kernel then reads
// memory strictly forward. The last strip is filled up with zeros.
template <class V>
struct Linear {
    static constexpr std::size_t kStrip = V::kTileVectors * kLanes;

    std::size_t in = 0, out = 0;
    const float* strips = nullptr;  // in * padded(out)
    const float* shift = nullptr;   // padded(out)

    static constexpr std::size_t padded(std::size_t n) noexcept {
        return (n + kLanes - 1) / kLanes * kLanes;
    }
    // `w` is out x in, row by row, as PyTorch stores it.
    static void pack(const float* w, std::size_t in, std::size_t out, float* strips) noexcept {
        for (std::size_t j0 = 0; j0 < out; j0 += kStrip) {
            const std::size_t width = std::min(kStrip, padded(out) - j0);
            for (std::size_t k = 0; k < in; ++k)
                for (std::size_t j = j0; j < j0 + width; ++j)
                    *strips++ = j < out ? w[j * in + k] : 0.0F;
        }
    }

    // x: rows x in. y: rows x out. They must not overlap.
    void apply(const float* x, std::size_t rows, float* y) const noexcept {
        // A strip stays in the fast cache while all rows pass over it.
        for (std::size_t j = 0; j < out; j += kStrip) {
            const std::size_t left = out - j;
            const Tile& tile = kTiles[left > (V::kTileVectors - 1) * kLanes ? V::kTileVectors - 1
                                                                            : (left - 1) / kLanes];
            const std::size_t width = std::min(left, kStrip);
            for (std::size_t i = 0; i < rows; i += V::kTileRows) {
                const std::size_t height = std::min(V::kTileRows, rows - i);
                tile.of_height[height - 1](*this, x + i * in, j, width, y + i * out + j);
            }
        }
    }

private:
    using Kernel = void (*)(const Linear&, const float*, std::size_t, std::size_t, float*) noexcept;
    struct Tile {
        Kernel of_height[V::kTileRows];
    };

    // Rows x (Vectors * 16) sums at once, each in its own register until the end.
    template <std::size_t Rows, std::size_t Vectors>
    static void kernel(const Linear& l, const float* x, std::size_t j, std::size_t width,
                       float* y) noexcept {
        V s[Rows][Vectors];
        for (std::size_t r = 0; r < Rows; ++r)
            for (std::size_t v = 0; v < Vectors; ++v) s[r][v] = V::load(l.shift + j + v * kLanes);
        const float* w = l.strips + j * l.in;
        for (std::size_t k = 0; k < l.in; ++k, w += Vectors * kLanes) {
            V weights[Vectors];
            for (std::size_t v = 0; v < Vectors; ++v) weights[v] = V::load(w + v * kLanes);
            for (std::size_t r = 0; r < Rows; ++r) {
                const V input = V::set(x[r * l.in + k]);
                for (std::size_t v = 0; v < Vectors; ++v)
                    s[r][v] = V::mul_add(input, weights[v], s[r][v]);
            }
        }
        for (std::size_t r = 0; r < Rows; ++r)
            for (std::size_t v = 0; v < Vectors; ++v) {
                float* to = y + r * l.out + v * kLanes;
                const std::size_t n = width - v * kLanes;
                n >= kLanes ? s[r][v].store(to) : s[r][v].store_first(to, n);
            }
    }

    // One compiled kernel for each tile size, so that the edges run at full speed.
    template <std::size_t Vectors, std::size_t... R>
    static constexpr Tile tile_of(std::index_sequence<R...>) noexcept {
        return {{&kernel<R + 1, Vectors>...}};
    }
    template <std::size_t... P>
    static constexpr std::array<Tile, sizeof...(P)> tiles(std::index_sequence<P...>) noexcept {
        return {tile_of<P + 1>(std::make_index_sequence<V::kTileRows>{})...};
    }
    static constexpr auto kTiles = tiles(std::make_index_sequence<V::kTileVectors>{});
};

}  // namespace qb::model
