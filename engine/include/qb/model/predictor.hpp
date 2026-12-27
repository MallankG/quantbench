#pragma once
// From market events to a prediction. The rows are made by qb/flow/flow_rows.hpp,
// the same code that made the training data, so the model sees what it knows.
#include "qb/flow/flow_rows.hpp"
#include "qb/model/runner.hpp"

namespace qb::model {

// (raw - mean) / std in float, exactly as export.py does it.
inline void normalise(const ModelFile& file, std::span<const float> raw, float* out) noexcept {
    const std::size_t n = file.mean().size();
    for (std::size_t i = 0; i < raw.size(); ++i)
        out[i] = (raw[i] - file.mean()[i % n]) / file.std_dev()[i % n];
}

struct PredictorOptions {
    std::uint32_t every = kRowEvery;                    // book changes per row
    std::uint64_t from = 10 * 3600 * kNanos;            // the hours it was trained on
    std::uint64_t to = (15 * 3600 + 30 * 60) * kNanos;  // not included
    std::uint32_t max_orders = 1U << 18;                // resting at the same time

    // A made-up day has no opening auction to keep out, and may end before 10:00.
    static constexpr PredictorOptions made_up_day() noexcept { return {.from = 0}; }
};

// One stock. Feed it every event of the day, in order, from the first one on.
class Predictor {
public:
    explicit Predictor(const ModelFile& file, PredictorOptions options = {})
        : options_(options),
          window_(file.config().window),
          rows_(options.every),
          runner_(file),
          mean_(file.mean()),
          std_(file.std_dev()),
          history_(2 * window_ * kRowFeatures) {
        const auto names = row_feature_names();
        check(std::ranges::equal(file.features(), names),
              "this model does not read the rows of flow_rows.hpp");
        book_ = std::make_unique<BookBuilder>(options.max_orders);
    }

    // True when this event finished a row and there is something new to predict.
    // The network itself runs only in predict(), so skipping ahead is cheap.
    bool on_event(const Event& e) {
        book_->apply(e, [](const Quote&) {}, [&](const Trade& t) { rows_.trade(t); });
        open_ = book_->trading() && e.ts >= options_.from && e.ts < options_.to;
        // Before `from` the row maker already follows the book, as in training.
        if (!book_->trading() || e.ts >= options_.to) return false;
        bool finished = false;
        rows_.update(e.ts, read_depth(book_->book()), [&](const FlowRow& r) {
            if (r.ts < options_.from) return;
            remember(r);
            finished = ready();
        });
        return finished;
    }
    bool ready() const noexcept { return count_ >= window_; }  // a full window of rows
    bool open() const noexcept { return open_; }               // trading, and inside the hours
    std::uint64_t rows() const noexcept { return count_; }
    const BookBuilder& book() const noexcept { return *book_; }

    // The chances for the last full window: up, flat, down.
    Probabilities predict() {
        // Not check(): that would put its message together, in new memory, on every call.
        if (!ready())
            throw std::runtime_error("not enough rows yet: the model needs " +
                                     std::to_string(window_));
        return runner_.predict(
            std::span(history_).subspan(count_ % window_ * kRowFeatures, window_ * kRowFeatures));
    }

private:
    // Every row is stored twice, one window apart. So the last `window_` rows always
    // lie next to each other somewhere, and nothing ever has to be moved.
    void remember(const FlowRow& r) noexcept {
        float* first = &history_[count_ % window_ * kRowFeatures];
        for (std::size_t f = 0; f < kRowFeatures; ++f) first[f] = (r.x[f] - mean_[f]) / std_[f];
        std::copy_n(first, kRowFeatures, first + window_ * kRowFeatures);
        ++count_;
    }

    PredictorOptions options_;
    std::size_t window_;
    std::unique_ptr<BookBuilder> book_;
    RowMaker rows_;
    Runner<> runner_;
    std::vector<float> mean_, std_, history_;
    std::uint64_t count_ = 0;
    bool open_ = false;
};

// The same as a signal for the backtester: called after every event, it answers
// with the expected price move in price units (1/10000 dollar), plus = up.
class PriceMoveSignal {
public:
    // `move`: how far the price goes, in price units, when it goes up or down. The
    // model only gives chances, so the size has to come from the training days.
    PriceMoveSignal(const ModelFile& file, double move, PredictorOptions options = {})
        : predictor_(file, options), move_(move) {}

    // The backtester's own book cannot be used: it has taken in the event already,
    // and to know who started a trade we need the book from just before.
    double operator()(const Event& e, const BookBuilder&) {
        if (predictor_.on_event(e)) {
            const Probabilities p = predictor_.predict();
            expected_ = move_ * (double{p[0]} - double{p[2]});
        }
        return predictor_.open() ? expected_ : 0.0;
    }

private:
    Predictor predictor_;
    double move_, expected_ = 0;
};

}  // namespace qb::model
