#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace barony::content {

struct CloseFile {
    void operator()(std::FILE* f) const { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, CloseFile>;
enum class Theme { Base, Merry, Scarony };

// The project controls the root and metadata streams. Asset names are always
// relative to that root. No operation changes the working directory or writes.
class Root {
    std::string directory;
    std::vector<std::pair<std::string, std::string>> aliases;
public:
    bool configure(std::string path, std::string& error);
    bool loadAliases(std::FILE* input, std::string& error);
    File open(std::string_view name, Theme theme, std::string& error) const;
    const std::string& path() const { return directory; }
};

struct Result {
    std::uint32_t files = 0;
    std::uint64_t bytes = 0;
    std::string fingerprint;
    std::string error;
};

// Return false from the callback to cancel, e.g. on XMB quit. The caller
// owns the metadata stream. Supply the fingerprint from the workstation.
using Pump = bool (*)(void*, const Result&);
bool verify(const Root& root, std::FILE* manifest, std::string_view fingerprint,
            Result& result, Pump pump = nullptr, void* user = nullptr);

} // namespace barony::content
