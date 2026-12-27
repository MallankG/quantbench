#pragma once
// The frame around every address of the server: limits, checks, JSON in and out.
//
// To add addresses, write one header with a function `void add_..._routes(Api&)`
// that calls get() and post(), and call it in apps/qb_server.cpp. A handler
// returns JSON, and throws ApiError (or query::Refusal) to say no.
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>

#include "httplib.h"
#include "qb/query/describe.hpp"
#include "qb/query/engine.hpp"
#include "qb/tickdb/database.hpp"

namespace qb::server {

using nlohmann::json;

struct ApiError : std::runtime_error {
    ApiError(int s, std::string c, const std::string& message)
        : std::runtime_error(message), status(s), code(std::move(c)) {}
    int status;
    std::string code;
};

// What the handlers work with. Read-only after the start, so it needs no locks.
struct Service {
    Service(const std::string& folder, unsigned threads)
        : db(folder), catalog(query::catalog_of(db)), pool(threads) {
        limits.threads = threads;
        limits.max_rows_scanned = 50'000'000;
        limits.max_cells = 100'000;  // up to some 30 MB, and 8 visitors can ask at once
        limits.max_time = std::chrono::milliseconds(2'000);
        if (catalog.days.empty())
            throw std::runtime_error("the database in " + folder + " has no days");
    }
    query::Result run(const query::Plan& plan) const { return query::run(db, plan, pool, limits); }

    Database db;
    query::Catalog catalog;
    mutable query::Pool pool;
    query::RunOptions limits;
    json questions = json::array();  // for /ask
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
};

// The part of an address after the question mark.
class Params {
public:
    Params(const httplib::Request& request, const Service& service)
        : request_(request), service_(service) {}

    std::string text(const std::string& name) const {
        if (!request_.has_param(name))
            throw ApiError(400, "missing_key", "The address needs ?" + name + "=...");
        return request_.get_param_value(name);
    }
    std::string text(const std::string& name, const std::string& fallback) const {
        return request_.has_param(name) ? request_.get_param_value(name) : fallback;
    }
    std::uint64_t number(const std::string& name, std::uint64_t fallback, std::uint64_t low,
                         std::uint64_t high) const {
        const std::string s = text(name, std::to_string(fallback));
        std::uint64_t v = 0;
        const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (error != std::errc{} || end != s.data() + s.size() || v < low || v > high)
            throw ApiError(400, "bad_value",
                           name + " must be a whole number from " + std::to_string(low) + " to " +
                               std::to_string(high) + ".");
        return v;
    }
    std::uint64_t time(const std::string& name) const {
        std::uint64_t ns = 0;
        if (!parse_time(text(name), ns))
            throw ApiError(400, "bad_value", name + " must be a time such as 09:45:00.");
        return ns;
    }
    // Only names that exist get through, so they are safe to use in a lookup.
    std::pair<std::string, std::string> day_and_symbol() const {
        std::string day = text("day"), symbol = text("symbol");
        check_place(service_, day, symbol);
        return {std::move(day), std::move(symbol)};
    }
    static void check_place(const Service& s, const std::string& day, const std::string& symbol) {
        const auto at = s.catalog.symbols.find(day);
        if (at == s.catalog.symbols.end())
            query::detail::unknown("unknown_day", "day", day, s.catalog.days);
        if (!s.catalog.has(day, symbol))
            query::detail::unknown("unknown_symbol", "symbol", symbol, at->second);
    }

private:
    const httplib::Request& request_;
    const Service& service_;
};

class Api {
public:
    static constexpr std::size_t kMaxBody = 64 * 1024;
    // A little too much is read and thrown away: a visitor who is still sending
    // would not see our answer. Of a lot too much, nothing more is read.
    static constexpr std::size_t kMaxRead = 16 * kMaxBody;

    Api(httplib::Server& server, const Service& s) : service(s), server_(server) {
        // One request per connection. The server in front of us does the waiting
        // for slow visitors, and an idle connection would hold one of our few
        // threads. It also means that the rest of a body that we did not want to
        // read can never be taken for the next request.
        server_.set_keep_alive_max_count(1);
        server_.new_task_queue = [] { return new httplib::ThreadPool(kThreads, kWaiting); };
        server_.set_read_timeout(5);
        server_.set_write_timeout(5);
        server_.set_payload_max_length(kMaxBody);
        server_.set_default_headers(
            {{"X-Content-Type-Options", "nosniff"},
             {"Content-Security-Policy", "default-src 'none'; frame-ancestors 'none'"},
             {"Referrer-Policy", "no-referrer"},
             {"Cache-Control", "no-store"}});
        server_.set_pre_routing_handler([](const httplib::Request& request,
                                           httplib::Response& response) {
            if (request.method != "GET" && request.method != "HEAD" && request.method != "POST") {
                response.set_header("Allow", "GET, HEAD, POST");
                refuse(response, 405, "bad_method", "Use GET or POST.");
                return httplib::Server::HandlerResponse::Handled;
            }
            if (request.get_header_value_u64("Content-Length") > kMaxRead) {
                too_large(response);
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        server_.set_exception_handler(
            [](const httplib::Request& request, httplib::Response& response, std::exception_ptr e) {
                answer(request, response, [&]() -> json { std::rethrow_exception(e); });
            });
        // What the library itself refuses, such as an address nobody added.
        server_.set_error_handler([](const httplib::Request&, httplib::Response& response) {
            if (!response.body.empty()) return;
            if (response.status == 404)
                refuse(response, 404, "not_found", "There is nothing at this address.");
            else
                refuse(response, response.status, "bad_request",
                       "The server could not read this request.");
        });
    }

    // handler: json(const Params&)
    template <class Handler>
    void get(const std::string& path, Handler handler) {
        server_.Get(
            path, [this, handler](const httplib::Request& request, httplib::Response& response) {
                answer(request, response, [&] { return handler(Params(request, service)); });
            });
    }
    // handler: json(const json& body)
    template <class Handler>
    void post(const std::string& path, Handler handler) {
        post_text(path, [handler](const std::string& body) {
            const json j = json::parse(body, nullptr, false);
            if (j.is_discarded()) throw ApiError(400, "bad_json", "This is not valid JSON.");
            return handler(j);
        });
    }
    // Call this last: every other POST gets a 404 without its body being read.
    void finish() {
        server_.Post(".*", [](const httplib::Request&, httplib::Response& response,
                              const httplib::ContentReader&) {
            refuse(response, 404, "not_found", "There is nothing at this address.");
        });
    }

    const Service& service;

private:
    static constexpr std::size_t kThreads = 8, kWaiting = 64;

    // Reads the body itself. The library's own limit does not cover a body that
    // comes in pieces without saying how long it is ("chunked").
    template <class Handler>
    void post_text(const std::string& path, Handler handler) {
        server_.Post(path, [handler](const httplib::Request& request, httplib::Response& response,
                                     const httplib::ContentReader& read) {
            if (request.is_multipart_form_data())
                return refuse(response, 400, "bad_json", "Send JSON, not a form.");
            std::string body;
            std::size_t size = 0;
            const bool complete = read([&](const char* data, std::size_t n) {
                size += n;
                if (size <= kMaxBody) body.append(data, n);
                return size <= kMaxRead;
            });
            if (size > kMaxBody || response.status == 413) return too_large(response);
            if (!complete)
                return refuse(response, 400, "bad_request", "The body did not arrive completely.");
            answer(request, response, [&] { return handler(body); });
        });
    }

    static void send(httplib::Response& response, int status, const json& j) {
        response.status = status;
        // Text that is not valid UTF-8 can come in with a request and must not stop the answer.
        response.set_content(j.dump(-1, ' ', false, json::error_handler_t::replace),
                             "application/json");
    }
    static void refuse(httplib::Response& response, int status, const std::string& code,
                       const std::string& message) {
        send(response, status, {{"error", {{"code", code}, {"message", message}}}});
    }
    static void too_large(httplib::Response& response) {
        refuse(response, 413, "too_large", "The body may have at most 64 KB.");
    }
    template <class Work>
    static void answer(const httplib::Request& request, httplib::Response& response, Work&& work) {
        try {
            send(response, 200, work());
        } catch (const ApiError& e) {
            refuse(response, e.status, e.code, e.what());
        } catch (const query::Refusal& e) {
            send(response, 400, to_json(e));
        } catch (const std::exception& e) {  // our fault: the details go to the log only
            std::cerr << request.method << ' ' << request.path << ": " << e.what() << std::endl;
            refuse(response, 500, "internal", "Something went wrong in the server.");
        }
    }

    httplib::Server& server_;
};

}  // namespace qb::server
