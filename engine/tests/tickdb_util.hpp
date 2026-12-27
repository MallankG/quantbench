#pragma once
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace qb::test {

class TempDir {  // a fresh folder, gone when the test ends
public:
    TempDir() {
        path_ = (std::filesystem::temp_directory_path() / "qb-tickdb-XXXXXX").string();
        if (!::mkdtemp(path_.data())) throw std::runtime_error("no temporary folder");
    }
    ~TempDir() { std::filesystem::remove_all(path_); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    const std::string& path() const noexcept { return path_; }

private:
    std::string path_;
};

}  // namespace qb::test
