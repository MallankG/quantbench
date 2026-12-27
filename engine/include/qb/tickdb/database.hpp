#pragma once
// Finds the tables of every day and stock below one folder.
#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "qb/tickdb/day_writer.hpp"  // valid_day, valid_symbol
#include "qb/tickdb/table.hpp"

namespace qb {

// Reads one table row by row and decodes a block at a time. Holds 512 KB per column.
class TableCursor {
public:
    explicit TableCursor(const Table& table) : table_(&table), values_(table.columns().size()) {
        for (auto& v : values_) {
            v.resize(kBlockRows + kDecodeSlack);
            columns_.push_back(v.data());
        }
        load();
    }
    bool done() const noexcept { return row_ == rows_; }
    const std::int64_t* const* columns() const noexcept { return columns_.data(); }
    std::size_t row() const noexcept { return row_; }  // the place in columns()
    void next() {
        if (++row_ == rows_) load();
    }

private:
    void load() {
        row_ = rows_ = 0;
        if (block_ == table_->blocks()) return;
        for (std::size_t c = 0; c < values_.size(); ++c)
            rows_ = table_->decode(static_cast<int>(c), block_, values_[c].data());
        ++block_;
    }
    const Table* table_;
    std::vector<std::vector<std::int64_t>> values_;
    std::vector<const std::int64_t*> columns_;
    std::size_t block_ = 0, row_ = 0, rows_ = 0;
};

// Opens everything at once, so it needs no locks later and shows the database
// as it was at that moment. Make a new one to see days written since.
class Database {
public:
    explicit Database(std::string root) : root_(std::move(root)) {
        namespace fs = std::filesystem;
        if (!fs::is_directory(root_)) throw std::runtime_error("no database at " + root_);
        for (const auto& entry : fs::directory_iterator(root_)) {
            const std::string day = entry.path().filename().string();
            if (entry.is_directory() && valid_day(day)) open_day(day);
        }
    }

    std::vector<std::string> days() const {
        std::vector<std::string> out;
        for (const auto& [day, symbols] : days_) out.push_back(day);
        return out;
    }
    // Stocks only: the system events of kMarketSymbol are there, but not listed.
    std::vector<std::string> symbols(std::string_view day) const {
        std::vector<std::string> out;
        for (const auto& [symbol, tables] : find_day(day))
            if (symbol != kMarketSymbol) out.push_back(symbol);
        return out;
    }
    const Table& table(std::string_view day, std::string_view symbol, std::string_view name) const {
        const Day& d = find_day(day);
        const auto s = d.find(symbol);
        if (s == d.end())
            throw std::invalid_argument("no symbol " + std::string(symbol) + " on " +
                                        std::string(day));
        for (std::size_t i = 0; i < kTables.size(); ++i)
            if (kTables[i] == name) {
                const Slot& slot = s->second[i];
                if (!slot.table) throw std::runtime_error(slot.error);
                return *slot.table;
            }
        throw std::invalid_argument("no table " + std::string(name) +
                                    "; there are events, quotes and trades");
    }

    // f(const Event&) for every event, in order.
    template <class F>
    void scan_events(std::string_view day, std::string_view symbol, F&& f) const {
        for (TableCursor c(table(day, symbol, "events")); !c.done(); c.next())
            f(static_cast<const Event&>(event_at(c.columns(), c.row())));
    }

private:
    static constexpr std::array<std::string_view, 3> kTables{"events", "quotes", "trades"};
    struct Slot {
        std::unique_ptr<Table> table;
        std::string error;  // why there is no table: one damaged file must not hide the rest
    };
    using Day = std::map<std::string, std::array<Slot, 3>, std::less<>>;

    const Day& find_day(std::string_view day) const {
        const auto d = days_.find(day);
        if (d == days_.end()) throw std::invalid_argument("no day " + std::string(day));
        return d->second;
    }

    // A writer may swap the folder while we open its files. Then some come from
    // the old day and some from the new one, so look at the folder's identity
    // before and after, and start again when it changed.
    void open_day(const std::string& day) {
        const std::string folder = root_ + "/" + day;
        const auto identity = [&] {
            struct stat st {};
            if (::stat(folder.c_str(), &st) != 0) throw_errno("cannot open " + folder);
            return st.st_ino;
        };
        for (;;) {
            const auto before = identity();
            std::error_code gone;
            Day opened;
            for (std::filesystem::directory_iterator it(folder, gone), end; !gone && it != end;
                 it.increment(gone)) {
                const std::string symbol = it->path().filename().string();
                if (!valid_symbol(symbol)) continue;
                for (std::size_t i = 0; i < kTables.size(); ++i) {
                    Slot& slot = opened[symbol][i];
                    try {
                        slot.table = std::make_unique<Table>(folder + "/" + symbol + "/" +
                                                             std::string(kTables[i]) + ".qbt");
                    } catch (const std::exception& e) {
                        slot.error = e.what();
                    }
                }
            }
            if (identity() != before) continue;
            if (gone) throw std::filesystem::filesystem_error("cannot read", folder, gone);
            days_.emplace(day, std::move(opened));
            return;
        }
    }

    std::string root_;
    std::map<std::string, Day, std::less<>> days_;
};

}  // namespace qb
