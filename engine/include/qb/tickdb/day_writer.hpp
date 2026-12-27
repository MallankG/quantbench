#pragma once
// Writes one day: every stock's events, quotes and trades.
#include <linux/fs.h>
#include <sys/syscall.h>

#include <filesystem>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>

#include "qb/ingest/book_builder.hpp"
#include "qb/tickdb/table_file.hpp"

namespace qb {

struct WriterOptions {
    // The most orders one stock may have resting at the same time. The book
    // reserves 64 bytes for each of them.
    std::uint32_t max_orders = 1U << 19;
};
struct DayReport {
    std::uint64_t events = 0, quotes = 0, trades = 0;
    std::uint64_t bytes = 0;    // on disk, all tables together
    std::size_t symbols = 0;    // stocks, without the _MARKET folder
    bool clean = true;          // false: some event did not fit its book, so do not
                                // trust the quotes (the events are still complete)
};

inline bool valid_day(std::string_view d) noexcept {
    if (d.size() != 10) return false;
    for (std::size_t i = 0; i < 10; ++i)
        if (i == 4 || i == 7 ? d[i] != '-' : d[i] < '0' || d[i] > '9') return false;
    return true;
}
// Tickers become folder names, so nothing that could walk out of the database.
inline bool valid_symbol(std::string_view s) noexcept {
    if (s.empty() || s.size() > 16 || s[0] == '.') return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return c > ' ' && c < 127 && c != '/'; });
}

// The day is built in a hidden folder and gets its name in one step at the end,
// so a reader sees the whole old day or the whole new one, never a mix.
class DayWriter {
public:
    DayWriter(std::string root, std::string day, WriterOptions options = {})
        : root_(std::move(root)), day_(std::move(day)), options_(options) {
        if (!valid_day(day_)) throw std::invalid_argument("a day looks like 2025-12-08: " + day_);
        std::filesystem::create_directories(root_);
        // One writer per day. The kernel lets go of the lock when we die, so a
        // crash never leaves a day locked.
        lock_ = Fd::open(root_ + "/." + day_ + ".lock", O_RDWR | O_CREAT);
        if (::flock(lock_.get(), LOCK_EX | LOCK_NB) != 0)
            throw std::runtime_error("another program is writing " + day_);
        work_ = root_ + "/." + day_ + ".tmp";
        std::filesystem::remove_all(work_);  // left behind by a writer that died
        std::filesystem::create_directory(work_);
    }
    DayWriter(const DayWriter&) = delete;
    DayWriter& operator=(const DayWriter&) = delete;
    ~DayWriter() {
        if (finished_) return;
        std::error_code ignored;
        std::filesystem::remove_all(work_, ignored);
    }

    // In seq order for each stock. Writes blocks to disk as they fill up.
    void append(std::string_view symbol, const Event& e) {
        Stock& s = stock(symbol);
        if (e.seq < s.next_seq) throw std::invalid_argument("events must come in seq order");
        s.next_seq = e.seq + 1;
        s.events.append(to_row(e));
        if (!s.book) return;
        s.book->apply(e, [&](const Quote& q) { s.quotes.append(to_row(q)); },
                      [&](const Trade& t) { s.trades.append(to_row(t)); });
    }

    DayReport finish() {
        if (finished_) throw std::logic_error("finish() was already called");
        DayReport report;
        for (auto& [name, s] : stocks_) {
            for (TableWriter* t : {&s->events, &s->quotes, &s->trades}) {
                t->finish();
                report.bytes += t->bytes();
            }
            report.events += s->events.rows();
            report.quotes += s->quotes.rows();
            report.trades += s->trades.rows();
            report.symbols += name != kMarketSymbol;
            report.clean &= !s->book || s->book->clean();
            sync_folder(work_ + "/" + name);
        }
        sync_folder(work_);
        publish();
        finished_ = true;
        return report;
    }

private:
    struct Stock {
        Stock(const std::string& folder, bool has_book, std::uint32_t max_orders)
            : events(folder + "/events.qbt", kEventColumns),
              quotes(folder + "/quotes.qbt", kQuoteColumns),
              trades(folder + "/trades.qbt", kTradeColumns),
              book(has_book ? std::make_unique<BookBuilder>(max_orders) : nullptr) {}
        TableWriter events, quotes, trades;
        std::unique_ptr<BookBuilder> book;
        std::uint64_t next_seq = 0;
    };

    Stock& stock(std::string_view symbol) {
        if (auto it = stocks_.find(symbol); it != stocks_.end()) return *it->second;
        if (!valid_symbol(symbol))
            throw std::invalid_argument("not a usable symbol: " + std::string(symbol));
        const std::string name(symbol), folder = work_ + "/" + name;
        std::filesystem::create_directory(folder);
        return *stocks_
                    .emplace(name, std::make_unique<Stock>(folder, name != kMarketSymbol,
                                                           options_.max_orders))
                    .first->second;
    }

    void publish() {
        const std::string target = root_ + "/" + day_;
        const auto rename = [&](unsigned flags) {
            return ::syscall(SYS_renameat2, AT_FDCWD, work_.c_str(), AT_FDCWD, target.c_str(),
                             flags);
        };
        // A folder cannot be renamed over a full one, so an existing day is
        // swapped with the new one in a single step and deleted after that.
        const bool replace = std::filesystem::exists(target);
        if (rename(replace ? RENAME_EXCHANGE : RENAME_NOREPLACE) != 0)
            throw_errno("cannot give " + target + " its name");
        sync_folder(root_);
        if (replace) std::filesystem::remove_all(work_);
    }

    std::string root_, day_, work_;
    WriterOptions options_;
    Fd lock_;
    std::map<std::string, std::unique_ptr<Stock>, std::less<>> stocks_;
    bool finished_ = false;
};

}  // namespace qb
