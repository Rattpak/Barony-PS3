// Exercise the actual PS3 FileIO branch and game JSON helper on Windows,
// backed only by in-memory slots. Optional argument is a private host save.
#include "src/files.hpp"
#include "src/json.hpp"
#include "platform/ps3/storage/device.hpp"
#include "platform/ps3/content/index.hpp"
#include "rapidjson/document.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

void printlog(const char*, ...) {}

namespace barony::storage::detail {
// The synthetic FileIO device runs synchronously. The separate native wait
// fixture exercises the threaded implementation and its LV2 reservation.
bool foregroundThread() noexcept { return false; }
bool startProfileWorker(void (*)()) noexcept { return false; }
bool joinProfileWorker() noexcept { return true; }

struct Memory final : Device {
    bool full = false;
    bool outOfMemory = false;
    bool failRead = false;
    Pair pair;
    Result fetch(Key, Pair& out) override {
        if (failRead) {
            failRead = false;
            throw std::bad_alloc();
        }
        out = pair;
        return Result::ok;
    }
    Result store(Key, unsigned index, const Bytes& value, bool mirror) override {
        if (full) return Result::noSpace;
        if (outOfMemory) return Result::noMemory;
        pair[index] = value;
        if (mirror) pair[1 - index] = value;
        return Result::ok;
    }
} media;
Device& device() { return media; }
}

struct Header {
    std::string cookie = "BARONYJSONSAVE";
    Sint32 version = 502, level = 1;
    Uint32 seed = 0x89abcdef, key = 0x80000000, hash = 0xf1234567;
    bool accept = true;
    bool serialize(FileInterface* f) {
        return f->property("magic_cookie", cookie) &&
            f->property("game_version", version) &&
            f->property("dungeon_lvl", level) &&
            f->property("mapseed", seed) &&
            f->property("gamekey", key) &&
            f->property("hash", hash) && accept;
    }
};

struct Bulk {
    std::string blob;
    bool serialize(FileInterface* f) { return f->property("blob", blob); }
};

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL profile IO line=%d\n", __LINE__); return 1; } } while (0)
int main(int argc, char** argv) {
    using namespace barony::storage;
    const auto name = std::string(profileRoot()) + "/savegames/savegame9.baronysave";
    const char* path = name.c_str();
    CHECK(!FileIO::open(path, "rb"));
    CHECK(!FileIO::open("/dev_usb000/BaronyData/config/config.json", "wb"));
    Header header;
    if (argc == 3 && !std::strcmp(argv[1], "--banks")) {
        // Read-only import of the archived game07 diagnostic pair into
        // the in-memory fixture. No files in the profile are modified.
        for (auto suffix : {"/savegames/savegame0.baronysave", "/config/config.json",
                "/savegames/scores.json", "/savegames/scores_multiplayer.json",
                "/savegames/achievements.json", "/savegames/compendium_progress.json",
                "/savegames/compendium_items.json", "/savegames/tutorial_scores.json"}) {
            const auto logical = std::string(profileRoot()) + suffix;
            const auto key = detail::keyOf(logical.c_str());
            CHECK(key < detail::keyCount);
            for (unsigned bank = 0; bank < 2; ++bank) {
                auto filename = std::string(argv[2]) + "/" + detail::bankName(key, bank).data();
                std::ifstream input(filename, std::ios::binary);
                CHECK(input);
                auto& record = detail::media.pair[bank];
                record.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
                CHECK(record.size() >= detail::headerSize);
            }
            Bytes bytes;
            std::time_t saved = 0;
            CHECK(read(logical.c_str(), bytes, saved) == Result::ok && saved > 0);
            rapidjson::Document doc;
            doc.Parse(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            CHECK(doc.IsObject() && !doc.HasParseError());
            if (!key) {
                Header savedHeader;
                CHECK(FileHelper::readProfile(logical.c_str(), savedHeader, saved));
                CHECK(savedHeader.cookie == "BARONYJSONSAVE" && savedHeader.version == 502);
                CHECK(savedHeader.level == 1 && savedHeader.key == 371970 && savedHeader.seed == 784521445);
                CHECK(savedHeader.hash == 2180157684u && saved == 1797106223);
                // Tear only the in-memory copy of the newer generation.
                // The fixture edits the medium outside the journal. Signal
                // that change as the native directory observer would.
                detail::media.pair[1].resize(17);
                detail::discardCachedReads();
                CHECK(FileHelper::readProfile(logical.c_str(), savedHeader, saved));
                CHECK(savedHeader.hash == 2180157684u && saved == 1797105890);
            } else CHECK(doc.HasMember("version"));
            detail::media.pair = {};
        }
        std::puts("PASS archived Debug profile, eight release paths and game07 slot recovery");
    }
    if (argc == 6) {
        barony::content::Root root;
        barony::content::Result result;
        std::string error;
        CHECK(root.configure(argv[2], error));
        barony::content::File manifest(std::fopen(argv[3], "rb"));
        CHECK(barony::content::loadIndex(root, manifest.get(), argv[4], result));
        std::ifstream aliases(argv[5], std::ios::binary);
        std::string row;
        unsigned resolved = 0;
        while (std::getline(aliases, row)) {
            const auto split = row.find('\t');
            CHECK(split != row.npos);
            const auto logical = root.path() + "//" + row.substr(0, split);
            const auto physical = root.path() + "/" + row.substr(split + 1);
            std::ifstream original(physical, std::ios::binary | std::ios::ate);
            auto* asset = FileIO::open(logical.c_str(), "rb");
            CHECK(asset && original && asset->size() == std::size_t(original.tellg()));
            CHECK(asset->tell() == 0 && asset->size() > 0);
            CHECK(static_cast<unsigned char>(asset->getc()) == original.seekg(0).get());
            CHECK(!asset->seek(-1, FileBase::SeekMode::SETEND));
            CHECK(static_cast<unsigned char>(asset->getc()) == original.seekg(-1, std::ios::end).get());
            CHECK(asset->eof());
            FileIO::close(asset);
            ++resolved;
        }
        CHECK(resolved == 74);
        std::printf("PASS indexed FilePS3 lengths and seek aliases=%u\n", resolved);
    }
    if (argc == 2 || argc == 6) {
        CHECK(FileHelper::readObject(argv[1], header));
        CHECK(header.cookie == "BARONYJSONSAVE" && header.version == 502);
        std::printf("PASS desktop header version=%d key=%u seed=%u hash=%u level=%d\n",
            header.version, header.key, header.seed, header.hash, header.level);
        auto* stream = FileIO::open(argv[1], "rb");
        CHECK(stream && stream->size() > 16);
        CHECK(!stream->seek(-1, FileBase::SeekMode::SETEND));
        CHECK(stream->getc() == '}' && stream->eof());
        CHECK(!stream->seek(0, FileBase::SeekMode::SET));
        CHECK(stream->getc() == '{');
        CHECK(stream->seek(-2, FileBase::SeekMode::ADD) != 0);
        FileIO::close(stream);
    }
    CHECK(FileHelper::writeProfile(path, header, 0x12345678));
    Header changed;
    changed.level = 77;
    const auto live = detail::media.pair;
    detail::media.failRead = true;
    // A successful commit has already reopened and verified the newest
    // record. The immediate JSON read must not touch the failing medium.
    CHECK(FileHelper::readObject(path, changed) && changed.level == header.level);
    CHECK(detail::media.failRead && detail::media.pair == live);
    detail::discardCachedReads();
    changed.level = 77;
    errno = 0;
    CHECK(!FileHelper::readObject(path, changed));
    CHECK(errno == ENOMEM);
    CHECK(!detail::media.failRead);
    CHECK(!FileHelper::writeProfile(path, changed, 9) && detail::media.pair == live);
    CHECK(erase(path) == Result::io && detail::media.pair == live);
    CHECK(FileHelper::readObject(path, changed) && changed.level == header.level);
    changed.level = 77;
    std::puts("PASS failed menu allocation preserves a live slot until a successful read");
    changed.accept = false;
    CHECK(!FileHelper::writeProfile(path, changed, 10));
    changed.accept = true;
    detail::media.full = true;
    errno = 0;
    CHECK(!FileHelper::writeProfile(path, changed, 20));
    CHECK(errno == ENOSPC);
    detail::media.full = false;
    detail::media.outOfMemory = true;
    errno = 0;
    CHECK(!FileHelper::writeProfile(path, changed, 21));
    CHECK(errno == ENOMEM && detail::media.pair == live);
    detail::media.outOfMemory = false;
    std::puts("PASS read and write ENOMEM distinct from disk full, previous save intact");
    std::time_t stamp = 0;
    CHECK(FileHelper::readProfile(path, changed, stamp));
    CHECK(stamp == 0x12345678 && header.seed == changed.seed && header.key == changed.key);
    CHECK(header.hash == changed.hash && header.level == changed.level);
    auto* bad = FileIO::open(path, "wb");
    CHECK(bad && bad->write("x", SIZE_MAX, 2) == 0);
    CHECK(!FileIO::finish(bad, true));
    CHECK(FileHelper::readProfile(path, changed, stamp) && stamp == 0x12345678);
    CHECK(erase(path) == Result::ok && !FileHelper::readProfile(path, changed, stamp));
    Bulk large{std::string(maxPayload - 256, 'Z')}, restored;
    CHECK(FileHelper::writeProfile(path, large, 902));
    CHECK(FileHelper::readProfile(path, restored, stamp) && stamp == 902 && restored.blob == large.blob);
    large.blob.resize(maxPayload + 1, '!');
    CHECK(!FileHelper::writeProfile(path, large, 903));
    restored.blob.clear();
    CHECK(FileHelper::readProfile(path, restored, stamp) && stamp == 902);
    CHECK(restored.blob == std::string(maxPayload - 256, 'Z'));
    std::puts("PASS near-limit JSON and rollback on oversize or failed commit");
    std::printf("PASS PS3 FileIO and JSON transaction\n");
    return 0;
}
