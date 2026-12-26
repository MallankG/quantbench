#pragma once
// Which day a program may read: a file, or a made-up day. Two days are locked.
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#include "le/demo/replay.hpp"
#include "qb/ingest/itch_reader.hpp"

namespace qb {

// 17 and 18 December are the test days. Looking at them early would spoil the
// only honest test we have, so opening them needs the word --final.
inline bool is_test_day(std::string_view path) noexcept {
    return path.find("2025-12-17") != path.npos || path.find("2025-12-18") != path.npos;
}

class DaySource {
public:
    // "path/to/day.itch", or "demo:SEED:MINUTES" for a made-up day.
    DaySource(const std::string& what, bool final_run) {
        if (what.rfind("demo:", 0) == 0) {
            const std::size_t colon = what.find(':', 5);
            if (colon == what.npos) throw std::invalid_argument("write demo:SEED:MINUTES");
            made_up_ =
                le::demo::make_day(std::stoull(what.substr(5, colon - 5)),
                                   static_cast<unsigned>(std::stoul(what.substr(colon + 1))));
            return;
        }
        if (is_test_day(what) && !final_run)
            throw std::runtime_error(what + " is a test day; only the final run may open it");
        file_.emplace_back(what);
        file_[0].will_read_in_order();
    }
    const std::uint8_t* data() const noexcept {
        return file_.empty() ? made_up_.data() : file_[0].data();
    }
    std::size_t size() const noexcept { return file_.empty() ? made_up_.size() : file_[0].size(); }

private:
    std::vector<std::uint8_t> made_up_;
    std::vector<MappedFile> file_;
};

}  // namespace qb
