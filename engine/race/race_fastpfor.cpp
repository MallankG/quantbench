// Our compression against FastPFor, on real columns, on one core.
//   race_fastpfor DB DAY OUT.json
//
// FastPFor compresses 32-bit unsigned numbers and knows nothing about columns.
// Our columns are 64-bit. So there are two races:
//
// 1. SAME NUMBERS. Both get the same 32-bit numbers, made from a column by one
//    simple rule (below). Ours may use only its patched bit-packing, none of
//    its other tricks. FastPFor writes 32-bit results and ours 64-bit ones, so
//    FastPFor is also timed with the step to 64 bits, which a database of
//    64-bit columns would need.
// 2. WHOLE JOB. From the bytes on disk back to the 64-bit column. Ours uses
//    everything it has. FastPFor gets the numbers of race 1, and our own SIMD
//    code to undo the rule.
#include <immintrin.h>

#include <map>

#include "qb/tickdb/database.hpp"
#include "simdbinarypacking.h"
#include "simdfastpfor.h"
#include "tickdb_results.hpp"

namespace {
using namespace qb;
constexpr int kRuns = 7;

enum class Rule { Steps, SignedSteps, AboveLowest };
struct Subject {
    const char *table, *column;
    Rule rule;
    const char* rule_text;
};
constexpr Subject kSubjects[] = {
    {"events", "seq", Rule::Steps, "steps"},
    {"events", "ts", Rule::Steps, "steps in nanoseconds"},
    {"events", "order_id", Rule::AboveLowest, "distance from the block's lowest"},
    {"events", "price", Rule::AboveLowest, "distance from the block's lowest"},
    {"events", "qty", Rule::AboveLowest, "distance from the block's lowest"},
    {"quotes", "bid", Rule::SignedSteps, "steps, sign in the lowest bit"},
};

struct alignas(64) Numbers {
    std::uint32_t v[kBlockRows];
};
struct Block {  // one full block of one column
    const Table* table;
    int column;
    std::size_t index;
    std::int64_t start;  // first value, or the lowest
    std::unique_ptr<Numbers> numbers;
};

std::vector<Block> load(const Database& db, const std::string& day, const Subject& s,
                        std::uint64_t& cut) {
    std::vector<Block> out;
    std::vector<std::int64_t> v(kBlockRows + kDecodeSlack);
    for (const std::string& symbol : db.symbols(day)) {
        const Table& t = db.table(day, symbol, s.table);
        const int c = t.column(s.column);
        for (std::size_t b = 0; b < t.blocks(); ++b) {
            if (t.decode(c, b, v.data()) != kBlockRows) continue;
            Block block{&t, c, b, s.rule == Rule::AboveLowest ? t.stats(c, b).min : v[0],
                        std::make_unique<Numbers>()};
            for (std::uint32_t i = 0; i < kBlockRows; ++i) {
                const std::int64_t step = v[i] - v[i ? i - 1 : 0];
                const std::uint64_t n =
                    s.rule == Rule::AboveLowest ? static_cast<std::uint64_t>(v[i] - block.start)
                    : s.rule == Rule::Steps     ? static_cast<std::uint64_t>(step)
                                                : static_cast<std::uint64_t>(step << 1 ^ step >> 63);
                cut += n > UINT32_MAX;
                block.numbers->v[i] = static_cast<std::uint32_t>(std::min<std::uint64_t>(n, UINT32_MAX));
            }
            out.push_back(std::move(block));
        }
    }
    return out;
}

// Undoes a rule: 32-bit numbers to the 64-bit column.
void widen(const std::uint32_t* in, std::int64_t base, std::int64_t* out) {
    const __m256i b = _mm256_set1_epi64x(base);
    for (std::uint32_t i = 0; i < kBlockRows; i += 4)
        _mm256_storeu_si256(
            reinterpret_cast<__m256i*>(out + i),
            _mm256_add_epi64(b, _mm256_cvtepu32_epi64(
                                    _mm_load_si128(reinterpret_cast<const __m128i*>(in + i)))));
}
void undo(Rule rule, const std::uint32_t* in, std::int64_t start, std::int64_t* out) {
    if (rule == Rule::AboveLowest) return widen(in, start, out);
    if (rule == Rule::Steps) {
        widen(in, 0, out);
    } else {
        for (std::uint32_t i = 0; i < kBlockRows; ++i)
            out[i] = static_cast<std::int64_t>(in[i] >> 1) ^ -static_cast<std::int64_t>(in[i] & 1);
    }
    for (std::uint32_t i = 0; i < kBlockRows; i += bitpack::kMini)
        start = bitpack::prefix_sum(out + i, start);
}

struct Score {
    double values = 0, bytes = 0, pack_s = 0, unpack_s = 0, unpack_wide_s = 0;
    void operator+=(const Score& o) {
        values += o.values, bytes += o.bytes, pack_s += o.pack_s;
        unpack_s += o.unpack_s, unpack_wide_s += o.unpack_wide_s;
    }
    double bits() const { return bytes * 8 / values; }
};
void require(bool same) {
    if (!same) throw std::runtime_error("a codec did not give the numbers back");
}

template <class Codec>
Score race_fastpfor(const std::vector<Block>& blocks) {
    // FastPFor wants its output at the same alignment that it was written with.
    const std::size_t room = kBlockRows * 2;
    std::vector<std::unique_ptr<Numbers[]>> packed;
    std::vector<std::size_t> words(blocks.size());
    for (std::size_t b = 0; b < blocks.size(); ++b) packed.push_back(std::make_unique<Numbers[]>(2));
    Codec codec;
    Score s;
    s.values = static_cast<double>(blocks.size()) * kBlockRows;
    s.pack_s = bench::best_seconds(kRuns, [&] {
        for (std::size_t b = 0; b < blocks.size(); ++b) {
            words[b] = room;
            codec.encodeArray(blocks[b].numbers->v, kBlockRows, packed[b][0].v, words[b]);
        }
    });
    for (const std::size_t w : words) s.bytes += static_cast<double>(w) * 4;
    auto out = std::make_unique<Numbers>();
    std::vector<std::int64_t> wide(kBlockRows + kDecodeSlack);
    const auto unpack = [&](std::size_t b) {
        std::size_t n = kBlockRows;
        codec.decodeArray(packed[b][0].v, words[b], out->v, n);
    };
    s.unpack_s = bench::best_seconds(kRuns, [&] {
        for (std::size_t b = 0; b < blocks.size(); ++b) unpack(b);
    });
    s.unpack_wide_s = bench::best_seconds(kRuns, [&] {
        for (std::size_t b = 0; b < blocks.size(); ++b) unpack(b), widen(out->v, 0, wide.data());
    });
    for (std::size_t b = 0; b < blocks.size(); ++b) {
        unpack(b);
        require(std::equal(out->v, out->v + kBlockRows, blocks[b].numbers->v));
    }
    return s;
}

Score race_ours(const std::vector<Block>& blocks) {
    std::vector<codec::Bytes> packed(blocks.size());
    std::vector<std::vector<std::int64_t>> in;  // the column as the database holds it: 64 bits
    for (const Block& b : blocks) in.emplace_back(b.numbers->v, b.numbers->v + kBlockRows);
    Score s;
    s.values = static_cast<double>(blocks.size()) * kBlockRows;
    codec::detail::Plan plan;
    s.pack_s = bench::best_seconds(kRuns, [&] {
        for (std::size_t b = 0; b < blocks.size(); ++b) {
            packed[b].clear();
            codec::detail::make_plan<1>(in[b], plan);
            codec::detail::write_packed<true>(in[b], plan, codec::Kind::Packed, 0, packed[b]);
        }
    });
    for (const auto& p : packed) s.bytes += static_cast<double>(p.size());
    std::vector<std::int64_t> out(kBlockRows + kDecodeSlack);
    s.unpack_s = s.unpack_wide_s = bench::best_seconds(kRuns, [&] {
        for (const auto& p : packed) require(codec::decode(p, kBlockRows, out.data()));
    });
    for (std::size_t b = 0; b < blocks.size(); ++b) {
        require(codec::decode(packed[b], kBlockRows, out.data()));
        require(std::equal(in[b].begin(), in[b].end(), out.begin()));
    }
    return s;
}

Score whole_job_ours(const std::vector<Block>& blocks) {
    Score s;
    s.values = static_cast<double>(blocks.size()) * kBlockRows;
    std::vector<std::int64_t> out(kBlockRows + kDecodeSlack);
    for (const Block& b : blocks) s.bytes += b.table->packed_bytes(b.column, b.index);
    s.unpack_wide_s = bench::best_seconds(kRuns, [&] {
        for (const Block& b : blocks) b.table->decode(b.column, b.index, out.data());
    });
    return s;
}
Score whole_job_fastpfor(const std::vector<Block>& blocks, Rule rule, bool exact) {
    FastPForLib::SIMDFastPFor<8> codec;
    std::vector<std::unique_ptr<Numbers[]>> packed;
    std::vector<std::size_t> words(blocks.size(), kBlockRows * 2);
    Score s;
    s.values = static_cast<double>(blocks.size()) * kBlockRows;
    for (std::size_t b = 0; b < blocks.size(); ++b) {
        packed.push_back(std::make_unique<Numbers[]>(2));
        codec.encodeArray(blocks[b].numbers->v, kBlockRows, packed[b][0].v, words[b]);
        s.bytes += static_cast<double>(words[b]) * 4;
    }
    auto numbers = std::make_unique<Numbers>();
    std::vector<std::int64_t> out(kBlockRows + kDecodeSlack), want = out;
    const auto job = [&](std::size_t b) {
        std::size_t n = kBlockRows;
        codec.decodeArray(packed[b][0].v, words[b], numbers->v, n);
        undo(rule, numbers->v, blocks[b].start, out.data());
    };
    s.unpack_wide_s = bench::best_seconds(kRuns, [&] {
        for (std::size_t b = 0; b < blocks.size(); ++b) job(b);
    });
    if (exact)  // when no number was too large for 32 bits, the column must be back
        for (std::size_t b = 0; b < blocks.size(); ++b) {
            job(b);
            blocks[b].table->decode(blocks[b].column, blocks[b].index, want.data());
            require(std::equal(out.begin(), out.begin() + kBlockRows, want.begin()));
        }
    return s;
}

void run(const std::string& db_path, const std::string& day, const std::string& path) {
    const Database db(db_path);
    bench::Results results("compression", "events and quotes of " + day + ", 20 stocks, full blocks",
                           "one core, blocks of 65,536 values, fastest of 7 passes over the day");
    struct Entry {
        const char *id, *name;
        Score total;
    };
    Entry bp128{"bp128", "FastPFor library, SIMD-BP128", {}};
    Entry patched{"simdfastpfor", "FastPFor library, SIMDFastPFor256", {}};
    Entry ours{"ours", "ours, patched packing only", {}};
    Entry job_theirs{"simdfastpfor", "FastPFor library, SIMDFastPFor256", {}};
    Entry job_ours{"ours", "ours, everything", {}};

    const auto billions = [](const Score& s, double seconds) { return s.values / seconds / 1e9; };
    const auto report = [&](const std::string& where, const std::string& what, const Entry& e,
                            const Score& s, const std::string& note, bool same_numbers) {
        const std::string id = std::string(same_numbers ? "race-" : "job-") + where + "-" + e.id;
        const std::string name = what + ": " + e.name;
        results.add(id + "-bits", name, "size", "bits per value", "lower", s.bits(), note);
        results.add(id + "-unpack", name + ", to 64 bits", "unpacking speed", "billion values/s",
                    "higher", billions(s, s.unpack_wide_s), note);
        if (!same_numbers) return;
        if (e.id != ours.id)
            results.add(id + "-unpack32", name + ", to 32 bits", "unpacking speed",
                        "billion values/s", "higher", billions(s, s.unpack_s), note);
        results.add(id + "-pack", name, "packing speed", "billion values/s", "higher",
                    billions(s, s.pack_s), note);
    };

    for (const Subject& subject : kSubjects) {
        std::uint64_t cut = 0;
        const auto blocks = load(db, day, subject, cut);
        if (blocks.empty()) throw std::runtime_error("this day is too small for a race");
        std::string note = std::string("both get: ") + subject.rule_text;
        if (cut > 0)
            note += ". " + std::to_string(cut) + " of " + std::to_string(blocks.size() * kBlockRows) +
                    " numbers were cut to 32 bits, because FastPFor takes no larger ones";
        const std::string where = std::string(subject.table) + "-" + subject.column;
        const std::string what = std::string("Same numbers, ") + subject.table + "." + subject.column;
        for (Entry* e : {&bp128, &patched, &ours}) {
            const Score s = e == &bp128     ? race_fastpfor<FastPForLib::SIMDBinaryPacking>(blocks)
                            : e == &patched ? race_fastpfor<FastPForLib::SIMDFastPFor<8>>(blocks)
                                            : race_ours(blocks);
            report(where, what, *e, s, note, true);
            e->total += s;
        }
        const std::string job = std::string("Whole job, ") + subject.table + "." + subject.column;
        const Score theirs = whole_job_fastpfor(blocks, subject.rule, cut == 0), own = whole_job_ours(blocks);
        report(where, job, job_theirs, theirs, note, false);
        report(where, job, job_ours, own, "as stored in the database", false);
        job_theirs.total += theirs, job_ours.total += own;
    }
    const std::string all = "all six columns together";
    for (const Entry* e : {&bp128, &patched, &ours})
        report("all", "Same numbers, " + all, *e, e->total, "", true);
    for (const Entry* e : {&job_theirs, &job_ours})
        report("all", "Whole job, " + all, *e, e->total, "", false);

    auto& published = results.add(
        "lemire-boytsov-unpack", "SIMD-BP128 unpacking speed: the paper, and the same code here",
        "unpacking speed", "billion values/s", "none", billions(bp128.total, bp128.total.unpack_s),
        "FastPFor library's SIMD-BP128 to 32 bits, on our columns and our machine");
    published["published"] = {
        {"value", 2.3}, {"error", nullptr},
        {"source", "Lemire and Boytsov, Decoding billions of integers per second through "
                   "vectorization: 2.3 to 2.5 on one core of a 2011 desktop CPU, lists from web "
                   "search. Another machine and other data, so only the order of size compares"},
        {"url", "https://arxiv.org/pdf/1209.2137v5.pdf"}};
    results.save(path);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: race_fastpfor DB DAY OUT.json\n");
        return 2;
    }
    try {
        run(argv[1], argv[2], argv[3]);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
