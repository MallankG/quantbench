// Who gets which job, and what counts. No threads and no network: time is a number, and
// all bad luck comes from a seed.
#include <gtest/gtest.h>

#include <queue>
#include <random>

#include "qb/cluster/result_log.hpp"
#include "qb/cluster/worker_desk.hpp"
#include "recorder_rig.hpp"  // TempFolder

namespace {
using namespace qb;
using namespace qb::cluster;
using State = JobBook::State;

std::string right_answer(const std::string& key) { return "answer to " + key; }

Work made_up_work(std::size_t days, std::size_t settings) {
    Work w;
    w.version = "abc/123";
    for (std::size_t d = 0; d < days; ++d) {
        const std::string data = "data" + std::to_string(d);
        w.datasets.push_back({"2026-01-05", "S" + std::to_string(d), "", data, 1'000 * (d + 1)});
        for (std::size_t s = 0; s < settings; ++s) {
            w.jobs.push_back({"job" + std::to_string(w.jobs.size()), data, json::object()});
            w.dataset_of.push_back(d);
        }
    }
    return w;
}
// Open jobs that nobody holds must stand in a queue, each once, and no others.
void expect_in_order(const JobBook& book, const Work& w) {
    std::size_t free = 0, open = 0;
    for (std::size_t i = 0; i < w.jobs.size(); ++i) {
        open += book.state(i) == State::Open;
        free += book.state(i) == State::Open && book.holders(i) == 0;
        if (book.state(i) != State::Open) {
            ASSERT_EQ(book.holders(i), 0U);
        }
    }
    ASSERT_EQ(book.waiting(), free);
    ASSERT_EQ(book.counts().open, open);
}

struct Rig {
    explicit Rig(std::size_t days = 1, std::size_t settings = 4, BookRules rules = {})
        : work(made_up_work(days, settings)), book(work, rules, [this](const auto& rows) {
              log.insert(log.end(), rows.begin(), rows.end());
          }) {}
    Work work;
    std::vector<Stored> log;
    JobBook book;
};
// A worker that says exactly what the test wants.
struct Hand {
    std::string id;
    std::uint64_t turn = 0;
    std::vector<std::string> holding{}, loaded{};
    Sync say(std::uint32_t want, std::vector<Finished> finished = {}) {
        for (const Finished& f : finished) std::erase(holding, f.key);
        return {id, id, "abc/123", ++turn, std::move(finished), {}, holding, loaded, want, want};
    }
    Reply ask(JobBook& book, std::uint64_t now, std::uint32_t want,
              std::vector<Finished> finished = {}) {
        const Reply r = book.sync(say(want, std::move(finished)), now);
        for (const std::string& key : r.drop) std::erase(holding, key);
        for (const Job& job : r.jobs) holding.push_back(job.key), loaded = {job.data};
        return r;
    }
};
Finished right(const std::string& key) { return {key, right_answer(key)}; }

TEST(JobBook, ASilentWorkerLosesItsJobsAndMayStillAnswer) {
    Rig rig(1, 1);
    Hand a{"a"}, b{"b"};
    ASSERT_EQ(a.ask(rig.book, 0, 1).jobs.size(), 1U);
    a.ask(rig.book, 4'000, 0);  // alive
    rig.book.expire(9'000);     // exactly the lease: still its job
    EXPECT_EQ(rig.book.counts().lost_workers, 0U);
    rig.book.expire(9'001);
    EXPECT_EQ(rig.book.counts().lost_workers, 1U);
    EXPECT_EQ(rig.book.waiting(), 1U);
    EXPECT_EQ(b.ask(rig.book, 9'002, 1).jobs.at(0).key, "job0");
    // It was only slow, and it is first.
    EXPECT_EQ(a.ask(rig.book, 9'003, 0, {right("job0")}).state, Reply::State::Done);
    EXPECT_EQ(rig.book.counts().done, 1U);
    EXPECT_EQ(b.ask(rig.book, 9'004, 0).drop, std::vector<std::string>{"job0"});
    b.ask(rig.book, 9'005, 0, {right("job0")});
    EXPECT_EQ(rig.book.counts().repeats, 1U);
    EXPECT_EQ(rig.log.size(), 1U);  // counted once
}
TEST(JobBook, TwoDifferentAnswersEndTheJobWithAnError) {
    Rig rig(1, 2);
    Hand a{"a"}, b{"b"};
    a.ask(rig.book, 0, 1);
    a.ask(rig.book, 1, 1, {right("job0")});
    b.ask(rig.book, 2, 0, {{"job0", "something else"}});
    EXPECT_EQ(rig.book.state(0), State::Disputed);
    EXPECT_EQ(rig.book.counts().done, 0U);
    EXPECT_NE(rig.book.errors().at("job0").find("something else"), std::string::npos);
    EXPECT_FALSE(rig.book.answers().contains("job0"));
    // The other job goes on, and a third answer decides nothing.
    b.ask(rig.book, 3, 0, {right("job0"), right("job1")});
    EXPECT_EQ(rig.book.state(0), State::Disputed);
    EXPECT_TRUE(rig.book.finished());
    // A coordinator that starts again remembers it.
    Rig again(1, 2);
    for (const Stored& row : rig.log) again.book.restore(row);
    EXPECT_EQ(again.book.state(0), State::Disputed);
    EXPECT_EQ(again.book.state(1), State::Done);
}
TEST(JobBook, TwoAnswersInOneMessage) {
    Rig rig(1, 2);
    Hand a{"a"};
    a.ask(rig.book, 0, 0, {right("job0"), right("job0"), right("job1"), {"job1", "no"}});
    EXPECT_EQ(rig.book.state(0), State::Done);
    EXPECT_EQ(rig.book.state(1), State::Disputed);
    EXPECT_EQ(rig.book.counts().repeats, 1U);
}
TEST(JobBook, IdleWorkersGetCopiesOnlyWhenNothingElseIsLeft) {
    Rig rig(1, 3);
    Hand a{"a"}, b{"b"}, c{"c"};
    EXPECT_EQ(a.ask(rig.book, 0, 2).jobs.size(), 2U);
    EXPECT_EQ(b.ask(rig.book, 1, 1).jobs.at(0).key, "job2");
    EXPECT_EQ(rig.book.counts().copies, 0U);
    // The one that was handed out last comes first, but never one with two workers before
    // one with a single one.
    EXPECT_EQ(c.ask(rig.book, 2, 1).jobs.at(0).key, "job2");
    b.ask(rig.book, 3, 0);
    EXPECT_EQ(b.ask(rig.book, 4, 1).jobs.at(0).key, "job1");
    EXPECT_EQ(rig.book.counts().copies, 2U);
    // Whoever is first ends it for the others.
    c.ask(rig.book, 5, 0, {right("job2")});
    EXPECT_EQ(b.ask(rig.book, 6, 0).drop, std::vector<std::string>{"job2"});
}
TEST(JobBook, AWorkerThatIsBusyGetsNoCopies) {
    Rig rig(1, 2);
    Hand a{"a"}, b{"b"};
    a.ask(rig.book, 0, 1);
    b.ask(rig.book, 0, 1);
    Sync room = b.say(1);
    room.idle = 0;  // its thread works, only the waiting line has room
    EXPECT_TRUE(rig.book.sync(room, 1).jobs.empty());
}
TEST(JobBook, WorkersStayWithTheirData) {
    constexpr std::size_t kDays = 6, kSettings = 20;
    Rig rig(kDays, kSettings);
    std::vector<Hand> hands{{"a"}, {"b"}, {"c"}};
    for (std::uint64_t t = 0; !rig.book.finished(); ++t)
        for (Hand& h : hands) {
            std::vector<Finished> done;
            for (const std::string& key : h.holding) done.push_back(right(key));
            h.ask(rig.book, t, 1, done);
        }
    // Every change of data costs a download. Without the rule there would be about 100.
    EXPECT_LE(rig.book.counts().loads, kDays + 3);
}
TEST(JobBook, AJobAheadStaysWithDataThatIsStillOnItsWay) {
    Rig rig(4, 5);
    Hand a{"a"};
    const std::string data = a.ask(rig.book, 0, 1).jobs.at(0).data;
    a.loaded.clear();  // borrowed, but not here yet
    EXPECT_EQ(a.ask(rig.book, 1, 1).jobs.at(0).data, data);
}
TEST(JobBook, AWorkerComesBackToDataItStillHas) {
    Rig rig(4, 2);
    Hand a{"a"};
    a.ask(rig.book, 0, 1);
    a.loaded = {"data0", "data1"};
    a.holding.clear();  // it lost its place, for example because we were started again
    EXPECT_EQ(a.ask(rig.book, 1, 1).jobs.at(0).data, "data0");
}
TEST(WorkerDesk, SaysAResultAgainUntilItIsConfirmed) {
    WorkerDesk desk("a", "a", "v", 1, 1);
    Reply jobs;
    jobs.jobs = {{"job0", "d", {}}, {"job1", "d", {}}};
    EXPECT_EQ(desk.say({}).want, 2U);
    desk.hear(jobs);
    const auto task = desk.take();
    EXPECT_EQ(desk.say({}).holding.size(), 2U);
    desk.finish(task->job.key, "1");
    EXPECT_EQ(desk.say({}).finished.size(), 1U);  // nobody answers
    desk.take();
    desk.finish("job1", "2");
    const Sync again = desk.say({});
    EXPECT_EQ(again.finished.size(), 2U);
    EXPECT_TRUE(again.holding.empty());
    desk.hear({});
    EXPECT_FALSE(desk.news());
}
// On a slow network one job in reserve is not enough. The worker finds out by itself.
TEST(WorkerDesk, KeepsMoreInReserveAfterItRanDry) {
    WorkerDesk desk("a", "a", "v", 1, 1);
    int next = 0;
    const auto hear = [&](std::uint32_t n) {
        Reply r;
        while (n-- > 0) r.jobs.push_back({"job" + std::to_string(next++), "d", {}});
        desk.hear(r);
    };
    const auto work = [&] { desk.finish(desk.take()->job.key, "1"); };
    hear(desk.say({}).want);
    EXPECT_EQ(desk.room(), 0U);  // two jobs. The first wait of all does not count
    work();
    const std::uint32_t more = desk.say({}).want;
    EXPECT_EQ(more, 1U);
    desk.take();  // still busy when the answer comes
    hear(more);
    EXPECT_EQ(desk.room(), 0U);
    desk.finish("job1", "1");
    const std::uint32_t again = desk.say({}).want;
    work();  // now it is dry before the answer comes
    hear(again);
    EXPECT_EQ(desk.room(), 2U);  // of three places, one is taken
    hear(0);
    EXPECT_EQ(desk.room(), 2U);  // no work anywhere is no reason to ask for more
}
TEST(WorkerDesk, StopsWhatSomebodyElseFinished) {
    WorkerDesk desk("a", "a", "v", 1, 1);
    Reply r;
    r.jobs = {{"job0", "d", {}}, {"job1", "d", {}}};
    desk.say({});
    desk.hear(r);
    const auto task = desk.take();
    r.jobs.clear();
    r.drop = {"job0", "job1"};
    desk.say({});
    desk.hear(r);
    EXPECT_TRUE(*task->stop);
    EXPECT_FALSE(desk.take().has_value());
}
TEST(JobBook, ALostReplyBringsTheJobsBack) {
    Rig rig(1, 3);
    Hand a{"a"}, b{"b"};
    EXPECT_EQ(rig.book.sync(a.say(3), 0).jobs.size(), 3U);  // the worker never sees this
    EXPECT_EQ(rig.book.waiting(), 0U);
    EXPECT_EQ(a.ask(rig.book, 1, 1).jobs.size(), 1U);
    EXPECT_EQ(rig.book.waiting(), 2U);
}
TEST(JobBook, AnOldMessageThatComesLateIsIgnored) {
    Rig rig(1, 3);
    Hand a{"a"};
    const Sync old = a.say(2);
    a.ask(rig.book, 1, 1);
    EXPECT_EQ(rig.book.sync(old, 2).state, Reply::State::Stale);
    EXPECT_EQ(rig.book.holders(0), 1U);  // and it did not take the job away
    EXPECT_EQ(rig.book.waiting(), 2U);
}
TEST(JobBook, OnlyTheSameCodeAndArithmeticMayJoin) {
    Rig rig;
    Sync m = Hand{"a"}.say(1);
    m.version = "abc/999";
    Reply r = rig.book.sync(m, 0);
    EXPECT_EQ(r.state, Reply::State::Refused);
    EXPECT_NE(r.message.find("calculates differently"), std::string::npos);
    m.version = "abd/123";
    r = rig.book.sync(m, 0);
    EXPECT_EQ(r.state, Reply::State::Refused);
    EXPECT_NE(r.message.find("same commit"), std::string::npos);
    EXPECT_TRUE(r.jobs.empty());
}
TEST(JobBook, AJobThatBreaksEveryWorkerIsGivenUp) {
    Rig rig(1, 1, {.lease_ms = 10, .max_lost = 3});
    std::uint64_t t = 0;
    for (int i = 0; i < 3; ++i, t += 11) {
        Hand h{"w" + std::to_string(i)};
        EXPECT_EQ(h.ask(rig.book, t, 1).jobs.size(), 1U);
    }
    rig.book.expire(t);
    EXPECT_EQ(rig.book.state(0), State::Failed);
    EXPECT_TRUE(rig.book.finished());
    EXPECT_EQ(rig.book.errors().size(), 1U);
    Hand late{"late"};
    late.ask(rig.book, t, 0, {right("job0")});
    EXPECT_EQ(rig.book.state(0), State::Done);  // an answer after all
    EXPECT_TRUE(rig.book.errors().empty());
}
TEST(JobBook, AnErrorOfTheBacktestEndsTheJob) {
    Rig rig(1, 2);
    Hand a{"a"};
    a.ask(rig.book, 0, 1);
    Sync m = a.say(0);
    m.holding.clear();
    m.failed.push_back({"job0", "the events of this day do not add up to a book"});
    rig.book.sync(m, 1);
    EXPECT_EQ(rig.book.state(0), State::Failed);
    EXPECT_TRUE(rig.log.empty());  // the next start tries again
    EXPECT_EQ(rig.book.counts().open, 1U);
}
TEST(JobBook, WhenTheDiskFailsNothingIsConfirmed) {
    const Work work = made_up_work(1, 1);
    JobBook book(work, {}, [](const auto&) { throw std::runtime_error("disk full"); });
    Hand a{"a"};
    EXPECT_THROW(a.ask(book, 0, 0, {right("job0")}), std::runtime_error);
    EXPECT_EQ(book.state(0), State::Open);
}

// ---------------------------------------------------------------------------
// A whole run with bad luck. The coordinator and the workers are the real classes; the
// network, the clock, the disk and the processors are played.

struct Luck {
    double lose = 0, late = 0, kill = 0, freeze = 0, crash = 0;
};
class Play {
public:
    Play(std::uint64_t seed, const Luck& luck)
        : luck_(luck), rng_(seed), work_(made_up_work(5, 12)) {
        start_book();
        for (int i = 0; i < 4; ++i) add_worker();
        at(50, [this] { trouble(); });
    }
    void run() {
        while (!(book_ && book_->finished())) {
            ASSERT_FALSE(events_.empty());
            const auto next = events_.top();
            events_.pop();
            now_ = next.t;
            ASSERT_LT(now_, 10'000'000U) << "no end in sight";
            next.what();
            if (book_) {
                book_->expire(now_);
                expect_in_order(*book_, work_);
            }
        }
        // Each job counted once, with the right answer, and all of it on the disk.
        EXPECT_EQ(book_->counts().done, work_.jobs.size());
        std::map<std::string, int> times;
        for (const Stored& row : disk_) {
            ++times[row.key];
            EXPECT_EQ(row.answer, right_answer(row.key));
            EXPECT_EQ(row.disputed, "");
        }
        EXPECT_EQ(times.size(), work_.jobs.size());
        EXPECT_EQ(disk_.size(), work_.jobs.size());
        for (const auto& [key, answer] : book_->answers()) EXPECT_EQ(answer, right_answer(key));
    }
    int kills = 0, freezes = 0, crashes = 0, lost = 0;

private:
    struct Event {
        std::uint64_t t, order;
        std::function<void()> what;
        bool operator<(const Event& o) const { return std::tie(t, order) > std::tie(o.t, o.order); }
    };
    struct Machine {
        std::unique_ptr<WorkerDesk> desk;
        std::vector<std::string> loaded;
        std::uint32_t threads = 1;
        double slowness = 1;
        std::uint64_t awake = 0;  // frozen until then
        std::uint64_t talk = 0;   // counts the attempts; an answer to an older one is not heard
        bool alive = true, speaking = false;
    };
    using M = std::shared_ptr<Machine>;

    bool chance(double p) { return std::uniform_real_distribution<>(0, 1)(rng_) < p; }
    std::uint64_t between(std::uint64_t a, std::uint64_t b) {
        return std::uniform_int_distribution<std::uint64_t>(a, b)(rng_);
    }
    void at(std::uint64_t delay, std::function<void()> f) {
        events_.push({now_ + delay, order_++, std::move(f)});
    }
    // As soon as the machine is awake, unless it is dead by then.
    void on(const M& m, std::uint64_t delay, std::function<void()> f) {
        at(delay, [this, m, f = std::move(f)] {
            if (!m->alive) return;
            if (m->awake > now_) on(m, m->awake - now_, f);
            else f();
        });
    }

    void start_book() {
        book_ = std::make_unique<JobBook>(
            work_, BookRules{.lease_ms = 200, .max_lost = 1'000}, [this](const auto& rows) {
                // The power goes while the rows are written: some are on the disk, nobody
                // was told.
                const bool crash = chance(luck_.crash / 10);
                const std::size_t n = crash ? between(0, rows.size()) : rows.size();
                disk_.insert(disk_.end(), rows.begin(), rows.begin() + static_cast<long>(n));
                if (crash) throw std::runtime_error("power");
            });
        for (const Stored& row : disk_) book_->restore(row);
    }
    void crash_book() {
        ++crashes;
        book_.reset();
        at(between(1, 600), [this] { start_book(); });
    }
    void add_worker() {
        const auto m = std::make_shared<Machine>();
        const std::string id = "w" + std::to_string(names_++);
        m->threads = static_cast<std::uint32_t>(between(1, 3));
        m->desk = std::make_unique<WorkerDesk>(id, id, "abc/123", m->threads,
                                               static_cast<std::uint32_t>(between(0, 2)));
        if (chance(0.2)) m->slowness = static_cast<double>(between(5, 50));
        machines_.push_back(m);
        speak(m);
    }

    void speak(const M& m) {
        if (!m->alive || m->speaking) return;
        m->speaking = true;
        const std::uint64_t mine = ++m->talk;
        const Sync message = sync_from_json(json::parse(to_json(m->desk->say(m->loaded)).dump()));
        const auto again = [this, m, mine] {
            if (m->talk == mine && m->speaking) m->speaking = false, speak(m);
        };
        on(m, 200, again);  // no answer in this time
        if (chance(luck_.lose)) return void(++lost);
        const std::uint64_t way = chance(luck_.late) ? between(100, 2'000) : between(1, 5);
        at(way, [this, m, mine, message] {
            if (!book_) return;
            Reply reply;
            try {
                reply = book_->sync(message, now_);
            } catch (const std::runtime_error&) {
                return crash_book();
            }
            if (chance(luck_.lose)) return void(++lost);
            on(m, between(1, 5), [this, m, mine, reply] {
                if (m->talk != mine || !m->speaking) return;
                m->speaking = false;
                m->desk->hear(reply);
                start(m);
                if (m->desk->news()) return speak(m);
                on(m, m->desk->nothing_to_do() ? 20 : 50, [this, m, mine] {
                    if (m->talk == mine) speak(m);
                });
            });
        });
    }
    void start(const M& m) {
        while (m->desk->running().size() < m->threads) {
            const auto task = m->desk->take();
            if (!task) return;
            if (std::find(m->loaded.begin(), m->loaded.end(), task->job.data) == m->loaded.end()) {
                m->loaded.insert(m->loaded.begin(), task->job.data);
                if (m->loaded.size() > 2) m->loaded.pop_back();
            }
            const auto time = static_cast<double>(between(5, 40)) * m->slowness;
            on(m, static_cast<std::uint64_t>(time), [this, m, t = *task] {
                if (*t.stop) m->desk->stopped(t.job.key);
                else m->desk->finish(t.job.key, right_answer(t.job.key));
                start(m);
                speak(m);
            });
        }
    }
    void trouble() {
        if (chance(luck_.kill)) {
            const M m = machines_[between(0, machines_.size() - 1)];
            if (m->alive) {
                ++kills;
                m->alive = false;
                std::erase(machines_, m);
                add_worker();
            }
        }
        if (chance(luck_.freeze)) {
            ++freezes;
            machines_[between(0, machines_.size() - 1)]->awake = now_ + between(20, 1'500);
        }
        if (book_ && chance(luck_.crash)) crash_book();
        at(50, [this] { trouble(); });
    }

    Luck luck_;
    std::mt19937_64 rng_;
    Work work_;
    std::vector<Stored> disk_;
    std::unique_ptr<JobBook> book_;
    std::vector<M> machines_;
    std::priority_queue<Event> events_;
    std::uint64_t now_ = 0, order_ = 0;
    int names_ = 0;
};
void play_many(std::uint64_t seeds, const Luck& luck) {
    int kills = 0, freezes = 0, crashes = 0, lost = 0;
    for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
        SCOPED_TRACE("seed " + std::to_string(seed));
        Play play(seed, luck);
        play.run();
        if (testing::Test::HasFailure()) return;
        kills += play.kills, freezes += play.freezes, crashes += play.crashes, lost += play.lost;
    }
    // The bad luck has to happen, or this test proves nothing.
    const int few = static_cast<int>(seeds) / 2;
    EXPECT_TRUE(luck.kill == 0 || kills > few);
    EXPECT_TRUE(luck.freeze == 0 || freezes > few);
    EXPECT_TRUE(luck.crash == 0 || crashes > few);
    EXPECT_TRUE(luck.lose == 0 || lost > few);
}
TEST(ClusterPlay, NoBadLuck) { play_many(50, {}); }
TEST(ClusterPlay, MessagesGetLostAndComeLate) { play_many(300, {.lose = 0.2, .late = 0.1}); }
TEST(ClusterPlay, WorkersDieAndFreeze) { play_many(300, {.kill = 0.3, .freeze = 0.3}); }
TEST(ClusterPlay, TheCoordinatorCrashes) { play_many(300, {.crash = 0.2}); }
TEST(ClusterPlay, EverythingAtOnce) {
    play_many(700, {.lose = 0.1, .late = 0.05, .kill = 0.15, .freeze = 0.2, .crash = 0.1});
}

// ---------------------------------------------------------------------------

TEST(ResultLog, KeepsWhatWasStoredAndCutsATornRecord) {
    const rig::TempFolder folder("result_log");
    const std::string log = folder / "log";
    std::vector<Stored> seen;
    const auto see = [&](const Stored& row) { seen.push_back(row); };
    {
        ResultLog l(log, see);
        l.store({{"a", "1", ""}, {"b", "2", "3"}});
        l.store({{"c", "4", ""}});
        EXPECT_THROW(ResultLog(log, see), std::exception);  // one coordinator at a time
        EXPECT_THROW(l.store({{"d", std::string(70'000, 'x'), ""}}), std::runtime_error);
        l.store({{"e", "5", ""}});  // the one that was too long left no trace
    }
    EXPECT_TRUE(seen.empty());
    std::string file;
    for (const auto& f : std::filesystem::directory_iterator(log))
        if (f.path().extension() == ".wal") file = f.path();
    std::filesystem::resize_file(file, std::filesystem::file_size(file) - 3);  // mid-write
    ResultLog again(log, see);
    ASSERT_EQ(seen.size(), 3U);
    EXPECT_EQ(seen[1].disputed, "3");
    EXPECT_EQ(seen[2].key, "c");
    EXPECT_GT(again.recovery().cut_bytes, 0U);
    EXPECT_EQ(again.records(), 3U);
}

TEST(ClusterJob, TheKeyCoversSettingsDataAndCode) {
    backtest::BacktestRequest r;
    const std::string key = make_job(r, "d", "v").key;
    EXPECT_EQ(make_job(r, "d", "v").key, key);
    EXPECT_NE(make_job(r, "e", "v").key, key);
    EXPECT_NE(make_job(r, "d", "w").key, key);
    r.latency_us += 1e-9;  // the smallest change counts
    EXPECT_NE(make_job(r, "d", "v").key, key);
}
TEST(ClusterJob, AFingerprintSeesEveryByteAndTheLength) {
    std::string s(40, '\0');
    std::set<std::string> seen{fingerprint(s), fingerprint(s + '\0'), fingerprint("")};
    for (char& c : s) {
        c = 1;
        seen.insert(fingerprint(s));
        c = 0;
    }
    EXPECT_EQ(seen.size(), 43U);
}
TEST(ClusterJob, AGridIsEveryCombination) {
    const auto all =
        settings_of(json::parse(R"({"base": {"strategy": "maker", "params": {"quote_qty": 5}},
        "grid": {"latency_us": [1, 2], "params": {"half_spread": [0.1, 0.2, 0.3]}}})"));
    ASSERT_EQ(all.size(), 6U);
    EXPECT_EQ(all[5], json::parse(R"({"strategy": "maker", "latency_us": 2,
                                      "params": {"quote_qty": 5, "half_spread": 0.3}})"));
    EXPECT_THROW(settings_of(json::parse(R"({"grid": {"latency_us": []}})")),
                 std::invalid_argument);
}
TEST(ClusterJob, MessagesSurviveTheTrip) {
    const Sync s{"id", "name", "v", 7, {{"a", "{\"x\":1}"}}, {{"b", "why"}}, {"c"}, {"d"}, 3, 2};
    EXPECT_EQ(to_json(sync_from_json(json::parse(to_json(s).dump()))), to_json(s));
    const Reply r{Reply::State::Done, "m", 9, {{"k", "d", {{"q", 1}}}}, {"z"}};
    EXPECT_EQ(to_json(reply_from_json(json::parse(to_json(r).dump()))), to_json(r));
    for (const char* bad : {"", "[]", "{}", R"({"worker": 1})"})
        EXPECT_THROW(sync_from_json(json::parse(bad, nullptr, false)), json::exception) << bad;
}
}  // namespace
