// The end of the day: log to database, and when a log may be deleted.
#include <gtest/gtest.h>

#include <set>

#include "qb/recorder/end_of_day.hpp"
#include "recorder_rig.hpp"

namespace {
using namespace qb;
const auto kSession = rig::session_name("0000000001");
const std::string kDay = "2025-12-26";

void write_log(const std::string& folder, const rig::Truth& t, std::uint64_t n, bool end = true) {
    LogWriter w(folder, kSession, 100'000);
    while (w.next() <= n) w.message(t[w.next()].data(), t[w.next()].size());
    if (end) w.end();
    w.sync();
}
// All orders of a stock, best price first, in queue order.
std::vector<std::tuple<Side, Price, OrderId, le::Qty>> orders(const BookBuilder& b) {
    std::vector<std::tuple<Side, Price, OrderId, le::Qty>> out;
    const auto& pool = b.market().pool();
    for (const Side side : {Side::Buy, Side::Sell})
        b.book()->side(side).for_each([&](std::int32_t key, const le::Level& l) {
            for (le::OrderIdx i = l.head; i != le::kNil; i = pool[i].next)
                out.emplace_back(side, le::key_to_price(side, key), pool[i].id, pool[i].qty);
            return true;
        });
    return out;
}

// The database must be the same as if the day had come from a file.
TEST(RecorderDay, SameAsTheFile) {
    const rig::TempFolder tmp("day");
    const rig::Truth truth(1, 3);
    write_log(tmp / "log", truth, truth.count());
    const EndOfDay r = end_day(tmp / "log", tmp / "db", kDay);
    EXPECT_EQ(r.messages, truth.count());
    EXPECT_EQ(r.day.symbols, 3U);
    EXPECT_TRUE(r.day.clean);
    EXPECT_TRUE(r.may_delete());
    const Database db(tmp / "db");
    std::uint64_t events = 0;
    for (const char* name : {"ACME", "BOLT", "CRUX"}) {
        const auto want = events_of(truth.bytes().data(), truth.bytes().size(), name);
        std::vector<Event> got;
        db.scan_events(kDay, name, [&](const Event& e) { got.push_back(e); });
        ASSERT_EQ(got.size(), want.size());
        for (std::size_t i = 0; i < got.size(); ++i) ASSERT_EQ(got[i], want[i]) << name << i;
        events += got.size();
    }
    EXPECT_GT(events, 5000U);
    db.scan_events(kDay, kMarketSymbol, [&](const Event&) { ++events; });
    EXPECT_EQ(r.events, events);
}
TEST(RecorderDay, RepairsATornLogFirst) {
    const rig::TempFolder tmp("torn");
    const rig::Truth truth(2, 1);
    write_log(tmp / "log", truth, 2000, false);
    const auto last = read_log(tmp / "log").files.back();
    std::filesystem::resize_file(last, std::filesystem::file_size(last) - 5);
    const EndOfDay r = end_day(tmp / "log", tmp / "db", kDay);
    EXPECT_EQ(r.messages, 1999U);
    EXPECT_FALSE(r.may_delete());  // the exchange never said that it closed
}
TEST(RecorderDay, VerifyFindsAnyDifference) {
    const rig::TempFolder tmp("verify");
    const rig::Truth truth(3, 1);
    write_log(tmp / "log", truth, truth.count());
    EndOfDay r = end_day(tmp / "log", tmp / "db", kDay);
    EXPECT_NO_THROW(verify_day(tmp / "log", tmp / "db", kDay, r));
    // One message less, one more, and one with another time.
    write_log(tmp / "less", truth, truth.count() - 1);
    EXPECT_THROW(verify_day(tmp / "less", tmp / "db", kDay, r), std::runtime_error);
    (void)end_day(tmp / "less", tmp / "db2", kDay);
    EXPECT_THROW(verify_day(tmp / "log", tmp / "db2", kDay, r), std::runtime_error);
    {
        LogWriter w(tmp / "other", kSession);
        while (w.next() <= truth.count()) {
            std::vector<std::uint8_t> m(truth[w.next()].begin(), truth[w.next()].end());
            if (w.next() == 3000) m[10] ^= 1;
            w.message(m.data(), m.size());
        }
        w.sync();
    }
    EXPECT_THROW(verify_day(tmp / "other", tmp / "db", kDay, r), std::runtime_error);
}
TEST(RecorderDay, DeletesOnlyWhatIsSafe) {
    const rig::TempFolder tmp("delete");
    const rig::Truth truth(4, 1);
    const std::string open = tmp / "open", good = tmp / "good", bad = tmp / "bad", db = tmp / "db";
    // The exchange is not done yet.
    write_log(open, truth, 1000, false);
    (void)end_day(open, db, kDay);
    EXPECT_THROW(delete_log(open, db, kDay), std::runtime_error);
    // The database holds another day.
    write_log(good, truth, truth.count());
    EXPECT_THROW(delete_log(good, db, kDay), std::runtime_error);
    EXPECT_THROW(delete_log(good, db, "2025-12-27"), std::invalid_argument);
    // A message that nobody can read is in the log only.
    {
        LogWriter w(bad, kSession);
        w.message(truth[1].data(), truth[1].size());
        w.message(reinterpret_cast<const std::uint8_t*>("?!"), 2);
        w.end();
        w.sync();
    }
    EXPECT_EQ(end_day(bad, tmp / "db3", kDay).bad, 1U);
    EXPECT_THROW(delete_log(bad, tmp / "db3", kDay), std::runtime_error);
    // Somebody is still writing.
    (void)end_day(good, db, kDay);
    {
        const LogLock busy(good);
        EXPECT_THROW(delete_log(good, db, kDay), std::system_error);
    }
    for (const auto& f : {open, good, bad}) EXPECT_FALSE(read_log(f).files.empty()) << f;
    delete_log(good + "/", db, kDay);
    EXPECT_FALSE(std::filesystem::exists(good));
}

// Messages 2,000 to 8,000 are gone. After the hole, the books from the database
// must be the real ones again, down to the place of every order in its queue.
void check_hole(const std::string& name, std::uint64_t from, std::uint64_t to) {
    const rig::TempFolder tmp(name);
    const rig::Truth truth(9, 2);
    const std::string folder = rig::record_with_a_hole(truth, tmp / "log", from, to);
    const EndOfDay r = end_day(folder, tmp / "db", kDay);
    EXPECT_TRUE(r.day.clean);
    const std::uint64_t missing = r.log.missing;
    const std::uint64_t after = from + missing - 1;  // seq of the first event behind it

    const Database db(tmp / "db");
    std::vector<Event> notes;
    db.scan_events(kDay, kMarketSymbol, [&](const Event& e) {
        if (e.code == kHoleCode) notes.push_back(e);
    });
    ASSERT_EQ(notes.size(), 1U);
    EXPECT_EQ(notes[0].qty, missing);
    EXPECT_EQ(notes[0].seq, from - 1);
    // Nothing from the snapshot may carry a time at which it was not known yet.
    EXPECT_EQ(notes[0].ts, le::itch::load_be48(truth[after + 1].data() + 5));

    std::set<std::uint64_t> seqs;
    for (const std::string& symbol : db.symbols(kDay)) {
        BookBuilder real(1U << 16), mine(1U << 16);
        const auto raw = events_of(truth.bytes().data(), truth.bytes().size(), symbol);
        std::size_t next_raw = 0, compared = 0;
        const auto compare_before = [&](std::uint64_t seq) {
            while (next_raw < raw.size() && raw[next_raw].seq < seq) real.apply(raw[next_raw++]);
            if (seq < after) return;
            ASSERT_EQ(orders(real), orders(mine)) << symbol << " before " << seq;
            ASSERT_EQ(real.trading(), mine.trading());
            ++compared;
        };
        db.scan_events(kDay, symbol, [&](const Event& e) {
            compare_before(e.seq);
            EXPECT_TRUE(seqs.insert(e.seq).second);
            if (e.seq >= from - 1 && e.seq < after) {
                EXPECT_EQ(e.ts, notes[0].ts);
            }
            mine.apply(e);
        });
        compare_before(truth.count());
        EXPECT_TRUE(mine.clean());
        EXPECT_GT(compared, 50U);
    }
    EXPECT_NO_THROW(delete_log(folder, tmp / "db", kDay));
}

// A log written by hand: names, holes, snapshots and messages in any order.
class HandMade {
public:
    explicit HandMade(const std::string& folder) : folder_(folder) {
        const auto h = wal::segment_header(kSession, 1);
        bytes_.assign(h.begin(), h.end());
    }
    using Bytes = std::vector<std::uint8_t>;
    static Bytes name(std::uint64_t ts) {
        Bytes m(le::itch::kMaxMessage);
        m.resize(le::itch::encode_directory(m.data(), 1, "ACME    ", ts));
        return m;
    }
    static Bytes add(OrderId id, std::uint64_t ts) {
        Bytes m(le::itch::kMaxMessage);
        m.resize(le::itch::encode_add(m.data(), 1, id, Side::Buy, 100, "ACME    ", 10'000, ts));
        return m;
    }
    void message(const Bytes& m) {
        wal::append_record(bytes_, wal::Kind::Message, next_++, m.data(), m.size());
    }
    void hole(std::uint64_t missing, const std::vector<Bytes>& snapshot) {
        wal::append_hole(bytes_, next_, next_ + missing, snapshot.size());
        next_ += missing;
        for (const Bytes& m : snapshot)
            wal::append_record(bytes_, wal::Kind::State, next_, m.data(), m.size());
    }
    void close() {
        wal::append_record(bytes_, wal::Kind::End, next_, nullptr, 0);
        std::filesystem::create_directories(folder_);
        const Fd f = Fd::open(folder_ + "/" + wal::segment_name(1), O_WRONLY | O_CREAT);
        write_all(f, bytes_);
    }

private:
    std::string folder_;
    std::uint64_t next_ = 1;
    Bytes bytes_;
};
std::vector<Event> stored(const std::string& db, std::string_view symbol) {
    std::vector<Event> out;
    Database(db).scan_events(kDay, symbol, [&](const Event& e) { out.push_back(e); });
    return out;
}
// Each of the missing messages was a new order, so the hole has as many changes as
// messages, and the note about it needs a place too.
TEST(RecorderDay, AHoleFullOfNewOrders) {
    const rig::TempFolder tmp("fullhole");
    HandMade log(tmp / "log");
    log.message(HandMade::name(5));
    log.hole(2, {HandMade::name(5), HandMade::add(1, 6), HandMade::add(2, 7)});
    log.message(HandMade::add(3, 9));
    log.close();
    const EndOfDay r = end_day(tmp / "log", tmp / "db", kDay);
    EXPECT_EQ(r.log.missing, 2U);
    EXPECT_TRUE(r.may_delete());
    const auto notes = stored(tmp / "db", kMarketSymbol), acme = stored(tmp / "db", "ACME");
    ASSERT_EQ(notes.size(), 1U);
    EXPECT_EQ(notes[0].qty, 2U);
    ASSERT_EQ(acme.size(), 3U);
    for (std::uint64_t i = 0; i < 3; ++i) {
        EXPECT_EQ(acme[i].order_id, i + 1);
        EXPECT_EQ(acme[i].seq, i + 1);
        EXPECT_EQ(acme[i].ts, 9U);
    }
}
// No message came between two holes. What the first snapshot says was not known
// before the message behind the second one.
TEST(RecorderDay, TwoHolesInARowAreOne) {
    const rig::TempFolder tmp("twoholes");
    HandMade log(tmp / "log");
    log.message(HandMade::name(5));
    log.message(HandMade::add(1, 6));
    log.hole(5, {HandMade::name(5), HandMade::add(1, 6), HandMade::add(2, 7)});
    log.hole(5, {HandMade::name(5), HandMade::add(2, 7), HandMade::add(3, 8)});
    log.message(HandMade::add(4, 20));
    log.close();
    (void)end_day(tmp / "log", tmp / "db", kDay);
    const auto notes = stored(tmp / "db", kMarketSymbol), acme = stored(tmp / "db", "ACME");
    std::uint64_t missing = 0;
    for (const Event& e : notes) {
        missing += e.qty;
        EXPECT_EQ(e.ts, 20U);
    }
    EXPECT_EQ(missing, 10U);
    for (std::size_t i = 1; i < acme.size(); ++i) EXPECT_EQ(acme[i].ts, 20U) << i;
    BookBuilder book(16);
    for (const Event& e : acme) book.apply(e);
    EXPECT_TRUE(book.clean());
    EXPECT_EQ(book.bbo().bid_qty, 300U);  // orders 2, 3 and 4
}
TEST(RecorderDay, HoleInTheMiddle) { check_hole("hole", 2000, 8000); }
TEST(RecorderDay, HoleAtTheStart) { check_hole("start", 1, 6000); }
}  // namespace
