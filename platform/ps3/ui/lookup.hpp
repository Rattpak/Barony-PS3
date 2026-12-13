#pragma once

#include <cstring>
#include <functional>
#include <string_view>
#include <unordered_map>

namespace barony::ui {
// Image and Text already own their immutable names. Keep only a numeric
// index and the same wrapper pointer that the residency pool uses. No view
// into a caller's temporary path or Text's shared formatting buffer survives.
template<class Resource>
using Lookup = std::unordered_multimap<std::size_t, Resource*>;

inline std::size_t keyHash(std::string_view key) {
    return std::hash<std::string_view>{}(key);
}

template<class Resource>
Resource* findCached(const Lookup<Resource>& cache, std::size_t hash, const char* key) {
    auto range = cache.equal_range(hash);
    for (auto it = range.first; it != range.second; ++it) {
        if (std::strcmp(it->second->getName(), key) == 0) return it->second;
    }
    return nullptr;
}
} // namespace barony::ui
