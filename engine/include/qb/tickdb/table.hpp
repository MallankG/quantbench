#pragma once
// Reads one table file through the page cache.
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "qb/ingest/itch_reader.hpp"  // MappedFile
#include "qb/tickdb/table_file.hpp"

namespace qb {

struct ColumnInfo {
    std::string name;
};
struct BlockStats {
    std::int64_t min, max;
    std::uint32_t rows;
};

// Read-only and safe to use from many threads at once: the only thing that ever
// changes is a flag per block, "this checksum was already checked".
class Table {
public:
    explicit Table(const std::string& path) : path_(path), file_(path) {
        const std::size_t size = file_.size();
        FileTail tail;
        if (size < sizeof(kTableMagic) + sizeof tail) fail("too short");
        std::memcpy(&tail, file_.data() + size - sizeof tail, sizeof tail);
        const std::uint64_t footer_end = size - sizeof tail;
        if (tail.magic != kTableMagic) fail("not a table, or cut off");
        if (tail.footer_offset > footer_end || footer_end - tail.footer_offset != tail.footer_bytes)
            fail("footer is not where the tail says");
        const std::uint8_t* footer = file_.data() + tail.footer_offset;
        if (crc32c(footer, tail.footer_bytes) != tail.footer_crc) fail("footer is damaged");

        FooterHead head;
        if (tail.footer_bytes < sizeof head) fail("footer is too short");
        std::memcpy(&head, footer, sizeof head);
        const std::uint64_t cells = std::uint64_t{head.columns} * head.blocks;
        if (head.columns == 0 || head.columns > kMaxColumns ||
            head.blocks != head.rows / kBlockRows + (head.rows % kBlockRows != 0) ||
            tail.footer_bytes !=
                sizeof head + head.columns * kNameBytes + cells * sizeof(BlockEntry))
            fail("footer does not add up");
        rows_ = head.rows;
        blocks_ = head.blocks;
        const std::uint8_t* at = footer + sizeof head;
        for (std::uint32_t c = 0; c < head.columns; ++c, at += kNameBytes) {
            const char* name = reinterpret_cast<const char*>(at);
            columns_.push_back({std::string(name, strnlen(name, kNameBytes))});
        }
        entries_.resize(cells);
        if (cells > 0) std::memcpy(entries_.data(), at, cells * sizeof(BlockEntry));
        for (const BlockEntry& e : entries_)
            if (e.offset > tail.footer_offset || e.bytes > tail.footer_offset - e.offset)
                fail("a block lies outside the file");
        checked_ = std::make_unique<std::atomic<bool>[]>(cells);
    }

    std::uint64_t rows() const noexcept { return rows_; }
    std::size_t blocks() const noexcept { return blocks_; }
    const std::vector<ColumnInfo>& columns() const noexcept { return columns_; }
    int column(std::string_view name) const noexcept {  // -1 when there is none
        for (std::size_t i = 0; i < columns_.size(); ++i)
            if (columns_[i].name == name) return static_cast<int>(i);
        return -1;
    }
    BlockStats stats(int column, std::size_t block) const {
        const BlockEntry& e = entries_[cell(column, block)];
        return {e.min, e.max, rows_in(block)};
    }
    // How the block is stored, and how many bytes that takes.
    codec::Kind kind(int column, std::size_t block) const {
        const auto b = packed(column, block);
        return b.empty() ? codec::Kind::Plain : static_cast<codec::Kind>(b[0]);
    }
    std::uint32_t packed_bytes(int column, std::size_t block) const {
        return entries_[cell(column, block)].bytes;
    }

    // Returns the number of rows. `out` needs room for kBlockRows + kDecodeSlack.
    // Throws when the block is damaged.
    std::uint32_t decode(int column, std::size_t block, std::int64_t* out) const {
        const auto bytes = checked(column, block);
        const std::uint32_t rows = rows_in(block);
        bool good = false;
        switch (kind(column, block)) {
            case codec::Kind::OrderIds:
                good = columns_.size() > kTypeColumn &&
                       order_ids::decode_ids(bytes, rows, with_types(block), out);
                break;
            case codec::Kind::Aux:
                good = columns_.size() > kTypeColumn &&
                       order_ids::decode_aux(bytes, checked(kIdColumn, block), rows,
                                             with_types(block), out);
                break;
            default: good = codec::decode(bytes, rows, out);
        }
        if (!good) damaged(column, block);
        return rows;
    }
    const std::string& path() const noexcept { return path_; }
    std::uint64_t file_bytes() const noexcept { return file_.size(); }

private:
    std::span<const std::uint8_t> packed(int column, std::size_t block) const {
        const BlockEntry& e = entries_[cell(column, block)];
        return {file_.data() + e.offset, e.bytes};
    }
    // The bytes of a block, after its checksum was compared. That happens the
    // first time only: the file is never changed after it got its name.
    std::span<const std::uint8_t> checked(int column, std::size_t block) const {
        const std::size_t i = cell(column, block);
        const auto bytes = packed(column, block);
        if (!checked_[i].load(std::memory_order_relaxed)) {
            if (crc32c(bytes.data(), bytes.size()) != entries_[i].crc) damaged(column, block);
            checked_[i].store(true, std::memory_order_relaxed);
        }
        return bytes;
    }
    // Order ids are stored with the help of the event types, so those come first.
    order_ids::Scratch& with_types(std::size_t block) const {
        static thread_local order_ids::Scratch scratch;
        if (!codec::decode(checked(kTypeColumn, block), rows_in(block), scratch.type.data()))
            damaged(kTypeColumn, block);
        return scratch;
    }

    std::uint32_t rows_in(std::size_t block) const noexcept {
        return static_cast<std::uint32_t>(
            std::min<std::uint64_t>(rows_ - block * kBlockRows, kBlockRows));
    }
    std::size_t cell(int column, std::size_t block) const {
        const auto c = static_cast<std::size_t>(column);
        if (c >= columns_.size() || block >= blocks_) throw std::out_of_range("no such block");
        return block * columns_.size() + c;
    }
    [[noreturn]] void fail(const std::string& why) const {
        throw std::runtime_error(path_ + ": " + why);
    }
    [[noreturn]] void damaged(int column, std::size_t block) const {
        fail("column " + columns_[static_cast<std::size_t>(column)].name + ", block " +
             std::to_string(block) + " is damaged");
    }

    std::string path_;
    MappedFile file_;
    std::uint64_t rows_ = 0;
    std::size_t blocks_ = 0;
    std::vector<ColumnInfo> columns_;
    std::vector<BlockEntry> entries_;
    std::unique_ptr<std::atomic<bool>[]> checked_;
};

}  // namespace qb
