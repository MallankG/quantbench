// A slow network between pretend machines on one computer, for measurements. Needs root.
//   slow_net --machines 5 --delay_us 5000 --mbit 1000
//
// Each machine is a network namespace qb0, qb1, ... with the address 10.77.0.1, 10.77.0.2,
// ... and one network card that ends in this program. It holds every packet back for as long
// as the wire would take: first the machine's own line sends one packet after the other at
// the given speed, then comes the delay. Start programs on a machine with
//   ip netns exec qb1 PROGRAM
// The kernel can do this itself (netem), but many cloud computers come without that part.
// Ends with SIGTERM or SIGINT, and takes the namespaces away.
#include <arpa/inet.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <sched.h>
#include <sys/ioctl.h>

#include <chrono>
#include <csignal>
#include <cstring>
#include <deque>
#include <iostream>
#include <vector>

#include "qb/query/options.hpp"
#include "qb/tickdb/files.hpp"

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t kMtu = 9'000;
constexpr std::size_t kLine = 4 << 20;  // bytes that may wait for the line, like a router's memory

volatile std::sig_atomic_t stop = 0;

void sh(const std::string& command) {
    if (std::system(command.c_str()) != 0) throw std::runtime_error("failed: " + command);
}

struct Packet {
    Clock::time_point arrives;
    std::vector<std::uint8_t> bytes;
};
struct Machine {
    qb::Fd card;
    std::deque<Packet> coming;  // sorted by time
    Clock::time_point line_free{};
};

qb::Fd make_card(const std::string& name, const std::string& address) {
    sh("ip netns add " + name);
    const qb::Fd home = qb::Fd::open("/proc/self/ns/net", O_RDONLY);
    const qb::Fd there = qb::Fd::open("/run/netns/" + name, O_RDONLY);
    if (::setns(there.get(), CLONE_NEWNET) != 0) qb::throw_errno("setns");
    qb::Fd card = qb::Fd::open("/dev/net/tun", O_RDWR | O_NONBLOCK);
    ifreq r{};
    r.ifr_flags = IFF_TUN | IFF_NO_PI;
    std::strcpy(r.ifr_name, "wire");
    if (::ioctl(card.get(), TUNSETIFF, &r) != 0) qb::throw_errno("TUNSETIFF");
    sh("ip addr add " + address + "/24 dev wire && ip link set wire mtu " + std::to_string(kMtu) +
       " txqueuelen 1000 up && ip link set lo up");
    if (::setns(home.get(), CLONE_NEWNET) != 0) qb::throw_errno("setns");
    return card;
}
}  // namespace

int main(int argc, char** argv) try {
    const qb::query::Options args(argc, argv, "A slow network between pretend machines.",
                                  {{"machines", {"5", "how many"}},
                                   {"delay_us", {"5000", "microseconds for one way"}},
                                   {"mbit", {"1000", "speed of each machine's line, one way"}}});
    const std::size_t n = args.number("machines");
    const std::chrono::microseconds delay(args.number("delay_us"));
    const double nanos_per_byte = 8'000.0 / static_cast<double>(args.number("mbit"));
    if (n < 2 || n > 200) throw std::invalid_argument("--machines must be 2 to 200");
    for (const int s : {SIGTERM, SIGINT}) std::signal(s, [](int) { stop = 1; });

    std::vector<Machine> machines(n);
    std::vector<pollfd> cards(n);
    const auto clean = [&] {
        for (std::size_t i = 0; i < n; ++i)
            (void)!std::system(("ip netns del qb" + std::to_string(i) + " 2>/dev/null").c_str());
    };
    clean();
    try {
        for (std::size_t i = 0; i < n; ++i) {
            machines[i].card =
                make_card("qb" + std::to_string(i), "10.77.0." + std::to_string(i + 1));
            cards[i] = {machines[i].card.get(), POLLIN, 0};
        }
        std::cout << "ready" << std::endl;
        std::vector<std::uint8_t> buffer(65'536);
        std::uint64_t dropped = 0;
        while (!stop) {
            auto now = Clock::now();
            auto next = now + std::chrono::milliseconds(100);
            for (Machine& m : machines) {
                while (!m.coming.empty() && m.coming.front().arrives <= now) {
                    const auto& b = m.coming.front().bytes;
                    if (::write(m.card.get(), b.data(), b.size()) < 0) ++dropped;
                    m.coming.pop_front();
                }
                if (!m.coming.empty()) next = std::min(next, m.coming.front().arrives);
            }
            const auto wait = std::chrono::nanoseconds(next - now).count();
            const timespec t{wait / 1'000'000'000, wait % 1'000'000'000};
            if (::ppoll(cards.data(), n, &t, nullptr) <= 0) continue;
            now = Clock::now();
            for (std::size_t i = 0; i < n; ++i) {
                if (!(cards[i].revents & POLLIN)) continue;
                for (int burst = 0; burst < 64; ++burst) {
                    const ssize_t size = ::read(cards[i].fd, buffer.data(), buffer.size());
                    if (size <= 0) break;
                    if (size < 20 || buffer[0] >> 4 != 4) continue;  // IPv4 only
                    const std::size_t to = buffer[19] - 1U;          // last part of the address
                    if (buffer[16] != 10 || buffer[17] != 77 || to >= n) continue;
                    Machine& from = machines[i];
                    const auto begins = std::max(now, from.line_free);
                    const auto waiting = std::chrono::duration<double, std::nano>(begins - now);
                    if (waiting.count() / nanos_per_byte > static_cast<double>(kLine)) {
                        ++dropped;  // the line is full. TCP notices and slows down
                        continue;
                    }
                    from.line_free = begins + std::chrono::nanoseconds(static_cast<std::int64_t>(
                                                  static_cast<double>(size) * nanos_per_byte));
                    Packet p{from.line_free + delay, {buffer.data(), buffer.data() + size}};
                    // From several senders at once, so look from the back for its place.
                    auto& line = machines[to].coming;
                    auto at = line.end();
                    while (at != line.begin() && std::prev(at)->arrives > p.arrives) --at;
                    line.insert(at, std::move(p));
                }
            }
        }
        std::cerr << "slow_net: " << dropped << " packets dropped\n";
    } catch (...) {
        clean();
        throw;
    }
    clean();
} catch (const std::exception& e) {
    std::cerr << "slow_net: " << e.what() << '\n';
    return 1;
}
