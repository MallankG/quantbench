#pragma once
// Command line options, "--name value" or "--name=value".
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace qb::query {

class Options {
public:
    struct Option {
        std::string value;
        const char* help;
        bool flag = false;  // takes no value
    };
    // Prints a message and ends the program when something is wrong, or for --help.
    Options(int argc, char** argv, const char* about, std::map<std::string, Option> known)
        : options_(std::move(known)) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            const std::size_t equals = arg.find('=');
            const auto at = arg.starts_with("--")
                                ? options_.find(std::string(arg.substr(2, equals - 2)))
                                : options_.end();
            if (arg == "--help") usage(stdout, about, 0);
            if (at == options_.end()) wrong("unknown option " + std::string(arg), about);
            Option& o = at->second;
            if (o.flag) o.value = "1";
            else if (equals != std::string_view::npos) o.value = arg.substr(equals + 1);
            else if (++i < argc) o.value = argv[i];
            else wrong(std::string(arg) + " needs a value", about);
        }
    }
    const std::string& text(const char* name) const { return options_.at(name).value; }
    bool on(const char* name) const { return !text(name).empty(); }
    std::uint64_t number(const char* name) const {
        const std::string& s = text(name);
        std::uint64_t v = 0;
        const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (error != std::errc{} || end != s.data() + s.size())
            throw std::invalid_argument("--" + std::string(name) + " needs a whole number, not " +
                                        s);
        return v;
    }

private:
    [[noreturn]] void usage(FILE* out, const char* about, int code) const {
        std::fprintf(out, "%s\n\n", about);
        for (const auto& [name, o] : options_)
            std::fprintf(out, "  --%-10s %s%s\n", name.c_str(), o.help,
                         o.value.empty() ? "" : (" (" + o.value + ")").c_str());
        std::exit(code);
    }
    [[noreturn]] void wrong(const std::string& what, const char* about) const {
        std::fprintf(stderr, "%s\n\n", what.c_str());
        usage(stderr, about, 2);
    }
    std::map<std::string, Option> options_;
};

}  // namespace qb::query
