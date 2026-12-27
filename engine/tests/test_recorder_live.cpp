// The recorder on real sockets: lost packets, a full queue, a full disk, a late
// start, and kill -9 at random moments.
#include <gtest/gtest.h>
#include <sys/resource.h>

#include "recorder_rig.hpp"

namespace {
using namespace qb;
using rig::until;
using rig::until_over;

void expect_whole_day(const std::string& folder, const rig::Truth& truth) {
    const auto c = rig::compare(folder, truth);
    EXPECT_EQ(c.messages, truth.count());
    EXPECT_EQ(c.wrong, 0U);
    EXPECT_EQ(c.log.holes, 0U);
    EXPECT_TRUE(c.log.at.ended);
    EXPECT_FALSE(c.log.damaged());
}

TEST(RecorderLive, RecordsTheWholeDay) {
    const rig::TempFolder tmp("whole");
    const rig::Truth truth(1, 2);
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    Recorder<> r(rig::config_for(at, tmp / "log"));
    ASSERT_TRUE(until_over(r, feed));
    r.finish();
    EXPECT_EQ(r.outcome(), RecorderOutcome::SessionOver);
    EXPECT_EQ(r.durable(), truth.count() + 1);
    EXPECT_EQ(r.stats().malformed + r.stats().dropped, 0U);
    expect_whole_day(r.folder(), truth);
}
TEST(RecorderLive, RepairsWhatBothFeedsLost) {
    const rig::TempFolder tmp("loss");
    const rig::Truth truth(2, 2);
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    std::mt19937_64 rng(1);
    std::uint64_t lost = 0;
    bool a = false;
    feed.lose = [&](char f, std::uint64_t) {
        const bool gone = rng() % 5 == 0;
        if (f == 'a') a = gone;
        else lost += a && gone;
        return gone;
    };
    Recorder<> r(rig::config_for(at, tmp / "log"));
    ASSERT_TRUE(until_over(r, feed));
    r.finish();
    EXPECT_GT(lost, 20U);
    EXPECT_GT(feed.requests, 0U);
    expect_whole_day(r.folder(), truth);
}
TEST(RecorderLive, StartsLateAndFetchesTheMorning) {
    const rig::TempFolder tmp("late");
    const rig::Truth truth(3, 2);
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    feed.send(truth.count() * 3 / 4);
    Recorder<> r(rig::config_for(at, tmp / "log"));
    ASSERT_TRUE(until_over(r, feed));
    r.finish();
    expect_whole_day(r.folder(), truth);
}
// Broken packets have no effect, and do not even choose the session.
TEST(RecorderLive, IgnoresBrokenPackets) {
    const rig::TempFolder tmp("broken");
    const rig::Truth truth(4, 1);
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    Recorder<> r(rig::config_for(at, tmp / "log"));
    const auto wire = le::net::udp_sender(at.a);
    std::uint8_t p[200] = {};
    const auto forge = [&](std::uint64_t seq, std::uint16_t count, std::uint16_t len,
                           std::size_t n) {
        le::net::write_mold_header(p, {rig::session_name("0000000001"), seq, count});
        le::itch::store_be(p + 20, len);
        le::net::udp_send(wire, p, n);
    };
    const auto all = [&] {
        forge(1, 1, 60, 82);  // longer than any ITCH message
        forge(1, 1, 30, 40);  // shorter than it says
        forge(1, 1, 10, 40);  // longer than it says
        forge(1, 9, 10, 32);  // fewer messages than it says
        forge(0, 1, 10, 32);  // there is no message 0
        le::net::udp_send(wire, p, 7);
    };
    all();
    ASSERT_TRUE(until([&] { return r.stats().malformed == 6; }, [&] { r.poll(); }));
    EXPECT_EQ(r.resumed_at(), 0U);  // no log yet
    feed.send(500);
    all();
    ASSERT_TRUE(until_over(r, feed));
    r.finish();
    EXPECT_EQ(r.stats().malformed, 12U);
    expect_whole_day(r.folder(), truth);
}

// The session's name becomes the name of a folder, and anybody can send a packet.
TEST(RecorderLive, ASessionCannotLeaveTheLogFolder) {
    const rig::TempFolder tmp("escape");
    const rig::Truth truth(4, 1);
    const rig::Addresses at;
    Recorder<> r(rig::config_for(at, tmp / "log"));
    const auto wire = le::net::udp_sender(at.a);
    std::uint64_t sent = 0;
    for (const char* name : {"../outside", "/../../../", "..\0\0\0\0\0\0\0\0", "a/b/c/d/e/", ".........."}) {
        std::uint8_t p[le::net::kMoldHeader];
        le::net::write_mold_header(p, {rig::session_name(name), 1, 0});
        le::net::udp_send(wire, p, sizeof p);
        ++sent;
    }
    ASSERT_TRUE(until([&] { return r.stats().packets == sent; }, [&] { r.poll(); }));
    EXPECT_EQ(r.stats().malformed, sent);
    EXPECT_TRUE(r.folder().empty());
    EXPECT_FALSE(std::filesystem::exists(tmp / "outside"));
    rig::FeedServer feed(truth, at);
    ASSERT_TRUE(until_over(r, feed));
    r.finish();
    expect_whole_day(r.folder(), truth);
}
// Somebody moved a log into another one's place. That is an outcome with a reason,
// like a disk error, and not the end of the program.
TEST(RecorderLive, TheWrongLogIsReported) {
    const rig::TempFolder tmp("wronglog");
    const rig::Truth truth(4, 1);
    {
        LogWriter w(tmp / "log/0000000001", rig::session_name("0000000002"));
        w.message(truth[1].data(), truth[1].size());
        w.sync();
    }
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    Recorder<> r(rig::config_for(at, tmp / "log"));
    ASSERT_TRUE(until_over(r, feed));
    EXPECT_EQ(r.outcome(), RecorderOutcome::DiskError);
    EXPECT_NE(r.error().find("another run"), std::string::npos) << r.error();
}

// A queue of 64 messages and a flush for every message: the writer cannot keep
// up. The receive thread must not wait for it, must count, and must repair.
TEST(RecorderLive, FullQueueIsCountedAndRepaired) {
    const rig::TempFolder tmp("queue");
    const rig::Truth truth(5, 1);
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    auto cfg = rig::config_for(at, tmp / "log");
    cfg.sync_messages = 1;
    Recorder<64> r(cfg);
    ASSERT_TRUE(until_over(r, feed, 500));
    r.finish();
    EXPECT_GT(r.stats().queue_full, 0U);
    EXPECT_GT(r.stats().dropped, 0U);
    EXPECT_GT(feed.requests, 0U);
    expect_whole_day(r.folder(), truth);
}

// The disk refuses to write any more. The recorder must say so, must not report
// anything as logged that is not, and the next one must go on where it stopped.
TEST(RecorderLive, DiskErrorThenGoesOn) {
    const rig::TempFolder tmp("disk");
    const rig::Truth truth(6, 1);
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    const auto cfg = rig::config_for(at, tmp / "log");
    signal(SIGXFSZ, SIG_IGN);  // then write() fails with EFBIG instead
    rlimit old{};
    getrlimit(RLIMIT_FSIZE, &old);
    rlimit tight = old;
    tight.rlim_cur = 100'001;
    std::uint64_t said = 0;
    std::string folder;
    {
        Recorder<> r(cfg);
        feed.send(500);
        ASSERT_TRUE(until([&] { return r.durable() == 501; }, [&] { r.poll(); }));
        setrlimit(RLIMIT_FSIZE, &tight);
        ASSERT_TRUE(until_over(r, feed));
        r.finish();
        EXPECT_EQ(r.outcome(), RecorderOutcome::DiskError);
        EXPECT_NE(r.error().find("File too large"), std::string::npos) << r.error();
        said = r.durable();
        folder = r.folder();
    }
    const auto c = rig::compare(folder, truth);
    EXPECT_GE(said, 501U);
    EXPECT_GE(c.log.at.next, said);
    EXPECT_LT(c.log.at.next, truth.count());
    EXPECT_EQ(c.wrong, 0U);
    {
        Recorder<> still_full(cfg);
        ASSERT_TRUE(until_over(still_full, feed));
        still_full.finish();
        EXPECT_EQ(still_full.outcome(), RecorderOutcome::DiskError);
    }
    setrlimit(RLIMIT_FSIZE, &old);
    Recorder<> r(cfg);
    ASSERT_TRUE(until_over(r, feed));
    r.finish();
    EXPECT_GE(r.resumed_at(), said);
    expect_whole_day(folder, truth);
}

TEST(RecorderLive, TellsWhenTheEndNeverArrives) {
    const rig::TempFolder tmp("incomplete");
    const rig::Truth truth(7, 1);
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    auto cfg = rig::config_for(at, tmp / "log");
    cfg.give_up_ns = 20'000'000;
    Recorder<> r(cfg);
    feed.send(truth.count() - 100);
    ASSERT_TRUE(until([&] { return r.expected() == truth.count() - 99; }, [&] { r.poll(); }));
    feed.lose = [](char, std::uint64_t) { return true; };
    feed.send(100);  // the exchange loses these and then dies
    feed.answering = false;
    feed.lose = [](char, std::uint64_t) { return false; };
    ASSERT_TRUE(until_over(r, feed));
    r.finish();
    EXPECT_EQ(r.outcome(), RecorderOutcome::Incomplete);
    EXPECT_EQ(r.end_at(), truth.count() + 1);
    const auto c = rig::compare(r.folder(), truth);
    EXPECT_EQ(c.messages, truth.count() - 100);
    EXPECT_FALSE(c.log.at.ended);
}
// The exchange was restarted: the old log stays as it is, the new run gets its own.
TEST(RecorderLive, NewRunNewLog) {
    const rig::TempFolder tmp("newrun");
    const rig::Truth truth(8, 1);
    const rig::Addresses at;
    auto cfg = rig::config_for(at, tmp / "log");
    cfg.session_timeout_ns = 50'000'000;
    auto first = std::make_unique<rig::FeedServer>(truth, at, "0000000001");
    auto r = std::make_unique<Recorder<>>(cfg);
    first->send(300);
    ASSERT_TRUE(until([&] { return r->expected() == 301; }, [&] { r->poll(); }));
    first.reset();
    rig::FeedServer second(truth, at, "0000000002");
    ASSERT_TRUE(until_over(*r, second));
    r->finish();
    EXPECT_EQ(r->outcome(), RecorderOutcome::NewSession);
    const std::string old = r->folder();
    EXPECT_EQ(rig::compare(old, truth).messages, 300U);
    r.reset();
    Recorder<> again(cfg);
    ASSERT_TRUE(until_over(again, second));
    again.finish();
    EXPECT_NE(again.folder(), old);
    expect_whole_day(again.folder(), truth);
}

// Down for so long that the exchange has forgotten what we miss. The log then
// holds a hole and a snapshot, and says so.
TEST(RecorderLive, SnapshotWhenTheExchangeForgot) {
    const rig::TempFolder tmp("snapshot");
    const rig::Truth truth(9, 2);
    const std::string folder = rig::record_with_a_hole(truth, tmp / "log", 2000, 8000);
    const auto c = rig::compare(folder, truth);
    EXPECT_EQ(c.log.holes, 1U);
    EXPECT_GE(c.log.missing, 6000U);
    EXPECT_EQ(c.messages + c.log.missing, truth.count());
    EXPECT_EQ(c.wrong, 0U);
    EXPECT_TRUE(c.log.at.ended);
}

void expect_nothing_lost(const rig::KillReport& r, std::uint64_t kills) {
    EXPECT_EQ(r.kills, kills);
    EXPECT_GT(r.while_recording, kills / 2);
    EXPECT_EQ(r.reported_lost, 0U);
    EXPECT_EQ(r.wrong, 0U);
    EXPECT_TRUE(r.complete) << r.in_log << " of " << r.sent;
}
TEST(RecorderKill, FortyTimes) {
    const rig::TempFolder tmp("kill");
    const rig::Truth truth(10, 5);
    const auto r = rig::run_kills(truth, tmp / "log", 40, 1);
    expect_nothing_lost(r, 40);
    EXPECT_GT(r.refetched, 0U);
}
// The same with many small segments, so that some die while a new one is made.
TEST(RecorderKill, WithTinySegments) {
    const rig::TempFolder tmp("killseg");
    const rig::Truth truth(11, 5);
    RecorderConfig tweak;
    tweak.segment_bytes = 3'000;
    tweak.sync_ns = 100'000;
    expect_nothing_lost(rig::run_kills(truth, tmp / "log", 40, 2, tweak), 40);
}
TEST(RecorderKill, WithATinyQueue) {
    const rig::TempFolder tmp("killqueue");
    const rig::Truth truth(12, 5);
    expect_nothing_lost(rig::run_kills<256>(truth, tmp / "log", 40, 3), 40);
}
}  // namespace
