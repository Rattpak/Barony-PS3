#include "native_game.hpp"
#include "device.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>

using namespace barony::storage;
using namespace barony::storage::detail;
namespace {
unsigned checks = 0;
void check(bool pass, int line) {
    if (!pass) {
        std::printf("FAIL storage line=%d\n", line);
        std::exit(1);
    }
    ++checks;
}
#define CHECK(expr) check((expr), __LINE__)

class MemoryDevice final : public Device {
public:
    Pair disk;
    enum class Fault { none, noSpace, readError, interrupted, badWrite, partialErase } fault{};
    Result fetch(Key, Pair& pair) override {
        if (fault == Fault::readError) return Result::io;
        pair = disk;
        return Result::ok;
    }
    Result store(Key, unsigned bank, const Bytes& bytes, bool mirror) override {
        if (fault == Fault::noSpace) return Result::noSpace;
        disk[bank] = bytes;
        if (fault == Fault::interrupted) {
            disk[bank].resize(bytes.size() / 2);
            return Result::io;
        }
        if (fault == Fault::badWrite) disk[bank].back() ^= 0x01;
        if (mirror && fault == Fault::partialErase) return Result::io;
        if (mirror) disk[1 - bank] = bytes;
        return Result::ok;
    }
};

void names() {
    const std::string root(profileRoot());
    CHECK(!managed(nullptr));
    CHECK(!managed(""));
    for (const auto* suffix : {"/../config/config.json", "/savegames/../config/config.json",
            "/savegames/savegame-1.baronysave", "/savegames/savegame00.baronysave",
            "/savegames/savegame100.baronysave", "/savegames/savegame1.baronysave/..",
            "/savegames/savegame1.baronysave.OLD", "x/config/config.json",
            "/config\\config.json", "/log.txt", "/savegames/scores.json.NEW"}) {
        CHECK(!managed((root + suffix).c_str()));
    }
    std::set<std::string> physical;
    for (Key k = 0; k < keyCount; ++k) {
        for (unsigned bank = 0; bank < 2; ++bank) {
            auto name = bankName(k, bank);
            CHECK(std::strlen(name.data()) <= 12);
            CHECK(physical.emplace(name.data()).second);
        }
        if (k < 200) {
            auto name = root + "/savegames/savegame" + std::to_string(k % 100) +
                (k < 100 ? "" : "_mp") + ".baronysave";
            CHECK(keyOf(name.c_str()) == k);
        }
    }
    CHECK(keyOf((root + "/config/config.json").c_str()) == 200);
    CHECK(keyOf((root + "/savegames/scores.json").c_str()) == 201);
    CHECK(keyOf((root + "/savegames/scores_multiplayer.json").c_str()) == 202);
    CHECK(keyOf((root + "/savegames/achievements.json").c_str()) == 203);
    CHECK(bankName(badKey, 0)[0] == 0);
}

void recover() {
    MemoryDevice dev;
    Journal journal{dev};
    const Bytes first{'{','"','i','"',':','1','}'}, second{'{','"','i','"',':','2','}'};
    Bytes data;
    std::time_t time = 0;
    CHECK(journal.load(9, data, time) == Result::missing);
    CHECK(journal.commit(9, nullptr, 0) == Result::ok);
    dev.fault = MemoryDevice::Fault::interrupted;
    CHECK(journal.commit(9, &first, 1) == Result::io);
    CHECK(journal.load(9, data, time) == Result::corrupt);
    dev.fault = MemoryDevice::Fault::none;
    CHECK(journal.commit(9, &second, 2) == Result::ok);
    CHECK(journal.load(9, data, time) == Result::ok && data == second);
    dev.disk = {};
    data.clear();
    CHECK(journal.commit(badKey, &first, 1) == Result::invalidPath);
    CHECK(journal.commit(9, &data, 1) == Result::invalidSize);
    CHECK(journal.commit(9, &first, 0x12345678) == Result::ok);
    auto& raw = dev.disk[0];
    CHECK(raw.size() == headerSize + first.size());
    const unsigned char prefix[] = {'B','N','Y','1',9,0,0,0,1,0,0,0,
        0x78,0x56,0x34,0x12,0,0,0,0,7,0,0,0};
    CHECK(!std::memcmp(raw.data(), prefix, sizeof(prefix)));
    CHECK(std::equal(first.begin(), first.end(), raw.begin() + headerSize));
    CHECK(journal.load(8, data, time) == Result::wrongOwner);
    CHECK(journal.load(9, data, time) == Result::ok && data == first && time == 0x12345678);
    const auto original = dev.disk;
    dev.fault = MemoryDevice::Fault::noSpace;
    CHECK(journal.commit(9, &second, 2) == Result::noSpace && dev.disk == original);
    dev.fault = MemoryDevice::Fault::readError;
    CHECK(journal.commit(9, &second, 2) == Result::io && dev.disk == original);
    dev.fault = MemoryDevice::Fault::interrupted;
    CHECK(journal.commit(9, &second, 2) == Result::io);
    CHECK(journal.load(9, data, time) == Result::ok && data == first);
    dev.fault = MemoryDevice::Fault::badWrite;
    CHECK(journal.commit(9, &second, 2) == Result::verification);
    CHECK(journal.load(9, data, time) == Result::ok && data == first);
    dev.fault = MemoryDevice::Fault::none;
    CHECK(journal.commit(9, &second, 2) == Result::ok);
    Journal cold{dev};
    CHECK(cold.load(9, data, time) == Result::ok && data == second && time == 2);
    const auto valid = dev.disk;
    for (std::size_t end = 0; end < valid[1].size(); ++end) {
        dev.disk = valid;
        dev.disk[1].resize(end);
        CHECK(cold.load(9, data, time) == Result::ok && data == first);
    }
    for (std::size_t i = 0; i < valid[1].size(); ++i) {
        dev.disk = valid;
        dev.disk[1][i] ^= 1;
        if (i == 3) CHECK(cold.load(9, data, time) == Result::incompatible);
        else CHECK(cold.load(9, data, time) == Result::ok && data == first);
    }
    dev.disk = valid;
    dev.disk[0].back() ^= 1;
    dev.disk[1].back() ^= 1;
    CHECK(cold.load(9, data, time) == Result::corrupt);
    CHECK(cold.commit(9, &first, 5) == Result::corrupt);
    dev.disk = valid;
    dev.fault = MemoryDevice::Fault::partialErase;
    CHECK(cold.commit(9, nullptr, 0) == Result::io);
    CHECK(cold.load(9, data, time) == Result::missing);
    dev.fault = MemoryDevice::Fault::none;
    CHECK(cold.commit(9, nullptr, 0) == Result::ok);
    CHECK(dev.disk[0].size() == headerSize && dev.disk[0] == dev.disk[1]);
    dev.fault = MemoryDevice::Fault::noSpace;
    const auto tombstones = dev.disk;
    CHECK(cold.commit(9, nullptr, 0) == Result::ok && dev.disk == tombstones);
    dev.disk[0].clear();
    CHECK(cold.load(9, data, time) == Result::missing);
    CHECK(cold.commit(9, nullptr, 0) == Result::ok && dev.disk[0].empty());
    dev.fault = MemoryDevice::Fault::interrupted;
    CHECK(cold.commit(9, &second, 9) == Result::io);
    CHECK(cold.load(9, data, time) == Result::missing);
    dev.fault = MemoryDevice::Fault::none;
    CHECK(cold.commit(9, &second, 9) == Result::ok);
    CHECK(cold.load(9, data, time) == Result::ok && data == second && time == 9);
    dev.disk = original;
    dev.fault = MemoryDevice::Fault::noSpace;
    CHECK(cold.commit(9, nullptr, 0) == Result::noSpace && dev.disk == original);
    CHECK(cold.load(9, data, time) == Result::ok && data == first);
}
} // namespace

#ifdef BARONY_SAVEDATA_TEST
void checkCallbacks();
#elif !defined(BARONY_PS3)
namespace barony::storage::detail {
Device& device() {
    static MemoryDevice dev;
    return dev;
}
}
#endif

int main(int argc, char** argv) {
    names();
    recover();
    std::printf("PASS storage journal checks=%u\n", checks);
#ifdef BARONY_SAVEDATA_TEST
    checkCallbacks();
#endif
#ifndef BARONY_PS3
    if (argc == 2) {
        auto* file = std::fopen(argv[1], "rb");
        CHECK(file);
        CHECK(!std::fseek(file, 0, SEEK_END));
        const auto length = std::ftell(file);
        CHECK(length > 0 && static_cast<unsigned long>(length) <= maxPayload);
        std::rewind(file);
        Bytes bytes(static_cast<std::size_t>(length)), result;
        CHECK(std::fread(bytes.data(), 1, bytes.size(), file) == bytes.size());
        CHECK(!std::fclose(file));
        std::time_t stamp = 0;
        const auto path = std::string(profileRoot()) + "/savegames/savegame0.baronysave";
        CHECK(write(path.c_str(), bytes, 0x12345678) == Result::ok);
        CHECK(read(path.c_str(), result, stamp) == Result::ok);
        CHECK(stamp == 0x12345678 && bytes == result);
        CHECK(erase(path.c_str()) == Result::ok && !exists(path.c_str()));
        std::printf("PASS profile round-trip bytes=%ld\n", length);
    }
#else
    (void)device(); // link the real PPU backend without touching savedata
#ifdef BARONY_NATIVE_GAME
    auto* volatile entry = nativeGame;
    (void)entry;
#endif
    (void)argc;
    (void)argv;
#endif
    return 0;
}
