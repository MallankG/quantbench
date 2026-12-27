// The model loader: takes a good file, and refuses every kind of broken one with
// a message that says what is wrong.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>

#include "gtest/gtest.h"
#include "qb/model/made_up.hpp"

namespace {
using namespace qb::model;

constexpr Config kSmall{8, 5, 8, 2};

std::string refusal(const std::vector<std::uint8_t>& bytes) {
    try {
        const ModelFile f(bytes);
    } catch (const std::exception& e) {
        return e.what();
    }
    return "accepted";
}

TEST(ModelFile, ReadsBackWhatWasWritten) {
    const MadeUp made = make_model(kSmall, 1);
    const ModelFile f(made.file());
    EXPECT_EQ(f.config().window, 8U);
    EXPECT_EQ(f.config().features, 5U);
    EXPECT_EQ(f.config().hidden, 8U);
    EXPECT_EQ(f.config().blocks, 2U);
    EXPECT_EQ(f.features().size(), 5U);
    for (const auto& t : made.header["tensors"]) {
        const auto got = f.tensor(t["name"]);
        const float* want = &made.area[t["offset"].get<std::size_t>() / 4];
        ASSERT_FALSE(got.empty());
        EXPECT_TRUE(std::equal(got.begin(), got.end(), want)) << t["name"];
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(got.data()) % 64, 0U);
    }
}
TEST(ModelFile, LoadsFromDiskAndNamesTheFileInErrors) {
    const auto path = std::filesystem::temp_directory_path() / "qb_test_model.qbm";
    const auto bytes = make_model(kSmall, 1).file();
    const auto write = [&](std::size_t n) {
        std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(n));
    };
    write(bytes.size());
    EXPECT_EQ(ModelFile::load(path).config().window, 8U);
    write(3);
    try {
        (void)ModelFile::load(path);
        FAIL();
    } catch (const std::exception& e) {
        EXPECT_NE(std::string(e.what()).find("qb_test_model.qbm: not a QBM1"), std::string::npos);
    }
    std::filesystem::remove(path);
    EXPECT_THROW((void)ModelFile::load(path), std::runtime_error);
}
// The sizes of the final layers, worked out by hand for the network of the paper:
// 384 moments and 40 numbers shrink to 96 x 10 = 960, then 240, then 60, then 3.
TEST(ModelFile, HeadSizes) {
    EXPECT_EQ((Config{384, 40, 40, 3}.head()), (std::vector<std::size_t>{960, 240, 60, 3}));
    EXPECT_EQ((Config{8, 5, 8, 2}.head()), (std::vector<std::size_t>{4, 3}));
}

TEST(ModelFile, RefusesBrokenBytes) {
    const auto good = make_model(kSmall, 1).file();
    for (std::size_t n = 0; n < good.size(); n += n < 200 ? 1 : 997)
        EXPECT_NE(refusal({good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)}),
                  "accepted")
            << n;
    auto wrong = good;
    wrong[0] = 'X';
    EXPECT_EQ(refusal(wrong), "not a QBM1 file");
    wrong = good;
    wrong[7] = 0xFF;  // a header of about 4 GB
    EXPECT_NE(refusal(wrong).find("which cannot be right"), std::string::npos);
    EXPECT_NE(refusal(write_file({{"tensors", json::array()}}, {})).find("the header must say"),
              std::string::npos);
}
TEST(ModelFile, RefusesABrokenHeaderAndSaysWhy) {
    struct Case {
        const char* says;
        std::function<void(json&)> damage;
    };
    const std::vector<Case> cases{
        {"arch mlplob", [](json& h) { h["arch"] = "deeplob"; }},
        {"version 1", [](json& h) { h["version"] = 2; }},
        {"labels must be", [](json& h) { h["labels"] = {"down", "flat", "up"}; }},
        {"window is 5000", [](json& h) { h["config"]["window"] = 5000; }},
        {"hidden must be a whole number", [](json& h) { h["config"]["hidden"] = -8; }},
        {"blocks must be a whole number", [](json& h) { h["config"]["blocks"] = 2.5; }},
        {"hidden is 4", [](json& h) { h["config"]["hidden"] = 4'000'000'000'000ULL; }},
        {"must each have 5", [](json& h) { h["features"].push_back("one more"); }},
        {"must each have 5", [](json& h) { h["normalize"]["mean"].erase(0); }},
        {"above 0", [](json& h) { h["normalize"]["std"][2] = 0; }},
        {"is missing", [](json& h) { h["tensors"].erase(3); }},
        {"listed twice", [](json& h) { h["tensors"].push_back(h["tensors"][0]); }},
        {"has shape [6], expected [5]", [](json& h) { h["tensors"][0]["shape"] = {6}; }},
        {"has no shape", [](json& h) { h["tensors"][0]["shape"] = json::array(); }},
        {"a side of tensor", [](json& h) { h["tensors"][0]["shape"] = {0}; }},
        {"larger than the file", [](json& h) { h["tensors"][0]["shape"] = {1000, 1000, 1000}; }},
        {"multiple of 64", [](json& h) { h["tensors"][0]["offset"] = 4; }},
        {"outside 0 to", [](json& h) { h["tensors"][0]["offset"] = 1ULL << 60; }},
        {"ends after the file",
         [](json& h) {
             h["tensors"][0]["offset"] = h["tensors"].back()["offset"].get<int>() + 64;
         }},
        {"overlap", [](json& h) { h["tensors"][0]["offset"] = h["tensors"][1]["offset"]; }},
    };
    for (const Case& c : cases) {
        MadeUp m = make_model(kSmall, 1);
        c.damage(m.header);
        const std::string why = refusal(m.file());
        EXPECT_NE(why.find(c.says), std::string::npos) << "wanted: " << c.says << "\ngot: " << why;
    }
}
// A small version of fuzz/fuzz_qbm.cpp for machines without libFuzzer. Run it with
// the address sanitizer. Some damage only changes a weight, and that is accepted.
TEST(ModelFile, SurvivesRandomDamage) {
    const auto good = make_model(kSmall, 1).file();
    std::mt19937_64 random(7);
    int accepted = 0, refused = 0;
    for (int i = 0; i < 2'000; ++i) {
        auto bytes = good;
        for (std::uint64_t n = random() % 4 + 1; n > 0; --n) {
            // Half of the damage goes to the header, where the decisions are made.
            const std::size_t reach = random() % 2 ? 3'000 : bytes.size();
            bytes[random() % reach] =
                static_cast<std::uint8_t>("0123456789[]{},:\"-.\xFF"[random() % 20]);
        }
        refusal(bytes) == "accepted" ? ++accepted : ++refused;
    }
    EXPECT_GT(accepted, 100);
    EXPECT_GT(refused, 100);
}
TEST(ModelFile, RefusesTensorsItDoesNotKnow) {
    MadeUp m = make_model(kSmall, 1);
    m.header["tensors"].push_back(
        {{"name", "extra"}, {"shape", {2}}, {"offset", m.area.size() * 4}});
    m.area.resize(m.area.size() + 16);
    EXPECT_NE(refusal(m.file()).find("tensors that MLPLOB does not use"), std::string::npos);
}
TEST(ModelFile, RefusesWeightsThatAreNotNumbers) {
    for (const float bad :
         {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        MadeUp m = make_model(kSmall, 1);
        const auto& last = m.header["tensors"].back();
        m.area[last["offset"].get<std::size_t>() / 4 + 2] = bad;
        EXPECT_NE(refusal(m.file()).find("holds a value that is not a number"), std::string::npos);
    }
}
}  // namespace
