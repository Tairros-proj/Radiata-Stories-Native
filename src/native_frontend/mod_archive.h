#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace radiata::frontend {
// Immutable file snapshot. No ZIP member name is ever a host filesystem path.
// Exact, case-sensitive lookups; invalid archives and missing entries throw.
class ModArchive {
public:
    explicit ModArchive(const std::filesystem::path& zip);
    ~ModArchive();
    std::vector<uint8_t> read(const std::string& entry)const;
private:
    struct Reader;
    std::unique_ptr<Reader> reader_;
};
}
