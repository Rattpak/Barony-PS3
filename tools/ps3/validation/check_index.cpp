#include "index.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>

using namespace barony::content;

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL index line=%d\n", __LINE__); return 1; } } while (0)

namespace {
bool synthetic(const Root& root, const std::string& body, const std::string& sha) {
    File stream(std::tmpfile());
    if (!stream) return false;
    const auto manifest = "BARONY1 " + std::to_string(std::count(body.begin(), body.end(), '\n'))
        + " " + sha + "\n" + body;
    if (std::fwrite(manifest.data(), 1, manifest.size(), stream.get()) != manifest.size()) return false;
    std::rewind(stream.get());
    Result result;
    return loadIndex(root, stream.get(), sha, result);
}
} // namespace

int main(int argc, char** argv) {
    CHECK(argc == 2 || argc == 5);
    Root root;
    std::string error;
    CHECK(root.configure(argv[1], error));
    const auto path = root.path() + "/images/A.png";
    const std::string prefix = std::string(64, '0') + " 1 ";
    const std::string row = prefix + "images/A.png\n";
    const std::string sha = "319aead239d9bee0f77eaab3f0b3603b93293905d6900c8e82edd9e736139654";
    CHECK(synthetic(root, row, sha));
    char result[1024];
    uint32_t size = 0;
    CHECK(barony_lookup(path.c_str(), result, sizeof(result), &size) == BARONY_FILE);
    CHECK(result == path && size == 1);
    CHECK(barony_lookup(result, result, sizeof(result), nullptr) == BARONY_FILE && result == path);
    CHECK(barony_lookup(result, result, path.size(), nullptr) == BARONY_MISSING && result == path);
    CHECK(barony_lookup((path + "/").c_str(), nullptr, 0, nullptr) == BARONY_MISSING);
    CHECK(barony_lookup(root.path().c_str(), result, sizeof(result), nullptr) == BARONY_DIRECTORY);
    CHECK(result == root.path());
    for (auto outside : {"_backup/images/A.png", "2", ".test", "-profile"}) {
        CHECK(barony_lookup((root.path() + outside).c_str(), nullptr, 0, nullptr) == BARONY_OUTSIDE);
    }
    for (auto missing : {"/image/A.png", "/images/../images/A.png", "/images/./A.png",
            "/images/A.png/next", "/images/B.png", "/images\\A.png", "/unknown"}) {
        CHECK(barony_lookup((root.path() + missing).c_str(), nullptr, 0, nullptr) == BARONY_MISSING);
    }
    CHECK(!synthetic(root, row + prefix + "images/a.png\n",
        "be4a412c1f888c09dab683b0ce5b0e5e40fac8e1a90c59616476bc3c4f1d900a"));
    CHECK(!synthetic(root, prefix + "images/../bad.png\n",
        "41d1498268ba13aa06bb8e66706a4dc6ff843c0d8e4de3db43dd876b16a80cb8"));
    CHECK(!synthetic(root, row + prefix + "images/B.png\n", sha));
    CHECK(!synthetic(root, row.substr(0, row.size() - 1), sha));
    CHECK(barony_lookup(path.c_str(), nullptr, 0, nullptr) == BARONY_OUTSIDE);
    std::puts("PASS synthetic metadata, malformed records, paths and invalidation");
    if (argc == 2) return 0;
    File manifest(std::fopen(argv[2], "rb"));
    Result loaded;
    CHECK(loadIndex(root, manifest.get(), argv[3], loaded));
    CHECK(loaded.files == 13872 && loaded.bytes == 797552597);
    std::ifstream rows(argv[2], std::ios::binary);
    std::string line;
    CHECK(std::getline(rows, line));
    unsigned files = 0, aliases = 0;
    std::set<std::string> directories;
    while (std::getline(rows, line)) {
        const auto split = line.find(' ', 65);
        const auto expected = line.substr(split + 1);
        auto requested = expected;
        for (auto& c : requested) if (c >= 'a' && c <= 'z') c -= ('a' - 'A');
        const auto full = root.path() + "//" + requested;
        CHECK(barony_lookup(full.c_str(), result, sizeof(result), &size) == BARONY_FILE);
        CHECK(result == root.path() + "/" + expected && size == std::strtoul(line.c_str() + 65, nullptr, 10));
        for (auto i = expected.find('/'); i != expected.npos; i = expected.find('/', i + 1)) {
            const auto dir = expected.substr(0, i);
            if (!directories.insert(dir).second) continue;
            const auto request = root.path() + "///" + requested.substr(0, i) + "/";
            CHECK(barony_lookup(request.c_str(), result, sizeof(result), nullptr) == BARONY_DIRECTORY);
            CHECK(result == root.path() + "/" + dir);
        }
        ++files;
    }
    CHECK(files == loaded.files);
    std::ifstream mapping(argv[4], std::ios::binary);
    while (std::getline(mapping, line)) {
        const auto split = line.find('\t');
        CHECK(split != std::string::npos);
        auto request = root.path() + "//" + line.substr(0, split);
        resolve(request);
        CHECK(request == root.path() + "/" + line.substr(split + 1));
        ++aliases;
    }
    CHECK(aliases == 74 && directories.size() == 311);
    resetIndex();
    CHECK(barony_lookup(path.c_str(), nullptr, 0, nullptr) == BARONY_OUTSIDE);
    std::printf("PASS indexed files=%u directories=%zu aliases=%u\n", files, directories.size(), aliases);
    return 0;
}
