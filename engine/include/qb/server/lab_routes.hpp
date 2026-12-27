#pragma once
// /price, /implied-vol, /backtest, /hedge and /predict: everything that computes.
#include <atomic>
#include <semaphore>

#include "qb/backtest/hedge.hpp"
#include "qb/model/predictor.hpp"
#include "qb/pricer/price_all.hpp"
#include "qb/server/api.hpp"

namespace qb::server {

// These answers cost up to about a second of one core, so only a few are worked on
// at a time. A visitor waits a little for a place, and then gets an honest "busy". Only
// a few may wait, because each of them holds one of the server's 8 threads, and the
// quick addresses need some too.
class Workshop {
public:
    template <class Work>
    json with_a_place(Work&& work) {
        if (!places_.try_acquire()) {
            const InLine me{waiting_};
            if (me.ahead >= 2 || !places_.try_acquire_for(std::chrono::seconds(8)))
                throw ApiError(503, "busy", "Many visitors at once. Please try again in a moment.");
        }
        const Leave leave{places_};
        try {
            return work();
        } catch (const PricerError& e) {
            throw ApiError(400, e.code, e.what());
        } catch (const backtest::BadRequest& e) {
            throw ApiError(400, e.code, e.what());
        }
    }

private:
    using Places = std::counting_semaphore<2>;
    struct Leave {
        Places& places;
        ~Leave() { places.release(); }
    };
    struct InLine {
        explicit InLine(std::atomic<int>& w) : waiting(w), ahead(w++) {}
        ~InLine() { --waiting; }
        std::atomic<int>& waiting;
        int ahead;
    };
    Places places_{2};
    std::atomic<int> waiting_{0};
};

namespace detail {

inline std::string text_of(const json& body, const char* name) {
    if (!body.is_object() || !body.contains(name) || !body[name].is_string())
        throw ApiError(400, "missing_key", std::string("The body needs \"") + name + "\" as text.");
    return body[name].get<std::string>();
}
inline auto scan_of(const Service& s, std::string day, std::string symbol) {
    return [&s, day = std::move(day), symbol = std::move(symbol)](auto&& f) {
        s.db.scan_events(day, symbol, f);
    };
}

inline json backtest_answer(const Service& s, const json& body) {
    const auto request = backtest::BacktestRequest::from_json(body);
    Params::check_place(s, request.day, request.symbol);
    return backtest::run_backtest(scan_of(s, request.day, request.symbol), request).to_json();
}

inline json hedge_answer(const Service& s, const json& body) {
    const auto request = backtest::HedgeRequest::from_json(body);
    if (!request.tape) return backtest::run_hedge(request).to_json();
    const std::string day = text_of(body, "day"), symbol = text_of(body, "symbol");
    Params::check_place(s, day, symbol);
    return backtest::run_hedge(request, {backtest::mid_prices(scan_of(s, day, symbol))}, {0})
        .to_json();
}

inline json predict_answer(const Service& s, const model::ModelFile& file, const json& body) {
    const std::string day = text_of(body, "day"), symbol = text_of(body, "symbol");
    Params::check_place(s, day, symbol);
    std::uint64_t until = 0;
    if (!parse_time(text_of(body, "time"), until))
        throw ApiError(400, "bad_value", "time must be a time such as 09:45:00.");
    model::Predictor predictor(file, model::PredictorOptions::made_up_day());
    for (TableCursor c(s.db.table(day, symbol, "events")); !c.done(); c.next()) {
        const Event e = event_at(c.columns(), c.row());
        if (e.ts >= until) break;
        predictor.on_event(e);
    }
    if (!predictor.ready())
        throw ApiError(400, "too_early",
                       "The model looks back over the last book changes, and there are not enough "
                       "yet. Choose a later time.");
    const auto start = std::chrono::steady_clock::now();
    const model::Probabilities p = predictor.predict();
    const std::chrono::duration<double, std::micro> took = std::chrono::steady_clock::now() - start;
    const le::Bbo now = predictor.book().bbo();
    return {{"probs", {{"up", p[0]}, {"flat", p[1]}, {"down", p[2]}}},
            {"micros", std::round(took.count())},
            {"rows", predictor.rows()},
            {"bid", now.bid / 10'000.0},
            {"ask", now.ask / 10'000.0},
            {"caveat",
             "The model learned from made-up days, and this is another made-up day. It says "
             "nothing about real prices."}};
}

}  // namespace detail

// `model` may be null: then /predict says that there is none.
inline void add_lab_routes(Api& api, Workshop& shop, const model::ModelFile* model) {
    const Service& s = api.service;
    api.post("/api/price", [&shop](const json& body) {
        return shop.with_a_place([&] { return answer_price(body); });
    });
    api.post("/api/implied-vol", [&shop](const json& body) {
        return shop.with_a_place([&] { return answer_implied_vol(body); });
    });
    api.post("/api/backtest", [&s, &shop](const json& body) {
        return shop.with_a_place([&] { return detail::backtest_answer(s, body); });
    });
    api.post("/api/hedge", [&s, &shop](const json& body) {
        return shop.with_a_place([&] { return detail::hedge_answer(s, body); });
    });
    api.post("/api/predict", [&s, &shop, model](const json& body) {
        if (!model) throw ApiError(404, "no_model", "This server was started without a model.");
        return shop.with_a_place([&] { return detail::predict_answer(s, *model, body); });
    });
}

}  // namespace qb::server
