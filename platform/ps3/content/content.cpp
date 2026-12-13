#include "content.hpp"
#include "manifest.hpp"

#include <algorithm>
#include <cerrno>
#include <limits>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#else
#include <mbedtls/sha256.h>
#if defined(BARONY_CONTENT_POSIX_TEST)
#include <sys/stat.h>
#endif
#endif

namespace barony::content {
namespace {

constexpr std::size_t maxPath = 1023;
constexpr std::size_t maxAliases = 128;
constexpr std::size_t maxAliasPath = 255;
constexpr std::size_t blockSize = 32 * 1024;

bool fail(std::string& error, std::string message) {
    error = std::move(message);
    return false;
}

bool starts(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

bool safePath(std::string_view path) {
    if (path.empty() || path.size() > maxPath) return false;
    for (unsigned char c : path) {
        if (c < 32 || c == 127 || c == '\\' || c == ':') return false;
    }
    while (true) {
        const auto end = path.find('/');
        const auto part = path.substr(0, end);
        if (part.empty() || part.back() == ' ' || part.back() == '.') return false;
        if (end == path.npos) return true;
        path.remove_prefix(end + 1);
    }
}

bool allowed(std::string_view name) {
    if (!safePath(name)) return false;
    if (starts(name, "themes/merry/") || starts(name, "themes/scarony/")) {
        name.remove_prefix(name.find('/', 7) + 1);
        if (name == "preview.png") return true;
    }
    for (auto file : {"gamecontrollerdb.txt", "npcnames-female.txt", "npcnames-male.txt",
                      "playernames-female.txt", "playernames-male.txt"}) {
        if (name == file) return true;
    }
    if (name == "books/compiled_books.json" || name == "data/tutorial_scores.json") return false;
    auto dot = name.rfind('.');
    if (dot == name.npos) return false;
    for (auto ext : {".png", ".json", ".dat", ".lmp", ".vox", ".ogg", ".ogv", ".ttf", ".txt"}) {
        if (name.substr(dot) != ext) continue;
        for (auto dir : {"books/", "data/", "fonts/", "images/", "items/", "lang/",
                         "maps/", "models/", "music/", "sound/"}) {
            if (starts(name, dir)) return true;
        }
    }
    return false;
}

bool isTargetRoot(std::string_view path) {
    if (path == "/dev_hdd0/BaronyData") return true;
    if (path == "/dev_hdd0/game/BNYPS3001/USRDIR/BaronyData") return true;
    if (path == "/dev_hdd0/game/BNYPS3001-DATA/USRDIR/BaronyData") return true;
#if !defined(BARONY_PS3_STANDALONE)
    if (path == "/app_home/BaronyData") return true;
#endif
    return starts(path, "/dev_usb") && path.size() >= 11 &&
        path.substr(8, 3).find_first_not_of("0123456789") == path.npos &&
        path.substr(11) == "/BaronyData";
}

bool sameCaseFold(std::string_view a, std::string_view b) {
    auto fold = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [&](unsigned char x, unsigned char y) { return fold(x) == fold(y); });
}

enum class Line { Ok, Eof, Invalid };

Line readLine(std::FILE* input, std::string& line) {
    line.clear();
    for (;;) {
        int c = std::fgetc(input);
        if (c == EOF) return line.empty() && !std::ferror(input) ? Line::Eof : Line::Invalid;
        if (c == '\n') return Line::Ok;
        if (!c || c == '\r' || line.size() >= maxPath + 90) return Line::Invalid;
        line.push_back(static_cast<char>(c));
    }
}

bool digestSyntax(std::string_view s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}

template<class T>
bool decimal(std::string_view s, T& out) {
    if (s.empty() || (s.size() > 1 && s.front() == '0')) return false;
    out = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const T digit = c - '0';
        if (out > (std::numeric_limits<T>::max() - digit) / 10) return false;
        out = out * 10 + digit;
    }
    return true;
}

class Hash {
#if defined(_WIN32)
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE handle = nullptr;
#else
    mbedtls_sha256_context ctx;
#endif
public:
    Hash() {
#if !defined(_WIN32)
        mbedtls_sha256_init(&ctx);
#endif
    }
    Hash(const Hash&) = delete;
    Hash& operator=(const Hash&) = delete;
    ~Hash() {
#if defined(_WIN32)
        if (handle) BCryptDestroyHash(handle);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
#else
        mbedtls_sha256_free(&ctx);
#endif
    }
    bool start() {
#if defined(_WIN32)
        return BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
            BCryptCreateHash(algorithm, &handle, nullptr, 0, nullptr, 0, 0) == 0;
#else
        return mbedtls_sha256_starts_ret(&ctx, 0) == 0;
#endif
    }
    bool update(void* data, std::size_t n) {
        auto bytes = static_cast<unsigned char*>(data);
#if defined(_WIN32)
        return BCryptHashData(handle, bytes, static_cast<ULONG>(n), 0) == 0;
#else
        return mbedtls_sha256_update_ret(&ctx, bytes, n) == 0;
#endif
    }
    std::string finish() {
        unsigned char digest[32];
#if defined(_WIN32)
        if (BCryptFinishHash(handle, digest, sizeof(digest), 0) != 0) return {};
#else
        if (mbedtls_sha256_finish_ret(&ctx, digest) != 0) return {};
#endif
        static const char hex[] = "0123456789abcdef";
        std::string value;
        value.reserve(64);
        for (unsigned char byte : digest) {
            value += hex[byte >> 4];
            value += hex[byte & 15];
        }
        return value;
    }
};

// A host test root may be a second volume. Reject internal links before opening
// any data. Target devices are the explicit PS3 mounts selected by configure().
File openPhysical(const std::string& directory, const std::string& name, std::string& error) {
    const std::string path = directory + "/" + name;
    if (path.size() > maxPath) {
        error = "Content path too long: " + path;
        return {};
    }
#if defined(_WIN32)
    for (auto n = directory.size(); ; n = path.find('/', n + 1)) {
        DWORD attr = GetFileAttributesA(path.substr(0, n).c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            error = "Linked content path: " + path;
            return {};
        }
        if (n == path.npos) break;
    }
#elif defined(BARONY_CONTENT_POSIX_TEST)
    for (auto n = directory.size(); ; n = path.find('/', n + 1)) {
        struct stat attributes{};
        if (!lstat(path.substr(0, n).c_str(), &attributes) && S_ISLNK(attributes.st_mode)) {
            error = "Linked content path: " + path;
            return {};
        }
        if (n == path.npos) break;
    }
#endif
    File f(std::fopen(path.c_str(), "rb"));
    if (!f && errno != ENOENT) error = "Cannot read " + path + " (errno " + std::to_string(errno) + ")";
    return f;
}

} // namespace

bool Root::configure(std::string path, std::string& error) {
    directory.clear();
    aliases.clear();
    error.clear();
#if defined(_WIN32)
    std::replace(path.begin(), path.end(), '\\', '/');
#endif
    if (!path.empty() && path.back() == '/') path.pop_back();
    bool accepted = isTargetRoot(path);
#if defined(_WIN32)
    accepted = path.size() > 3 && path[1] == ':' && path[2] == '/' && safePath(path.substr(3));
#elif defined(BARONY_CONTENT_POSIX_TEST)
    accepted = accepted || (starts(path, "/tmp/") && safePath(path.substr(1)));
#endif
    if (!accepted) return fail(error, "Invalid content root: " + path);
    directory = std::move(path);
    return true;
}

bool Root::loadAliases(std::FILE* input, std::string& error) {
    error.clear();
    if (!input || directory.empty()) return fail(error, "Missing alias file or content root");
    decltype(aliases) next;
    std::string row;
    for (;;) {
        const auto line = readLine(input, row);
        if (line == Line::Eof) break;
        const auto tab = row.find('\t');
        if (line != Line::Ok || tab == row.npos || tab > maxAliasPath || next.size() >= maxAliases)
            return fail(error, "Malformed or oversized theme alias list");
        auto expected = row.substr(0, tab);
        auto actual = row.substr(tab + 1);
        if ((!starts(expected, "themes/merry/") && !starts(expected, "themes/scarony/")) ||
            !allowed(expected) || !allowed(actual) || expected == actual ||
            !sameCaseFold(expected, actual) || (!next.empty() && next.back().first >= expected))
            return fail(error, "Invalid theme case alias: " + expected);
        auto file = openPhysical(directory, actual, error);
        if (!file) return fail(error, "Missing alias target: " + directory + "/" + actual);
        next.emplace_back(std::move(expected), std::move(actual));
    }
    aliases.swap(next);
    return true;
}

File Root::open(std::string_view name, Theme theme, std::string& error) const {
    error.clear();
    if (directory.empty() || !allowed(name)) {
        error = "Missing root or invalid content path: " + std::string(name);
        return {};
    }
    if (theme != Theme::Base && !starts(name, "themes/")) {
        std::string overlay = theme == Theme::Merry ? "themes/merry/" : "themes/scarony/";
        overlay.append(name.data(), name.size());
        auto alias = std::lower_bound(aliases.begin(), aliases.end(), overlay,
            [](const auto& pair, const auto& key) { return pair.first < key; });
        const bool mapped = alias != aliases.end() && alias->first == overlay;
        const auto& selected = mapped ? alias->second : overlay;
        auto f = openPhysical(directory, selected, error);
        if (f || !error.empty()) return f;
        if (mapped) {
            error = "Missing alias target: " + directory + "/" + selected;
            return {};
        }
    }
    auto f = openPhysical(directory, std::string(name), error);
    if (!f && error.empty()) error = "Missing content: " + directory + "/" + std::string(name);
    return f;
}

bool detail::parse(const Root& root, std::FILE* manifest, std::string_view fingerprint,
                   Result& result, Record record, Pump pump, void* user) {
    result = {};
    auto& error = result.error;
    if (!manifest || root.path().empty()) return fail(error, "Missing content manifest or root");
    if (!digestSyntax(fingerprint)) return fail(error, "Missing workstation SHA-256");
    std::string row;
    if (readLine(manifest, row) != Line::Ok || !starts(row, "BARONY1 "))
        return fail(error, "Expected BARONY1 header");
    auto split = row.find(' ', 8);
    std::uint32_t count = 0;
    if (split == row.npos || !decimal(std::string_view(row).substr(8, split - 8), count) ||
        !count || row.substr(split + 1) != fingerprint)
        return fail(error, "Invalid record count or wrong workstation fingerprint");
    Hash body;
    if (!body.start()) return fail(error, "Cannot initialize SHA-256");
    unsigned char block[blockSize];
    std::string previous;
    while (result.files < count) {
        if (readLine(manifest, row) != Line::Ok || row.size() < 68 || row[64] != ' ' ||
            !digestSyntax(std::string_view(row).substr(0, 64)))
            return fail(error, "Invalid manifest record " + std::to_string(result.files));
        split = row.find(' ', 65);
        std::uint64_t size;
        if (split == row.npos || !decimal(std::string_view(row).substr(65, split - 65), size))
            return fail(error, "Invalid size in manifest record " + std::to_string(result.files));
        auto name = row.substr(split + 1);
        if (previous >= name) return fail(error, "Duplicate or out-of-order path: " + name);
        previous = name;
        row += '\n';
        if (!body.update(row.data(), row.size())) return fail(error, "Manifest SHA-256 update failed");
        if (record) {
            if (!allowed(name) || !record(user, name, size))
                return fail(error, "Invalid or oversized index entry: " + name);
            ++result.files;
            result.bytes += size;
            continue;
        }
        auto file = root.open(name, Theme::Base, error);
        if (!file) return false;
        Hash hash;
        if (!hash.start()) return fail(error, "Cannot initialize file SHA-256");
        std::uint64_t actual = 0;
        for (;;) {
            if (pump && !pump(user, result)) return fail(error, "Cancelled at " + name);
            const auto n = std::fread(block, 1, sizeof(block), file.get());
            if (std::ferror(file.get())) return fail(error, "Read error: " + name);
            if (!n) break;
            actual += n;
            result.bytes += n;
            if (actual > size) break;
            if (!hash.update(block, n)) return fail(error, "SHA-256 update failed: " + name);
        }
        if (actual != size)
            return fail(error, name + " expected " + std::to_string(size) + " bytes, observed " +
                        (actual > size ? "at least " : "") + std::to_string(actual));
        const auto digest = hash.finish();
        if (digest != row.substr(0, 64))
            return fail(error, name + " SHA-256 expected " + row.substr(0, 64) + ", observed " + digest);
        ++result.files;
    }
    if (readLine(manifest, row) != Line::Eof) return fail(error, "Unexpected trailing manifest data");
    result.fingerprint = body.finish();
    if (result.fingerprint != fingerprint) return fail(error, "Manifest body SHA-256 mismatch");
    return true;
}

bool verify(const Root& root, std::FILE* manifest, std::string_view fingerprint,
            Result& result, Pump pump, void* user) {
    return detail::parse(root, manifest, fingerprint, result, nullptr, pump, user);
}

} // namespace barony::content
