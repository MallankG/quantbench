// libFuzzer: any bytes -> the model loader. It must accept or refuse, never crash,
// read outside the file, or ask for memory that the file does not pay for. What it
// accepts must run.
#include "qb/model/made_up.hpp"
#include "qb/model/runner.hpp"

namespace {
using namespace qb::model;

// Random bytes almost never form a valid header. So half of the inputs are a
// small good file with a few places changed.
std::vector<std::uint8_t> damaged(const std::uint8_t* data, std::size_t size) {
    static const std::vector<std::uint8_t> good = make_model({4, 2, 4, 1}, 1).file();
    std::vector<std::uint8_t> file = good;
    for (std::size_t i = 0; i + 3 <= size; i += 3) {
        const std::size_t at = (data[i] | std::size_t{data[i + 1]} << 8) % file.size();
        file[at] = data[i + 2];
    }
    return file;
}
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) return 0;
    const std::vector<std::uint8_t> bytes = data[0] % 2
                                                ? damaged(data + 1, size - 1)
                                                : std::vector<std::uint8_t>(data + 1, data + size);
    try {
        const ModelFile file(bytes);
        Runner<> runner(file);
        (void)runner.predict(std::vector<float>(runner.input_size(), 0.5F));
    } catch (const std::exception&) {  // refused, with a reason
    }
    return 0;
}
