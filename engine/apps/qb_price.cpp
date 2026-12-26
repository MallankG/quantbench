// Prices one option with every method and prints a table.
//   qb_price --type=put --style=american --spot=36 --strike=40 --rate=0.06 --vol=0.2 --years=1
//   qb_price ... --price=4.49       also finds the implied volatility of that price
//   qb_price ... --asian=12         also prices the average-price version, 12 dates
#include <charconv>
#include <cstdio>
#include <string>
#include <string_view>

#include "qb/pricer/price_all.hpp"

namespace {

constexpr const char* kUsage =
    "usage: qb_price [--type=put|call] [--style=american|european] [--spot=100] [--strike=100]\n"
    "                [--rate=0] [--dividend=0] [--vol=0.2] [--years=1] [--steps=500]\n"
    "                [--paths=100000] [--price=P] [--asian=DATES] [--json=1]\n"
    "Rates and volatility are fractions: 0.05 is 5%.\n";

nlohmann::json read_arguments(int argc, char** argv) {
    nlohmann::json in = {{"type", "put"}, {"style", "american"}, {"spot", 100}, {"strike", 100},
                         {"vol", 0.2},    {"years", 1},          {"rate", 0},   {"dividend", 0},
                         {"steps", 500},  {"paths", 100'000},    {"price", 0},  {"asian", 0},
                         {"json", 0}};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const auto eq = arg.find('=');
        const std::string name(arg.substr(0, 2) == "--" && eq != arg.npos ? arg.substr(2, eq - 2)
                                                                          : "");
        if (!in.contains(name))
            throw qb::PricerError("bad_argument", "unknown argument " + std::string(arg));
        const std::string_view text = arg.substr(eq + 1);
        if (in[name].is_string()) {
            in[name] = text;
            continue;
        }
        double number = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
        if (error != std::errc{} || end != text.data() + text.size())
            throw qb::PricerError("bad_argument", name + " must be a number");
        in[name] = number;
    }
    return in;
}

void print_number(const nlohmann::json& x, const char* format) {
    if (x.is_null()) std::printf(" %10s", "-");
    else std::printf(format, x.get<double>());
}

void run(const nlohmann::json& in) {
    const auto answer = qb::answer_price(in);
    if (in["json"] != 0) {
        std::printf("%s\n", answer.dump(2).c_str());
        return;
    }
    std::printf("%-22s %11s %10s %10s %10s %10s %10s %10s\n", "method", "price", "error", "micros",
                "delta", "gamma", "vega", "theta");
    for (const auto& m : answer["methods"]) {
        std::printf("%-22s %11.6f", m["name"].get_ref<const std::string&>().c_str(),
                    m["price"].get<double>());
        print_number(m["error"], " %10.2g");
        print_number(m["micros"], " %10.1f");
        for (const char* greek : {"delta", "gamma", "vega", "theta"})
            print_number(m[greek], " %10.5f");
        std::printf("\n");
    }
    std::printf("%-22s %11.6f\n\n", "reference", answer["reference"].get<double>());
    for (const auto& m : answer["methods"])
        std::printf("%s: %s\n", m["name"].get_ref<const std::string&>().c_str(),
                    m["note"].get_ref<const std::string&>().c_str());

    if (in["price"] != 0) {
        std::printf("\nvolatility behind a price of %g:\n", in["price"].get<double>());
        const auto found = qb::answer_implied_vol(in);
        for (const auto& s : found["iterations"])
            std::printf("  %-7s vol %.10f  price %.10f\n",
                        s["step"].get_ref<const std::string&>().c_str(), s["vol"].get<double>(),
                        s["price"].get<double>());
        std::printf("  answer  vol %.10f\n", found["vol"].get<double>());
    }
    if (in["asian"] != 0) {
        const double dates = in["asian"].get<double>();
        if (!(dates >= 1 && dates <= 1'000))
            throw qb::PricerError("bad_argument", "asian must be between 1 and 1,000 dates");
        qb::OptionSpec o = qb::detail::read_option(in);
        o.vol = in["vol"].get<double>();
        const auto a =
            qb::mc_asian(o, static_cast<int>(dates), in["paths"].get<std::uint64_t>(), 1);
        std::printf("\naverage-price version, %d dates: %.6f, error %.2g\n",
                    static_cast<int>(dates), a.price, 1.96 * a.std_error);
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::fputs(kUsage, stdout);
        return 0;
    }
    try {
        run(read_arguments(argc, argv));
    } catch (const qb::PricerError& e) {
        std::fprintf(stderr, "qb_price: %s\n%s", e.what(), kUsage);
        return 2;
    }
    return 0;
}
