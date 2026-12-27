#pragma once
// After the close: turns the log into a day of the tick database, reads that day
// back, and compares it with the log event by event. Only a log that passed this
// may be deleted.
#include <map>
#include <string>
#include <vector>

#include "qb/recorder/wal_log.hpp"
#include "qb/tickdb/database.hpp"
#include "qb/tickdb/day_writer.hpp"

namespace qb {

// A System event of our own: messages are missing here. `qty` says how many.
inline constexpr char kHoleCode = 'G';

// Turns log records into (stock, Event), as if the day had come from a file: the
// first message has seq 0.
//
// A hole in the log needs care. The snapshot behind it says which orders rest in
// the books now, so we write the difference to the books we had: orders that are
// gone, orders that got smaller, new orders. They use the seq numbers of the
// missing messages and the time of the first message AFTER the hole. An earlier
// time would let a backtest see the future.
class LogToEvents {
public:
    // Books are only tracked when there is a hole somewhere, because it costs time.
    explicit LogToEvents(bool has_holes) : track_(has_holes), names_(65536) {}

    // on_event(const std::string& symbol, const Event&)
    template <class F>
    void record(const wal::Record& r, F&& on_event) {
        if (r.kind == wal::Kind::Message) {
            if (hole_)
                close_hole(r.len >= 11 ? le::itch::load_be48(r.data + 5) : last_ts_, on_event);
            ItchDecoder decoder(
                [&](le::SymbolId s, const Event& e) {
                    Event out = e;
                    out.seq = r.seq - 1;
                    last_ts_ = e.ts;
                    if (track_) follow(s, out);
                    on_event(name(s, r.seq), static_cast<const Event&>(out));
                },
                [&](le::SymbolId s, const std::string& ticker) { names_[s] = ticker; });
            decoder.message(r.data, r.len);
            bad_ += decoder.counts().bad;
            skipped_ += decoder.counts().skipped;
        } else if (r.kind == wal::Kind::Hole) {
            // Two in a row are one hole, and only the newer snapshot counts.
            if (!hole_) hole_first_ = wal::load<std::uint64_t>(r.data);
            hole_ = true;
            hole_next_ = r.seq;
            snapshot_.clear();
        } else if (r.kind == wal::Kind::State) {
            ItchDecoder decoder(
                [&](le::SymbolId s, const Event& e) { snapshot_.emplace_back(s, e); },
                [&](le::SymbolId s, const std::string& t) { names_[s] = t; });
            decoder.message(r.data, r.len);
            bad_ += decoder.counts().bad;
        }
    }
    template <class F>
    void finish(F&& on_event) {
        if (hole_) close_hole(last_ts_, on_event);
    }
    std::uint64_t bad() const noexcept { return bad_; }          // messages nobody can read
    std::uint64_t skipped() const noexcept { return skipped_; }  // kinds the database does not keep

private:
    struct Resting {
        le::SymbolId stock;
        Event order;  // as an Add with what is left of it
    };

    const std::string& name(le::SymbolId s, std::uint64_t seq) const {
        static const std::string market(kMarketSymbol);
        if (s == 0) return market;
        if (names_[s].empty())
            throw std::runtime_error("log: message " + std::to_string(seq) + " is about stock " +
                                     std::to_string(s) + ", which has no name");
        return names_[s];
    }
    void follow(le::SymbolId s, const Event& e) {
        const auto reduce = [&] {
            const auto it = resting_.find(e.order_id);
            if (it == resting_.end()) return;
            if (it->second.order.qty <= e.qty) resting_.erase(it);
            else it->second.order.qty -= e.qty;
        };
        switch (e.type) {
            case EventType::Add: resting_[e.order_id] = {s, e}; break;
            case EventType::Execute:
            case EventType::ExecuteAt:
            case EventType::Cancel: reduce(); break;
            case EventType::Delete: resting_.erase(e.order_id); break;
            case EventType::Replace:
                if (const auto it = resting_.find(e.order_id); it != resting_.end()) {
                    Resting now = it->second;
                    now.order.order_id = e.aux, now.order.qty = e.qty, now.order.price = e.price;
                    resting_.erase(it);
                    resting_[e.aux] = now;
                }
                break;
            case EventType::Action: state_[s] = e.code; break;
            default: break;
        }
    }
    template <class F>
    void close_hole(std::uint64_t ts, F&& on_event) {
        std::uint64_t seq = hole_first_ - 1;
        const auto emit = [&](le::SymbolId s, Event e) {
            // Every missing message changed at most one order, so this cannot
            // happen with LatencyEngine's feed. (A 'U' message changes two.)
            if (seq + 1 >= hole_next_)
                throw std::runtime_error("log: too many changes for the messages that are missing");
            e.seq = seq++;
            e.ts = ts;
            follow(s, e);
            on_event(name(s, hole_next_), static_cast<const Event&>(e));
        };
        Event note;
        note.type = EventType::System;
        note.code = kHoleCode;
        note.qty = hole_next_ - hole_first_;
        emit(0, note);
        // The first change gets the same number, in the table of its stock. Otherwise a
        // hole in which every message was a new order would have one number too few.
        seq = hole_first_ - 1;

        std::map<OrderId, const Event*> now;
        for (const auto& [s, e] : snapshot_)
            if (e.type == EventType::Add) now[e.order_id] = &e;
        const auto before = resting_;  // emit() changes the original
        for (const auto& [id, old] : before) {
            const auto it = now.find(id);
            const std::uint64_t left = it == now.end() ? 0 : it->second->qty;
            if (left == old.order.qty) continue;
            if (left > old.order.qty)  // ITCH orders never grow
                throw std::runtime_error("log: the snapshot does not fit the messages before it");
            Event e;
            e.order_id = id;
            e.type = left == 0 ? EventType::Delete : EventType::Cancel;
            e.qty = left == 0 ? 0 : old.order.qty - left;
            emit(old.stock, e);
        }
        // New orders are behind all that were there before, and the snapshot
        // lists them in queue order. So the queues come out right as well.
        for (const auto& [s, e] : snapshot_) {
            if (e.type == EventType::Add && !before.contains(e.order_id)) emit(s, e);
            if (e.type == EventType::Action && state_[s] != e.code) emit(s, e);
        }
        snapshot_.clear();
        hole_ = false;
    }

    bool track_, hole_ = false;
    std::vector<std::string> names_;  // by stock number
    std::map<OrderId, Resting> resting_;
    std::map<le::SymbolId, char> state_;
    std::uint64_t hole_first_ = 0, hole_next_ = 0;
    std::vector<std::pair<le::SymbolId, Event>> snapshot_;
    std::uint64_t last_ts_ = 0, bad_ = 0, skipped_ = 0;
};

struct EndOfDay {
    LogExtent log;
    DayReport day;
    std::uint64_t messages = 0;  // in the log
    std::uint64_t events = 0;    // in the database, all compared with the log
    std::uint64_t bad = 0, skipped = 0;
    // Nothing would be lost if the log went away now.
    bool may_delete() const noexcept { return log.at.ended && bad == 0; }
};

namespace detail {
// Runs the whole log through LogToEvents. Refuses a damaged one.
template <class F>
void events_of_log(const std::string& folder, EndOfDay& r, F&& on_event) {
    LogToEvents convert(read_log(folder).holes != 0);
    r.messages = 0;
    r.log = read_log(folder, [&](const wal::Record& rec) {
        r.messages += rec.kind == wal::Kind::Message;
        convert.record(rec, on_event);
    });
    if (r.log.damaged()) throw std::runtime_error("log: damaged, repair it first: " + folder);
    convert.finish(on_event);
    r.bad = convert.bad();
    r.skipped = convert.skipped();
}
}  // namespace detail

// Reads the day back from the database and compares it with the log, event by
// event. Throws at the first difference.
inline void verify_day(const std::string& folder, const std::string& db, const std::string& day,
                       EndOfDay& r) {
    const Database database(db);
    std::map<std::string, TableCursor, std::less<>> cursors;
    for (const std::string& s : database.symbols(day))
        cursors.try_emplace(s, database.table(day, s, "events"));
    cursors.try_emplace(std::string(kMarketSymbol), database.table(day, kMarketSymbol, "events"));
    r.events = 0;
    detail::events_of_log(folder, r, [&](const std::string& symbol, const Event& e) {
        const auto c = cursors.find(symbol);
        if (c == cursors.end() || c->second.done() ||
            event_at(c->second.columns(), c->second.row()) != e)
            throw std::runtime_error("the database differs from the log at message " +
                                     std::to_string(e.seq + 1) + ", stock " + symbol);
        c->second.next();
        ++r.events;
    });
    for (const auto& [symbol, c] : cursors)
        if (!c.done())
            throw std::runtime_error("the database has more events than the log: " + symbol);
}

// Repairs the log if the recorder died, writes the day, and verifies it.
inline EndOfDay end_day(const std::string& folder, const std::string& db, const std::string& day,
                        WriterOptions options = {}) {
    const LogLock lock(folder);
    (void)cut_damage(folder, read_log(folder));
    EndOfDay r;
    DayWriter writer(db, day, options);
    detail::events_of_log(
        folder, r, [&](const std::string& symbol, const Event& e) { writer.append(symbol, e); });
    if (r.messages == 0 && r.log.holes == 0)
        throw std::runtime_error("log: no messages in " + folder +
                                 " (each run of the exchange has a folder of its own)");
    r.day = writer.finish();
    verify_day(folder, db, day, r);
    return r;
}

// Checks the day against the log once more, and only then deletes the log.
inline void delete_log(const std::string& folder, const std::string& db, const std::string& day) {
    const LogLock lock(folder);
    EndOfDay r;
    verify_day(folder, db, day, r);
    if (!r.may_delete())
        throw std::runtime_error("the log stays: " +
                                 std::string(!r.log.at.ended
                                                 ? "the exchange has not closed yet"
                                                 : "some of its messages are not in the database"));
    std::filesystem::remove_all(folder);
    sync_folder(parent_folder(folder));
}

}  // namespace qb
