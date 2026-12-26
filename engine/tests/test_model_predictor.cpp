// From events to predictions: the same rows, in the same windows, with the same
// scaling as the training data.
#include "gtest/gtest.h"
#include "qb/flow/day_books.hpp"
#include "qb/flow/day_source.hpp"
#include "qb/model/made_up.hpp"
#include "qb/model/memory_counter.hpp"
#include "qb/model/predictor.hpp"

namespace {
using namespace qb;
using namespace qb::model;

constexpr std::size_t kWindow = 20;
constexpr PredictorOptions kAllDay{.from = 0, .to = 24 * 3600 * kNanos};

ModelFile row_model() {
    MadeUp m = make_model({kWindow, kRowFeatures, 16, 2}, 4);
    m.header["features"] = row_feature_names();
    std::vector<float> mean, spread;
    for (std::size_t f = 0; f < kRowFeatures; ++f) {
        mean.push_back(0.1F * static_cast<float>(f));
        spread.push_back(1.0F + 0.2F * static_cast<float>(f));
    }
    m.header["normalize"] = {{"mean", mean}, {"std", spread}};
    return ModelFile(m.file());
}
const std::vector<Event>& events() {
    static const std::vector<Event> all = [] {
        const DaySource day("demo:3:12", false);
        return events_of(day.data(), day.size(), "BOLT");
    }();
    return all;
}
// The rows as apps/qb_dataset.cpp makes them for training.
std::vector<FlowRow> training_rows(std::uint64_t from, std::uint64_t to) {
    const DaySource day("demo:3:12", false);
    RowMaker maker;
    std::vector<FlowRow> rows;
    walk_day(day.data(), day.size(), {"BOLT"}, [&](const StockBook&, const Trade& t) { maker.trade(t); },
             [&](const StockBook& s, const Event& e) {
                 if (e.ts >= to || !s.book.trading()) return;
                 maker.update(e.ts, read_depth(s.book.book()), [&](const FlowRow& r) {
                     if (r.ts >= from) rows.push_back(r);
                 });
             });
    return rows;
}

void same_as_training(const PredictorOptions& options) {
    const ModelFile file = row_model();
    const auto rows = training_rows(options.from, options.to);
    ASSERT_GT(rows.size(), 3 * kWindow);
    Predictor predictor(file, options);
    Runner<> runner(file);
    std::size_t predictions = 0;
    for (const Event& e : events()) {
        if (!predictor.on_event(e)) continue;
        const std::size_t end = kWindow + predictions++;
        ASSERT_LE(end, rows.size());
        std::vector<float> x;
        for (std::size_t i = end - kWindow; i < end; ++i)
            for (std::size_t f = 0; f < kRowFeatures; ++f)
                x.push_back((rows[i].x[f] - file.mean()[f]) / file.std_dev()[f]);
        ASSERT_EQ(rows[end - 1].ts, e.ts);
        ASSERT_EQ(predictor.predict(), runner.predict(x)) << "row " << end;
    }
    EXPECT_EQ(predictions, rows.size() - kWindow + 1);
}
TEST(ModelPredictor, SeesExactlyTheRowsOfTheTrainingData) { same_as_training(kAllDay); }
TEST(ModelPredictor, AlsoWhenTheHoursAreCut) {
    PredictorOptions o = kAllDay;
    ASSERT_TRUE(parse_time("09:32", o.from));
    ASSERT_TRUE(parse_time("09:39", o.to));
    same_as_training(o);
}

TEST(ModelPredictor, SaysWhenItCannotPredict) {
    Predictor predictor(row_model(), kAllDay);
    EXPECT_FALSE(predictor.ready());
    EXPECT_THROW((void)predictor.predict(), std::runtime_error);
    EXPECT_THROW(Predictor{ModelFile(make_model({20, 7, 16, 2}, 1).file())}, std::runtime_error);
}

// Neither the rows nor the network ask for memory. The book may do it now and then:
// it keeps prices far from the best one in a list that can grow. So a second book
// next to the predictor tells us how much of it is the book's.
TEST(ModelPredictor, TakesNoMemoryOfItsOwn) {
    Predictor predictor(row_model(), kAllDay);
    BookBuilder book(kAllDay.max_orders);
    std::uint64_t by_predictor = 0, by_book = 0, predictions = 0;
    for (const Event& e : events()) {
        const std::uint64_t a = g_memory_requests;
        book.apply(e);
        const std::uint64_t b = g_memory_requests;
        if (predictor.on_event(e)) ++predictions, (void)predictor.predict();
        by_book += b - a, by_predictor += g_memory_requests - b;
    }
    EXPECT_GT(predictions, 100U);
    EXPECT_GT(by_book, 0U) << "at least the book of this stock itself";
    EXPECT_EQ(by_predictor, by_book);
}

TEST(ModelPredictor, TheSignalIsTheExpectedMove) {
    const ModelFile file = row_model();
    PredictorOptions o = kAllDay;
    ASSERT_TRUE(parse_time("09:39", o.to));
    Predictor predictor(file, o);
    PriceMoveSignal signal(file, 50.0, o);  // half a cent
    const BookBuilder unused(16);
    double want = 0;
    std::size_t moves = 0;
    for (const Event& e : events()) {
        if (predictor.on_event(e)) {
            const auto p = predictor.predict();
            want = 50.0 * (double{p[0]} - double{p[2]});
            ++moves;
        }
        ASSERT_EQ(signal(e, unused), e.ts < o.to && predictor.open() ? want : 0.0);
    }
    EXPECT_GT(moves, 100U);
}
}  // namespace
