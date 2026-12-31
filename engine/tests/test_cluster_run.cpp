// The real programs, each a process of its own, on made-up days.
#include <gtest/gtest.h>

#include "cluster_rig.hpp"
#include "recorder_rig.hpp"  // TempFolder

namespace {
using namespace qb::cluster;
using namespace qb::cluster::rig;

class ClusterRun : public testing::Test {
protected:
    static void SetUpTestSuite() {
        folder_ = std::make_unique<::rig::TempFolder>("cluster");
        files = {QB_APPS, *folder_ / "files"};
        std::filesystem::create_directories(files.folder);
        files.prepare(kPlan, "2");  // 216 jobs
    }
    static void TearDownTestSuite() { folder_.reset(); }
    static inline Files files;

private:
    static inline std::unique_ptr<::rig::TempFolder> folder_;
};

TEST_F(ClusterRun, ManyMachinesGiveTheFileOfOne) {
    for (const int workers : {1, 3}) {
        Trial run(files, "equal" + std::to_string(workers), "5000");
        run.start_coordinator();
        for (int i = 0; i < workers; ++i) run.add_worker("", i == 0 ? "2" : "1");
        EXPECT_EQ(run.coordinator->wait(), 0);
        for (auto& w : run.workers) EXPECT_EQ(w->wait(), 0);  // they are told to go home
        EXPECT_EQ(read_text(run.out()), read_text(files.truth()));
        EXPECT_EQ(run.stored().size(), 216U);
        EXPECT_EQ(run.stats()["lost_workers"], 0);
    }
}
// glibc has several versions of its math functions and takes one that fits the processor.
// This makes it believe that ours is an old one. Before portable_math.hpp the probe
// differed here, and the coordinator would have sent this worker away.
TEST_F(ClusterRun, AnOlderProcessorGivesTheSameAnswers) {
    Trial run(files, "old");
    run.start_coordinator();
    run.add_worker("GLIBC_TUNABLES=glibc.cpu.hwcaps=-FMA,-AVX2,-FMA4");
    EXPECT_EQ(run.coordinator->wait(), 0);
    EXPECT_EQ(run.workers[0]->wait(), 0) << run.worker_text(1);
    EXPECT_EQ(read_text(run.out()), read_text(files.truth()));
}
TEST_F(ClusterRun, KilledCoordinatorGoesOnAndLosesNothing) {
    Trial run(files, "crash");
    std::size_t known = 0;
    for (int kills = 0; kills < 4; ++kills) {
        run.start_coordinator();
        if (kills == 0)
            for (int i = 0; i < 2; ++i) run.add_worker();  // they stay all the time
        // It tells its story after the disk has the answer, so what was told must be there.
        std::size_t told = 0;
        const auto until = std::chrono::steady_clock::now() + 30s;
        while (told < known + 5 && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(5ms);
            told = 0;
            const std::string story = run.story();
            for (std::size_t at = 0; (at = story.find("\"finished\"", at)) != story.npos; ++at)
                ++told;
        }
        run.coordinator->kill();
        const std::size_t now = run.stored().size();
        EXPECT_GE(told, known + 5);
        EXPECT_GE(now, told);
        known = now;
    }
    run.start_coordinator();
    EXPECT_EQ(run.coordinator->wait(), 0);
    EXPECT_EQ(run.stats()["from_log"], known);
    EXPECT_EQ(read_text(run.out()), read_text(files.truth()));
    EXPECT_EQ(run.stored().size(), 216U);
    // The same plan once more needs no worker at all.
    run.start_coordinator();
    EXPECT_EQ(run.coordinator->wait(), 0);
    EXPECT_EQ(run.stats()["from_log"], 216);
}
TEST_F(ClusterRun, AFrozenWorkerDoesNotHoldUpTheEnd) {
    Trial run(files, "frozen", "60000");  // so long that only a copy can help
    run.start_coordinator();
    run.add_worker();
    while (run.story().find("finished") == std::string::npos) std::this_thread::sleep_for(5ms);
    run.workers[0]->send(SIGSTOP);
    run.add_worker();
    EXPECT_EQ(run.coordinator->wait(), 0);
    EXPECT_GE(run.stats()["copies"], 1);
    EXPECT_EQ(read_text(run.out()), read_text(files.truth()));
}
TEST_F(ClusterRun, KilledFrozenAndSlowedAtRandom) {
    Harm all;
    for (std::uint64_t seed = 1; seed <= 4; ++seed) {
        Trial run(files, "harm" + std::to_string(seed));
        try {
            const Harm h = be_unkind(run, files, seed, 4s);
            all.worker_kills += h.worker_kills;
            all.worker_freezes += h.worker_freezes;
            all.coordinator_kills += h.coordinator_kills;
        } catch (const std::exception& e) {
            FAIL() << "seed " << seed << ": " << e.what();
        }
    }
    EXPECT_GT(all.worker_kills, 0);
    EXPECT_GT(all.worker_freezes, 0);
    EXPECT_GT(all.coordinator_kills, 0);
}
}  // namespace
