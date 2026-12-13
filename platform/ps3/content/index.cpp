#include "index.hpp"
#include "index.h"
#include "manifest.hpp"

#include <cstring>
#include <limits>
#include <new>

namespace {
using namespace barony::content;

// Fixed caps bound allocations even while reading untrusted metadata.
// The reference installation uses 14,183 entries and 599,056 path bytes.
constexpr std::size_t slots = 32768;
constexpr std::size_t maxNames = 640 * 1024;
constexpr std::uint32_t directory = UINT32_MAX;

unsigned char fold(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

struct Entry {
    std::uint32_t offset; // one-based, with zero reserved for empty
    std::uint32_t size;
};

struct Index {
    std::string root;
    std::vector<char> names;
    std::vector<Entry> table;
    std::size_t used = 0;

    explicit Index(const Root& r) : root(r.path()), table(slots) {
        names.reserve(maxNames);
    }

    const char* name(const Entry& e) const { return names.data() + (e.offset - 1); }

    std::size_t find(std::string_view path) const {
        std::uint32_t hash = 2166136261u;
        for (unsigned char c : path) hash = (hash ^ fold(c)) * 16777619u;
        auto i = hash % slots;
        while (table[i].offset) {
            const char* actual = name(table[i]);
            std::size_t j = 0;
            while (j < path.size() && actual[j] && fold(actual[j]) == fold(path[j])) ++j;
            if (j == path.size() && !actual[j]) break;
            i = (i + 1) % slots;
        }
        return i;
    }

    bool insert(std::string_view path, std::uint32_t size) {
        auto& e = table[find(path)];
        if (e.offset) return size == directory && e.size == directory && path == name(e);
        if (used >= slots / 2 || names.size() + path.size() + 1 > maxNames) return false;
        e.offset = static_cast<std::uint32_t>(names.size() + 1);
        e.size = size;
        names.insert(names.end(), path.begin(), path.end());
        names.push_back(0);
        ++used;
        return true;
    }

    static bool record(void* state, std::string_view path, std::uint64_t bytes) {
        auto& index = *static_cast<Index*>(state);
        if (bytes > INT32_MAX || index.root.size() + path.size() + 1 >= 1024) return false;
        for (auto slash = path.find('/'); slash != path.npos; slash = path.find('/', slash + 1)) {
            if (!index.insert(path.substr(0, slash), directory)) return false;
        }
        return index.insert(path, static_cast<std::uint32_t>(bytes));
    }

    BaronyPath lookup(std::string_view input, char* out, std::size_t cap, std::uint32_t* size) const {
        if (input.substr(0, root.size()) != root) return BARONY_OUTSIDE;
        input.remove_prefix(root.size());
        if (!input.empty() && input.front() != '/') return BARONY_OUTSIDE;

        // The upstream mount string often ends in '/' before another path
        // separator is appended. Do not collapse '..' or partial path names.
        char relative[1024];
        std::size_t n = 0;
        for (char c : input) {
            if (c == '/' && (!n || relative[n - 1] == '/')) continue;
            if (n == sizeof(relative)) return BARONY_MISSING;
            relative[n++] = c;
        }
        const bool trailing = n && relative[n - 1] == '/';
        if (trailing) --n;
        const char* actual = nullptr;
        auto bytes = directory;
        if (n) {
            const auto& e = table[find({relative, n})];
            if (!e.offset || (trailing && e.size != directory)) return BARONY_MISSING;
            actual = name(e);
            bytes = e.size;
        }
        if (out) {
            const auto length = root.size() + (n ? n + 1 : 0);
            if (cap <= length) return BARONY_MISSING;
            std::memcpy(out, root.data(), root.size());
            if (n) {
                out[root.size()] = '/';
                std::memcpy(out + root.size() + 1, actual, n);
            }
            out[length] = '\0';
        }
        if (size) *size = bytes == directory ? 0 : bytes;
        return bytes == directory ? BARONY_DIRECTORY : BARONY_FILE;
    }
};

std::unique_ptr<const Index> active;
} // namespace

namespace barony::content {
bool loadIndex(const Root& root, std::FILE* manifest, std::string_view fingerprint, Result& result) {
    resetIndex();
    try {
        auto next = std::make_unique<Index>(root);
        if (!detail::parse(root, manifest, fingerprint, result, Index::record, nullptr, next.get()))
            return false;
        active = std::move(next);
        return true;
    } catch (const std::bad_alloc&) {
        result.error = "Insufficient memory for content index";
        return false;
    }
}

void resetIndex() { active.reset(); }
} // namespace barony::content

extern "C" BaronyPath barony_lookup(const char* path, char* resolved, size_t cap, uint32_t* size) {
    if (!active || !path) return BARONY_OUTSIDE;
    return active->lookup(path, resolved, cap, size);
}
