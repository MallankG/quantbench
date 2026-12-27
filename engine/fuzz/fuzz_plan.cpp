// Any bytes as a plan: it is refused with a reason, or it runs, and what we
// echo runs again as the same plan. With clang and -DQB_FUZZ=ON this is a
// libFuzzer program; test_query_fuzz.cpp feeds it without one.
#include "../tests/query_util.hpp"
#include "qb/query/engine.hpp"

using namespace qb::query;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const util::MemoryDb db = util::random_db(3);
    static const Catalog catalog = catalog_of(db);
    static Pool pool(1);
    try {
        const std::string_view text(reinterpret_cast<const char*>(data), size);
        const Plan plan = parse_plan_text(text, catalog);
        const nlohmann::json echo = to_json(plan);
        if (to_json(parse_plan(echo, catalog)) != echo) std::abort();
        const Result r =
            run(db, plan, pool, {.max_cells = 50'000, .max_time = std::chrono::milliseconds(500)});
        if (r.rows.size() > plan.limit) std::abort();
        (void)to_json(r, plan).dump();
    } catch (const Refusal&) {
    }
    return 0;
}
