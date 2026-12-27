// Feeds damaged blocks to the decoders. They may refuse, but must not read or
// write outside their memory, and the scalar and SIMD versions must agree.
//
// With clang and -DQB_FUZZ=ON this is a libFuzzer program. test_tickdb_fuzz.cpp
// calls the same function with its own damaged blocks, so it also runs in the
// ordinary tests and with gcc's address sanitizer.
#include <cstdlib>
#include <memory>

#include "qb/tickdb/order_ids.hpp"

namespace {
using namespace qb;
using Values = std::vector<std::int64_t>;

void require(bool ok) {
    if (!ok) std::abort();
}
// Exactly as large as the bytes, so that reading one too many is caught.
std::unique_ptr<std::uint8_t[]> exact_copy(std::span<const std::uint8_t> b) {
    auto p = std::make_unique<std::uint8_t[]>(b.size());
    std::copy(b.begin(), b.end(), p.get());
    return p;
}
Values room() { return Values(kBlockRows + kDecodeSlack); }

void one_block(std::span<const std::uint8_t> bytes, std::uint32_t rows) {
    const auto copy = exact_copy(bytes);
    static Values fast = room(), slow = room();
    const bool a = codec::decode<true>({copy.get(), bytes.size()}, rows, fast.data());
    const bool b = codec::decode<false>({copy.get(), bytes.size()}, rows, slow.data());
    require(a == b);
    if (a) require(std::equal(fast.begin(), fast.begin() + rows, slow.begin()));
}
void order_ids_block(std::span<const std::uint8_t> bytes, std::span<const std::uint8_t> types) {
    const auto copy = exact_copy(bytes);
    static order_ids::Scratch scratch;
    static Values out = room(), zeros(kBlockRows);
    const auto rows = static_cast<std::uint32_t>(types.size());
    for (std::uint32_t i = 0; i < rows; ++i) scratch.type[i] = types[i] % kEventTypes;
    (void)order_ids::decode_ids({copy.get(), bytes.size()}, rows, scratch, out.data());
    codec::Bytes aux{static_cast<std::uint8_t>(codec::Kind::Aux)};
    codec::Encoder<> encoder;
    encoder.encode(std::span(zeros).first(rows), aux);
    (void)order_ids::decode_aux(aux, {copy.get(), bytes.size()}, rows, scratch, out.data());
}
void round_trip(std::span<const std::uint8_t> bytes) {
    Values in(std::min<std::size_t>(bytes.size() / 8, kBlockRows));
    if (in.empty()) return;
    std::memcpy(in.data(), bytes.data(), in.size() * 8);
    static codec::Encoder<> encoder;
    codec::Bytes packed;
    encoder.encode(in, packed);
    static Values out = room();
    require(codec::decode(packed, static_cast<std::uint32_t>(in.size()), out.data()));
    require(std::equal(in.begin(), in.end(), out.begin()));
}
}  // namespace

// Byte 0 picks the test, bytes 1 and 2 the number of rows, the rest is data.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 3) return 0;
    const std::uint32_t rows = (data[1] | std::uint32_t{data[2]} << 8) + 1U;
    const std::span rest(data + 3, size - 3);
    switch (data[0] % 3) {
        case 0: one_block(rest, rows); break;
        case 1:
            if (rest.size() >= rows) order_ids_block(rest.subspan(rows), rest.first(rows));
            break;
        case 2: round_trip(rest); break;
    }
    return 0;
}
