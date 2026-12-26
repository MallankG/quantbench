#pragma once
// The box that our model files come in (docs/CONTRACTS.md, section 5): four
// letters, a JSON header, and named tables of floats. Trusts nothing in the file.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "le/memory/mapped_array.hpp"
#include "nlohmann/json.hpp"
#include "qb/ingest/itch_reader.hpp"

namespace qb::model {

using nlohmann::json;
using Shape = std::vector<std::size_t>;

inline void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}
// A whole number from a header, inside limits that keep later sums from overflowing.
inline std::size_t whole_number(const json& v, const std::string& name, std::size_t low,
                                std::size_t high) {
    check(v.is_number_unsigned(), name + " must be a whole number");
    const auto n = v.get<std::uint64_t>();
    check(n >= low && n <= high, name + " is " + std::to_string(n) + ", outside " +
                                     std::to_string(low) + " to " + std::to_string(high));
    return n;
}

struct Tensor {
    Shape shape;
    std::span<const float> values;  // starts at a multiple of 64 bytes
};

class Container {
public:
    // Copies what it needs, so `file` may go away afterwards.
    Container(std::span<const std::uint8_t> file, const char* magic) {
        constexpr std::size_t kFixed = 8;  // the letters, and the length of the header
        check(file.size() >= kFixed && std::memcmp(file.data(), magic, 4) == 0,
              std::string("not a ") + magic + " file");
        std::uint32_t length = 0;
        std::memcpy(&length, file.data() + 4, 4);
        check(length <= kMaxHeader && length <= file.size() - kFixed,
              "the header says " + std::to_string(length) + " bytes, which cannot be right");
        const auto* text = reinterpret_cast<const char*>(file.data()) + kFixed;
        header_ = json::parse(text, text + length);
        const std::size_t start = (kFixed + length + kAlign - 1) / kAlign * kAlign;
        check(start <= file.size(), "the file ends inside the header");
        read_tensors(file.subspan(start));
        header_.erase("tensors");
    }
    static Container load(const std::string& path, const char* magic) {
        const MappedFile file(path);
        try {
            return Container(std::span(file.data(), file.size()), magic);
        } catch (const std::exception& e) {
            throw std::runtime_error(path + ": " + e.what());
        }
    }

    const json& header() const noexcept { return header_; }  // without the list of tensors
    const std::map<std::string, Tensor>& tensors() const noexcept { return tensors_; }

private:
    static constexpr std::size_t kAlign = 64, kMaxHeader = 1U << 20;

    void read_tensors(std::span<const std::uint8_t> area) {
        const json& list = header_.at("tensors");
        check(list.is_array(), "tensors must be a list");
        struct Piece {
            std::size_t offset, count;
            std::string name;
        };
        // First check all, then copy: a broken file costs no memory.
        std::vector<Piece> pieces;
        std::size_t total = 0;
        for (const json& t : list) {
            const auto name = t.at("name").get<std::string>();
            check(tensors_.emplace(name, Tensor{}).second, "tensor " + name + " is listed twice");
            const json& shape = t.at("shape");
            check(shape.is_array() && !shape.empty(), "tensor " + name + " has no shape");
            std::size_t count = 1;
            for (const json& d : shape) {
                // Stays inside the file at every step, so the product cannot overflow.
                tensors_[name].shape.push_back(whole_number(
                    d, "a side of tensor " + name, 1, std::max<std::size_t>(area.size() / 4, 1)));
                count *= tensors_[name].shape.back();
                check(count <= area.size() / sizeof(float),
                      "tensor " + name + " is larger than the file");
            }
            const std::size_t offset =
                whole_number(t.at("offset"), "the offset of tensor " + name, 0, area.size());
            check(offset % kAlign == 0, "tensor " + name + " does not start at a multiple of 64");
            check(count * sizeof(float) <= area.size() - offset,
                  "tensor " + name + " ends after the file");
            pieces.push_back({offset, count, name});
            total += padded(count);
        }
        std::ranges::sort(pieces, {}, &Piece::offset);
        for (std::size_t i = 1; i < pieces.size(); ++i)
            check(pieces[i - 1].offset + pieces[i - 1].count * sizeof(float) <= pieces[i].offset,
                  "tensors " + pieces[i - 1].name + " and " + pieces[i].name + " overlap");

        values_ = le::MappedArray<float>(total, le::Pages::Lazy);  // starts on a page
        std::size_t at = 0;
        for (const Piece& p : pieces) {
            float* to = &values_[at];
            std::memcpy(to, area.data() + p.offset, p.count * sizeof(float));
            check(std::all_of(to, to + p.count, [](float v) { return std::isfinite(v); }),
                  "tensor " + p.name + " holds a value that is not a number");
            tensors_[p.name].values = {to, p.count};
            at += padded(p.count);
        }
    }
    static std::size_t padded(std::size_t floats) noexcept { return (floats + 15) / 16 * 16; }

    json header_;
    std::map<std::string, Tensor> tensors_;
    le::MappedArray<float> values_;
};

}  // namespace qb::model
