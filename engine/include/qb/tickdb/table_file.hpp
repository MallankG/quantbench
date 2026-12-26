#pragma once
// One table on disk (`.qbt`), and the class that writes it.
//
//   8 bytes   magic
//   blocks    column 0 block 0, column 1 block 0, ..., column 0 block 1, ...
//   footer    FooterHead, column names, then one BlockEntry per column and block
//   tail      FileTail: where the footer is, and its checksum
//
// The footer comes last, so a block can go to disk as soon as it is full and
// nothing in the file is ever written twice. All numbers are little-endian.
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "qb/tickdb/crc32c.hpp"
#include "qb/tickdb/files.hpp"
#include "qb/tickdb/order_ids.hpp"
#include "qb/tickdb/schema.hpp"

namespace qb {

inline constexpr std::uint64_t kTableMagic = 0x3130'5442'4B43'4954;  // "TICKBT01"
inline constexpr std::size_t kMaxColumns = 64;
inline constexpr std::size_t kNameBytes = 24;

struct BlockEntry {  // everything a reader wants to know before it touches the block
    std::int64_t min = 0, max = 0;
    std::uint64_t offset = 0;
    std::uint32_t bytes = 0;
    std::uint32_t crc = 0;
};
struct FooterHead {
    std::uint64_t rows = 0;
    std::uint32_t columns = 0;
    std::uint32_t blocks = 0;  // per column; all full except the last
};
struct FileTail {
    std::uint64_t footer_offset = 0;
    std::uint32_t footer_bytes = 0;
    std::uint32_t footer_crc = 0;
    std::uint64_t magic = kTableMagic;
};
static_assert(sizeof(BlockEntry) == 32 && sizeof(FooterHead) == 16 && sizeof(FileTail) == 24);

template <class T>
void append_bytes(std::vector<std::uint8_t>& out, const T& v) {
    static_assert(std::is_trivially_copyable_v<T>);
    const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof(T));
}

class TableWriter {
public:
    // compress = false stores plain int64. Only the benchmarks use it, to
    // measure what compression is worth.
    TableWriter(const std::string& path, std::span<const std::string_view> columns,
                bool compress = true)
        : file_(Fd::open(path, O_WRONLY | O_CREAT | O_EXCL)),
          names_(columns.begin(), columns.end()),
          compress_(compress),
          linked_(compress && std::ranges::equal(columns, kEventColumns)),
          values_(columns.size()),
          packed_(columns.size()) {
        std::vector<std::uint8_t> head;
        append_bytes(head, kTableMagic);
        write(head);
    }

    // One value per column. Buffers grow as needed, so a quiet stock costs little.
    void append(std::span<const std::int64_t> row) {
        for (std::size_t c = 0; c < row.size(); ++c) values_[c].push_back(row[c]);
        ++rows_;
        if (values_[0].size() == kBlockRows) flush_block();
    }
    std::uint64_t rows() const noexcept { return rows_; }
    std::uint64_t bytes() const noexcept { return at_; }

    // After this the file is complete and on the disk.
    void finish() {
        if (!values_[0].empty()) flush_block();
        std::vector<std::uint8_t> footer;
        const auto columns = static_cast<std::uint32_t>(names_.size());
        append_bytes(footer, FooterHead{rows_, columns,
                                        static_cast<std::uint32_t>(entries_.size() / columns)});
        for (const std::string& name : names_) {
            char padded[kNameBytes] = {};
            name.copy(padded, kNameBytes - 1);
            append_bytes(footer, padded);
        }
        for (const BlockEntry& e : entries_) append_bytes(footer, e);
        const FileTail tail{at_, static_cast<std::uint32_t>(footer.size()),
                            crc32c(footer.data(), footer.size()), kTableMagic};
        append_bytes(footer, tail);
        write(footer);
        sync_file(file_);
    }

private:
    void write(std::span<const std::uint8_t> bytes) {
        write_all(file_, bytes);
        at_ += bytes.size();
    }
    void flush_block() {
        for (auto& p : packed_) p.clear();
        const bool ids = linked_ && id_encoder_.encode(values_[kTypeColumn], values_[kIdColumn],
                                                       values_[kAuxColumn], packed_[kIdColumn],
                                                       packed_[kAuxColumn]);
        for (std::size_t c = 0; c < values_.size(); ++c) {
            auto& v = values_[c];
            if (!compress_) codec::encode_plain(v, packed_[c]);
            else if (!ids || (c != kIdColumn && c != kAuxColumn)) encoder_.encode(v, packed_[c]);
            const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
            entries_.push_back({*lo, *hi, at_, static_cast<std::uint32_t>(packed_[c].size()),
                                crc32c(packed_[c].data(), packed_[c].size())});
            write(packed_[c]);
        }
        for (auto& v : values_) v.clear();
    }

    Fd file_;
    std::vector<std::string> names_;
    bool compress_;
    bool linked_;  // an events table, where order ids are stored with the help of `type`
    std::vector<std::vector<std::int64_t>> values_;
    std::vector<BlockEntry> entries_;  // block by block, all columns of a block together
    std::vector<codec::Bytes> packed_;
    codec::Encoder<> encoder_;
    order_ids::Encoder<> id_encoder_;
    std::uint64_t rows_ = 0, at_ = 0;
};

}  // namespace qb
