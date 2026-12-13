#include "content.hpp"
#include <cstring>

using namespace barony::content;

namespace {
int failed(const std::string& error) {
    std::fprintf(stderr, "FAIL %s\n", error.c_str());
    return 1;
}

bool cancel(void*, const Result&) {
    return false;
}

bool sameContents(std::FILE* first, std::FILE* second) {
    char a[4096], b[4096];
    while (true) {
        auto n = std::fread(a, 1, sizeof(a), first);
        if (n != std::fread(b, 1, sizeof(b), second) || std::memcmp(a, b, n)) return false;
        if (!n) return std::feof(first) && std::feof(second);
    }
}
}

int main(int argc, char** argv) {
    if (argc < 4 || argc > 5) {
        std::fprintf(stderr, "Usage: check-content ROOT MANIFEST FINGERPRINT [ALIASES|--cancel]\n");
        return 2;
    }
    Root root;
    Result result;
    std::string error;
    if (!root.configure(argv[1], error)) return failed(error);
    File manifest(std::fopen(argv[2], "rb"));
    const bool cancelling = argc == 5 && !std::strcmp(argv[4], "--cancel");
    if (!verify(root, manifest.get(), argv[3], result, cancelling ? cancel : nullptr))
        return failed(result.error);
    manifest.reset();

    unsigned checks = 0;
    if (argc == 5) {
        File aliases(std::fopen(argv[4], "rb"));
        if (!root.loadAliases(aliases.get(), error)) return failed(error);
        std::rewind(aliases.get());
        char row[1024];
        while (std::fgets(row, sizeof(row), aliases.get())) {
            auto tab = std::strchr(row, '\t');
            if (!tab) return failed("Invalid alias");
            *tab++ = 0;
            tab[std::strcspn(tab, "\n")] = 0;
            const std::string expected(row);
            const auto theme = expected.find("themes/merry/") == 0 ? Theme::Merry : Theme::Scarony;
            auto logical = expected.substr(expected.find('/', 7) + 1);
            auto resolved = root.open(logical, theme, error);
            if (!resolved) return failed(error);
            auto raw = root.open(tab, Theme::Base, error);
            if (!raw) return failed(error);
            if (!sameContents(resolved.get(), raw.get())) return failed("Wrong alias data: " + logical);
            ++checks;
        }
        if (std::ferror(aliases.get())) return failed("Alias read failed");
    }
    std::printf("PASS files=%u bytes=%llu sha256=%s aliases=%u\n", unsigned(result.files),
                static_cast<unsigned long long>(result.bytes), result.fingerprint.c_str(), checks);
    return 0;
}
