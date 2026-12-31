#pragma once
// The coordinator's memory on disk: the recorder's log (recorder/wal_log.hpp), with one
// record for each answer. A record that a crash cut in half is noticed by its checksum and
// cut off, and that job simply runs again.
#include "qb/cluster/job_book.hpp"
#include "qb/recorder/wal_log.hpp"

namespace qb::cluster {

class ResultLog {
public:
    // Opens or creates the log, repairs its end, and calls known(const Stored&) for all in it.
    template <class F>
    ResultLog(const std::string& folder, F&& known) : writer_(folder, kSession) {
        read_log(folder, [&](const wal::Record& r) {
            const json j = json::parse(r.data, r.data + r.len);
            known(Stored{j.at(0).get<std::string>(), j.at(1).get<std::string>(),
                         j.at(2).get<std::string>()});
        });
    }
    // Returns when the disk has all rows. One flush for all of them.
    void store(const std::vector<Stored>& rows) {
        std::vector<std::string> texts;
        for (const Stored& row : rows) {
            texts.push_back(json{row.key, row.answer, row.disputed}.dump());
            if (texts.back().size() > 0xFFFF)  // before anything is written
                throw std::runtime_error("log: an answer of more than 64 KB");
        }
        for (const std::string& t : texts)
            writer_.message(reinterpret_cast<const std::uint8_t*>(t.data()), t.size());
        writer_.sync();
    }
    std::uint64_t records() const noexcept { return writer_.next() - 1; }
    const LogRecovery& recovery() const noexcept { return writer_.recovery(); }

private:
    // The recorder names the run of the exchange here. All our runs may share one log,
    // because the key of an answer already covers settings, data and code.
    static constexpr le::net::MoldSession kSession{'q', 'b', '-', 'r', 'e',
                                                   's', 'u', 'l', 't', 's'};
    LogWriter writer_;
};

}  // namespace qb::cluster
