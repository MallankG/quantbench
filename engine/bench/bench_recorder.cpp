// The recorder's numbers: how often it was killed without losing anything, how
// fast it is, and how long it holds a packet. Prints "name value" lines at the
// end for scripts/bench_recorder.sh.
//
//   bench_recorder [kills] [seconds for each rate]
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "../tests/recorder_rig.hpp"

namespace {
using namespace qb;
using ull = unsigned long long;

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

// The log alone: no network, no queue, one flush for every 100,000 messages.
// Then reading it back, which is what a restart does first.
struct LogSpeed {
    double write = 0, read = 0;  // messages per second
};
LogSpeed log_alone(const rig::Truth& truth) {
    std::vector<double> write, read;
    for (int run = 0; run < 5; ++run) {
        const rig::TempFolder tmp("alone");
        LogWriter w(tmp / "log", rig::session_name("0000000001"));
        constexpr std::uint64_t kMessages = 2'000'000;
        const auto per_second = [](std::uint64_t since) {
            return kMessages * 1e9 / static_cast<double>(le::mono_ns() - since);
        };
        const std::uint64_t t0 = le::mono_ns();
        while (w.next() <= kMessages) {
            const auto m = truth[w.next()];
            w.message(m.data(), m.size());
            if (w.unsynced() == 100'000) w.sync();
        }
        w.sync();
        write.push_back(per_second(t0));
        const std::uint64_t t1 = le::mono_ns();
        if (read_log(tmp / "log").at.next != w.next()) throw std::runtime_error("log is damaged");
        read.push_back(per_second(t1));
    }
    return {median(write), median(read)};
}

struct LiveRun {
    double sent_per_s = 0, p50 = 0, p99 = 0;
    std::uint64_t queue_full = 0, requests = 0;
    bool whole = false;  // the log holds every message
};
// Everything: a sender on both feeds at a fixed rate, the recorder's two threads, the disk.
LiveRun live(const rig::Truth& truth, double rate, double seconds) {
    const rig::TempFolder tmp("live");
    const rig::Addresses at;
    rig::FeedServer feed(truth, at);
    feed.total = static_cast<std::uint64_t>(rate * seconds);
    RecorderConfig cfg = rig::config_for(at, tmp / "log");
    cfg.sync_ns = 10'000'000;
    Recorder<> r(cfg);
    std::atomic<bool> stop{false}, over{false};
    std::thread recorder([&] {
        (void)r.run(stop);
        over = true;
    });
    constexpr std::uint64_t kBatch = 32;  // about one full packet
    const std::uint64_t t0 = le::mono_ns();
    while (!feed.done()) {
        // Each packet is due at a fixed time. Being late once does not lower the rate.
        const double due = static_cast<double>(feed.next() - 1) / rate * 1e9;
        while (static_cast<double>(le::mono_ns() - t0) < due) feed.answer();
        feed.send(kBatch);
    }
    LiveRun out;
    out.sent_per_s =
        static_cast<double>(feed.total) * 1e9 / static_cast<double>(le::mono_ns() - t0);
    const std::uint64_t limit = le::mono_ns() + 20'000'000'000;
    while (!over && le::mono_ns() < limit) {
        feed.close();
        feed.answer();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    stop = true;
    recorder.join();
    out.queue_full = r.stats().queue_full;
    out.requests = r.stats().requests;
    const double ns = le::ns_per_tick();
    out.p50 = static_cast<double>(r.packet_to_queue().quantile(0.50)) * ns;
    out.p99 = static_cast<double>(r.packet_to_queue().quantile(0.99)) * ns;
    const auto c = rig::compare(r.folder(), truth);
    out.whole = c.messages == feed.total && c.wrong == 0 && c.log.at.ended;
    return out;
}
}  // namespace

int main(int argc, char** argv) {
    const auto kills = static_cast<std::uint64_t>(argc > 1 ? std::atoi(argv[1]) : 1000);
    const double seconds = argc > 2 ? std::atof(argv[2]) : 3;
    double load = 0;
    std::ifstream("/proc/loadavg") >> load;
    std::printf("load average before: %.2f (above about 1 means the times are noisy)\n", load);

    rig::KillReport sum;
    sum.complete = true;
    constexpr std::uint64_t kPerDay = 50;
    for (std::uint64_t seed = 1; sum.kills < kills; ++seed) {
        const rig::TempFolder tmp("kills");
        const rig::Truth truth(seed, 5);
        RecorderConfig tweak;
        // Odd days: normal settings. Even days: many small files, constant flushes.
        if (seed % 2 == 0) tweak.segment_bytes = 5'000, tweak.sync_ns = 100'000;
        const auto r =
            rig::run_kills(truth, tmp / "log", std::min(kPerDay, kills - sum.kills), seed, tweak);
        sum.kills += r.kills;
        sum.while_recording += r.while_recording;
        sum.sent += r.sent;
        sum.in_log += r.in_log;
        sum.reported_lost += r.reported_lost;
        sum.wrong += r.wrong;
        sum.refetched += r.refetched;
        sum.complete &= r.complete;
    }
    std::printf(
        "%llu kills (%llu after new messages were logged), %llu messages sent, %llu in the "
        "logs\nlogged but lost %llu, wrong %llu, fetched again after a kill %llu, "
        "every log complete: %s\n\n",
        ull(sum.kills), ull(sum.while_recording), ull(sum.sent), ull(sum.in_log),
        ull(sum.reported_lost), ull(sum.wrong), ull(sum.refetched), sum.complete ? "yes" : "NO");

    const rig::Truth truth(1, 30);
    const LogSpeed alone = log_alone(truth);
    std::printf("log alone: writes %.0f messages/s, reads %.0f\n\n", alone.write, alone.read);

    std::printf("%12s %12s %10s %10s %10s %10s %6s\n", "asked msg/s", "sent msg/s", "queue full",
                "requests", "p50 ns", "p99 ns", "whole");
    // Sustained: three runs in a row in which nothing had to be fetched again.
    double sustained = 0;
    std::vector<double> p50, p99;  // at 100,000 messages per second
    bool whole = true, sender_was_slow = false;
    for (const double rate : {1e5, 2e5, 4e5, 6e5, 8e5, 1e6, 1.5e6, 2e6, 3e6, 4e6}) {
        bool clean = true;
        for (int run = 0; run < 3 && clean; ++run) {
            const LiveRun r = live(truth, rate, seconds);
            std::printf("%12.0f %12.0f %10llu %10llu %10.0f %10.0f %6s\n", rate, r.sent_per_s,
                        ull(r.queue_full), ull(r.requests), r.p50, r.p99, r.whole ? "yes" : "NO");
            clean = r.queue_full == 0 && r.requests == 0 && r.whole && r.sent_per_s > 0.98 * rate;
            whole &= r.whole;
            sender_was_slow = !clean && r.queue_full == 0 && r.requests == 0 && r.whole;
            if (rate == 1e5) p50.push_back(r.p50), p99.push_back(r.p99);
        }
        if (!clean) break;
        sustained = rate;
    }
    if (sender_was_slow) std::printf("the sender could not go faster, the recorder kept up\n");
    std::printf(
        "\nkills %llu\nsent %llu\nlost %llu\ncomplete %d\nwrite %.0f\nread %.0f\nsustained %.0f\n"
        "sender_was_slow %d\np50 %.0f\np99 %.0f\n",
        ull(sum.kills), ull(sum.sent), ull(sum.reported_lost + sum.wrong), sum.complete && whole,
        alone.write, alone.read, sustained, sender_was_slow, median(p50), median(p99));
    return sum.complete && whole && sum.reported_lost + sum.wrong == 0 ? 0 : 1;
}
