// Linux test of native savedata callback state transitions. The service is
// simulated and uses the public PSL1GHT declarations with host pointer width.
#include <ppu-types.h>
#undef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#include <sysmodule/sysmodule.h>
#include <sysutil/save.h>

#include "device.hpp"
#include "read_cache.hpp"
#include "slots.hpp"
#include "native_game.hpp"
#include "progress.hpp"
#include "startup.hpp"
#ifdef BARONY_PS3_STORAGE_PROBE
#include "probe.hpp"
#include "probe_internal.hpp"
#endif
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <atomic>
#include <thread>

using namespace barony::storage;
namespace {
using Files = std::map<std::string, Bytes>;
Files disk;
sysSaveSystemFileParam parameters{};
int freeKB = 4096;
bool shortOperation = false, otherUser = false, badListing = false, cancelled = false;
bool duplicate = false, nonemptyNew = false, protectedFile = false;
bool listingOnly = false, skipStatus = false, dropWrite = false, cancelSave = false;
bool reenter = false;
bool missingFault = false;
unsigned missingLoads = 0;
std::time_t revision = 0;
u32 saveError = 0;
unsigned calls = 0;
unsigned transferred = 0;
int shortSaveStep = -1, droppedSaveStep = -1;
bool changedBeforeStore = false;
bool moduleLoaded = false;
u32 loadResult = 0;
unsigned moduleLoads = 0;
std::atomic<bool> delayTransfer{false}, transferEntered{false};
#if defined(BARONY_PS3_STORAGE_PROBE) || defined(BARONY_NATIVE_GAME)
unsigned writes = 0;
bool existingEmpty = false;
#endif

s32 perform(bool save, const char* directory, sysSaveBufferSettings* buffer,
        sysSaveStatusCallback status, sysSaveFileCallback transfer, void* request) {
    ++calls;
    assert(moduleLoaded);
    if (delayTransfer.load()) {
        transferEntered.store(true);
        while (delayTransfer.load()) std::this_thread::yield();
    }
    if (reenter) {
        reenter = false;
        const auto file = std::string(profileRoot()) + "/config/config.json";
        Bytes value;
        std::time_t stamp;
        assert(read(file.c_str(), value, stamp) == Result::busy);
        assert(write(file.c_str(), Bytes{1}, 10) == Result::busy);
        assert(erase(file.c_str()) == Result::busy);
    }
#ifdef BARONY_PS3_STORAGE_PROBE
    if (save) ++writes;
    assert(!std::strcmp(directory, "BNYD30001-TEST"));
#elif defined(BARONY_NATIVE_GAME)
    if (save) ++writes;
    assert(!std::strcmp(directory, "BNYD30001-G0123456789ABCDEF"));
#else
    assert(!std::strcmp(directory, "BNYPS3001-PROFILE"));
#endif
    assert(buffer->maxFiles >= 2 * detail::keyCount);
    assert(buffer->bufferSize >= buffer->maxFiles * sizeof(sysSaveFileStatus));
    assert(disk.size() + (duplicate ? 1u : 0u) <= buffer->maxFiles);
    if (skipStatus) return SYS_SAVE_RETURN_DONE;
    if (save && saveError) return static_cast<s32>(saveError);
    sysSaveStatusIn input{};
    input.isNew = disk.empty() || nonemptyNew;
#if defined(BARONY_PS3_STORAGE_PROBE) || defined(BARONY_NATIVE_GAME)
    if (existingEmpty) input.isNew = false;
#endif
    input.getParam = parameters;
    input.systemSizeKB = 20;
    input.freeSpaceKB = freeKB;
    input.bindingInformation = otherUser ? SYS_SAVE_BIND_OTHER_USER : SYS_SAVE_BIND_NO_ERROR;
    std::strcpy(input.directoryStatus.directoryName, directory);
    input.fileList = static_cast<sysSaveFileStatus*>(buffer->buffer);
    for (const auto& row : disk) {
        auto& file = input.fileList[input.numFiles++];
        file.fileType = protectedFile ? SYS_SAVE_FILETYPE_PROTECTED_FILE : SYS_SAVE_FILETYPE_STANDARD_FILE;
        file.fileSize = row.second.size();
        file.mtime = revision + int(save && changedBeforeStore);
        std::strcpy(file.filename, row.first.c_str());
    }
    if (duplicate && input.numFiles) {
        input.fileList[input.numFiles] = input.fileList[0];
        ++input.numFiles;
    }
    input.totalFiles = input.numFiles + (badListing ? 1 : 0);
    sysSaveStatusOut output{};
    sysSaveCallbackResult result{};
    result.user_data = request;
    status(&result, &input, &output);
    if (!save && input.isNew && !input.totalFiles) {
#ifdef BARONY_NATIVE_GAME
        if (result.result == SYS_SAVE_CALLBACK_RESULT_ERROR) return SYS_SAVE_RETURN_ERROR_CALLBACK;
#endif
        // DEX rejects CONTINUE with no PARAM.SFO for a new directory
        // before the first file callback, even during AutoLoad.
        if (result.result == SYS_SAVE_CALLBACK_RESULT_CONTINUE && !output.setParam)
            return SYS_SAVE_RETURN_ERROR_INVALID_ARG;
        assert(result.result == SYS_SAVE_CALLBACK_RESULT_NOT_FOUND && !output.setParam);
        ++missingLoads;
        return missingFault ? SYS_SAVE_RETURN_ERROR_INVALID_ARG : SYS_SAVE_RETURN_ERROR_CALLBACK;
    }
    if (result.result == SYS_SAVE_CALLBACK_RESULT_NO_SPACE_LEFT)
        assert(result.missingSpaceKB > 0);
    if (result.result < 0) return SYS_SAVE_RETURN_ERROR_CALLBACK;
    assert(output.recreateMode == SYS_SAVE_RECREATE_MODE_OVERWRITE_NOT_CORRUPTED);
    assert(!save || output.setParam);
    if (!save && listingOnly) return SYS_SAVE_RETURN_DONE;
    if (save) {
#ifdef BARONY_PS3_STORAGE_PROBE
        assert(!std::strcmp(output.setParam->title, detail::fixtureTitle));
        assert(!std::strcmp(output.setParam->listParameter, detail::fixtureOwner));
#elif defined(BARONY_NATIVE_GAME)
        assert(!std::strcmp(output.setParam->title, "Barony gameplay check"));
        assert(!std::strcmp(output.setParam->subtitle, "Disposable game save"));
        assert(!std::strcmp(output.setParam->listParameter, "BNYDBG1"));
        assert(!std::strcmp(output.setParam->detail, "Barony Debug game v1 run=0123456789abcdef seed=371970"));
#else
        assert(!std::strcmp(output.setParam->title, "Barony"));
        assert(!std::strcmp(output.setParam->listParameter, "BARONY1"));
#endif
    }
    auto working = disk;
    sysSaveFileIn response{};
    for (int step = 0; step < 7; ++step) {
        sysSaveFileOut cmd{};
        transfer(&result, &response, &cmd);
        if (result.result < 0) return SYS_SAVE_RETURN_ERROR_CALLBACK;
        if (result.result == SYS_SAVE_CALLBACK_RESULT_DONE) {
            if (cancelled || (save && cancelSave)) return SYS_SAVE_RETURN_CANCELED;
            if (save && !dropWrite) {
                parameters = *output.setParam;
                disk.swap(working);
            }
            return SYS_SAVE_RETURN_DONE;
        }
        assert(cmd.fileType == SYS_SAVE_FILETYPE_STANDARD_FILE);
        assert(cmd.size && cmd.size == cmd.bufferSize && !cmd.offset && cmd.buffer);
        auto& file = working[cmd.filename];
        if (save) {
            assert(cmd.fileOperation == SYS_SAVE_FILE_OPERATION_WRITE);
            auto src = static_cast<const std::uint8_t*>(cmd.buffer);
            if (step != droppedSaveStep) file.assign(src, src + cmd.size);
            ++transferred;
        } else {
            assert(cmd.fileOperation == SYS_SAVE_FILE_OPERATION_READ);
            assert(file.size() == cmd.size);
            std::memcpy(cmd.buffer, file.data(), file.size());
        }
        response.previousOperationResultSize =
            cmd.size - (shortOperation || (save && step == shortSaveStep) ? 1 : 0);
    }
    assert(false);
    return SYS_SAVE_RETURN_ERROR_FAILED;
}
}

s32 sysModuleIsLoaded(sysModuleId id) {
    assert(id == SYSMODULE_SAVEDATA);
    return moduleLoaded ? SYSMODULE_LOADED : static_cast<s32>(SYSMODULE_ERR_UNLOADED);
}
s32 sysModuleLoad(sysModuleId id) {
    assert(id == SYSMODULE_SAVEDATA && !moduleLoaded);
    ++moduleLoads;
    moduleLoaded = loadResult == SYSMODULE_OK || loadResult == SYSMODULE_ERR_DUPLICATE;
    return static_cast<s32>(loadResult);
}

s32 sysSaveAutoSave2(s32 version, const char* directory, sysSaveErrorDialogMode dialog,
    sysSaveBufferSettings* buffer, sysSaveStatusCallback status,
    sysSaveFileCallback transfer, sys_mem_container_t, void* request) {
    assert(version == SYS_SAVE_CURRENT_VERSION && dialog == SYS_SAVE_ERROR_DIALOG_NONE);
    return perform(true, directory, buffer, status, transfer, request);
}
s32 sysSaveAutoLoad2(s32 version, const char* directory, sysSaveErrorDialogMode dialog,
    sysSaveBufferSettings* buffer, sysSaveStatusCallback status,
    sysSaveFileCallback transfer, sys_mem_container_t, void* request) {
    assert(version == SYS_SAVE_CURRENT_VERSION && dialog == SYS_SAVE_ERROR_DIALOG_NONE);
    return perform(false, directory, buffer, status, transfer, request);
}

#ifdef BARONY_NATIVE_GAME
namespace {
std::string event, evidence;
constexpr char first[] = "0123456789abcdef", second[] = "89abcdef01234567";
void report(const char* step, bool ok, const char* detail) {
    assert(detail && *detail);
    event = step;
    if (!ok) event += "!";
    evidence = detail;
}
bool game(bool finish, bool resume, unsigned seed = 371970) {
    event.clear();
    const bool ok = nativeGame(finish, resume ? "nativereload" : "nativesave",
        resume ? second : first, seed, report);
    assert(event == std::string(finish ? "native_slot" : "native_profile") + (ok ? "" : "!"));
    return ok;
}
void deny(bool resume, unsigned seed = 371970) {
    const auto files = disk;
    const auto initial = writes;
    assert(!game(false, resume, seed));
    assert(disk == files && initial == writes);
}
}
void checkCallbacks() {
    static_assert(detail::ReadCache::enabled);
    const auto root = std::string(profileRoot());
    assert(root == "/app_home/profile");
    const auto slot = root + "/savegames/savegame0.baronysave";
    const auto config = root + "/config/config.json";
    const Bytes bytes(15307, 0x62);
    assert(!nativeGame(false, "floor", first, 371970, report));
    assert(!nativeGame(false, "nativesave", second, 371970, report));
    assert(!nativeGame(false, "nativereload", first, 371970, report));
    assert(!nativeGame(false, "nativereload", "../bad", 371970, report));
    assert(write(slot.c_str(), bytes, 1) == Result::wrongOwner);
    assert(!calls && !writes);
    deny(true);
    existingEmpty = true;
    deny(false);
    existingEmpty = false;
    assert(game(false, false) && !writes && disk.empty());
    assert(evidence == "origin=0123456789abcdef bytes=0 generation=0 crc=0 stamp=0 loads=1 stores=0");
    // A directory appears after the launch check. Do not appropriate it.
    existingEmpty = true;
    assert(write(config.c_str(), bytes, 2) == Result::wrongOwner && disk.empty());
    assert(!game(true, false));
    existingEmpty = false;
    assert(game(false, false));
    assert(write(config.c_str(), bytes, 3) == Result::ok);
    assert(write(slot.c_str(), bytes, 4) == Result::ok);
    Progress progress{Bytes(1211, 1), Bytes(1387, 2), Bytes(35837, 3)};
    const auto firstProgress = calls;
    assert(publishProgress(progress, 4) == Result::ok && calls == firstProgress + 2);
    assert(write(slot.c_str(), bytes, 5) == Result::ok);
    assert(publishProgress(progress, 5) == Result::ok && calls == firstProgress + 8);
    assert(write(slot.c_str(), bytes, 6) == Result::ok);
    assert(game(true, false));
    assert(evidence.find("origin=0123456789abcdef bytes=15307 generation=3 crc=") == 0);
    const auto stamp = evidence.substr(0, evidence.find(" loads="));
    const auto metadata = parameters;
    const auto files = disk;
    deny(false);
    deny(true, 123456);
    otherUser = true;
    deny(true);
    otherUser = false;
    for (auto field : {parameters.title, parameters.subtitle, parameters.detail, parameters.listParameter}) {
        field[1] ^= 1;
        deny(true);
        parameters = metadata;
    }
    disk["P001A.BIN"] = bytes;
    deny(true);
    disk = files;
    for (const char* bank : {"P000A.BIN", "P000B.BIN"}) {
        disk.at(bank).back() ^= 1;
        deny(true);
        disk.erase(bank);
        deny(true);
        disk = files;
    }
    assert(game(false, true));
    assert(evidence == stamp + " loads=1 stores=0");
    Bytes data;
    std::time_t time{};
    assert(read(slot.c_str(), data, time) == Result::ok && data == bytes && time == 6);
    const auto before = calls;
    assert(read(slot.c_str(), data, time) == Result::ok && calls == before);
    // The exit check independently fetches both cold banks even after a hot read.
    disk.at("P000B.BIN").back() ^= 1;
    assert(!game(true, true) && calls == before + 1);
    disk = files;
    assert(game(false, true));
    parameters.detail[1] ^= 1;
    assert(write(config.c_str(), bytes, 7) == Result::wrongOwner && disk == files);
    parameters = metadata;
    assert(game(true, true));
    assert(write(config.c_str(), bytes, 8) == Result::wrongOwner && disk == files);
    std::printf("PASS native gameplay fresh-only creation, marker, paired banks, cold reload, collisions calls=%u\n", calls);
    const auto death = [](bool finish) {
        const bool ok = nativeGame(finish, "nativedeath", first, 371970, report);
        assert(event == std::string(finish ? "native_slot" : "native_profile") + (ok ? "" : "!"));
        return ok;
    };
    // Only this run's fresh directory may be used, even with a matching marker.
    assert(!death(false) && disk == files);
    assert(!nativeGame(false, "nativedeath", second, 371970, report));
    for (int stage = 0; stage < 4; ++stage) {
        disk.clear();
        parameters = {};
        detail::discardCachedReads();
        assert(death(false) && disk.empty());
        assert(write(slot.c_str(), bytes, 10) == Result::ok);
        assert(write(slot.c_str(), bytes, 11) == Result::ok);
        if (stage >= 1) {
            assert(eraseOnDeath(slot.c_str()) == Result::ok);
            setWaitPump(nullptr);
            Result result;
            assert(!deathPending() && pollDeath(result) && result == Result::ok);
            assert(disk.at("P000A.BIN") == disk.at("P000B.BIN"));
            assert(disk.at("P000A.BIN").size() == detail::headerSize);
        }
        if (stage >= 2) {
            assert(write(slot.c_str(), bytes, 12) == Result::ok);
            // Damage only the older tombstone. The hot character is still good.
            if (stage == 2) disk.at("P000A.BIN").back() ^= 1;
        }
        const auto beforeExit = calls;
        assert(death(true) == (stage == 3) && calls == beforeExit + 1);
    }
    assert(evidence.find("origin=0123456789abcdef bytes=15307 generation=4 crc=") == 0);
    std::puts("PASS native death fresh marker, cold shutdown requires restarted character beside verified tombstone");
}
#elif defined(BARONY_PS3_STORAGE_PROBE)
namespace {
std::string stages;
void report(const char* step, bool ok, const char* detail) {
    assert(detail && *detail);
    if (!stages.empty()) stages += ' ';
    stages += step;
    if (!ok) stages += "!";
}
void reject(const char* name) {
    const auto before = disk;
    const auto initial = writes;
    stages.clear();
    assert(!probe(name, report) && stages == "save_profile!");
    assert(initial == writes && disk == before);
}
void runBoth(bool resume) {
    stages.clear();
    assert(probe(resume ? "saveresume" : "savecheck", report));
    assert(stages == (resume ? "save_profile save_restored save_deleted save_clean" :
        "save_profile save_generations save_recovery save_pending"));
    assert(disk.size() == 5);
    if (resume) {
        for (auto key : {99, 199}) {
            const auto& a = disk.at(detail::bankName(key, 0).data());
            const auto& b = disk.at(detail::bankName(key, 1).data());
            assert(a == b && a.size() == detail::headerSize);
        }
    } else {
        assert(disk.at("P099A.BIN").size() == detail::headerSize / 2 ||
               disk.at("P099B.BIN").size() == detail::headerSize / 2);
    }
}
}
void checkCallbacks() {
    assert(!probe("play", report) && calls == 0 && writes == 0);
    existingEmpty = true;
    std::strcpy(parameters.title, detail::fixtureTitle);
    std::strcpy(parameters.listParameter, detail::fixtureOwner);
    reject("savecheck");
    existingEmpty = false;
    reject("saveresume");
    runBoth(false);
    const auto profile = disk;
    const auto metadata = parameters;
    for (auto phase : {"savecheck", "saveresume"}) {
        std::strcpy(parameters.listParameter, "BARONY1");
        reject(phase);
        parameters = metadata;
        std::strcpy(parameters.title, "Barony");
        reject(phase);
        parameters = metadata;
        otherUser = true;
        reject(phase);
        otherUser = false;
        disk.erase("P200A.BIN");
        reject(phase);
        disk = profile;
        disk.at("P200A.BIN").back() ^= 1;
        reject(phase);
        disk = profile;
        disk["P200B.BIN"] = disk.at("P200A.BIN");
        reject(phase);
        disk = profile;
        disk["P001A.BIN"] = Bytes{1};
        reject(phase);
        disk = profile;
        disk.at("P199A.BIN") = disk.at("P200A.BIN");
        reject(phase);
        disk = profile;
        disk.at("P099B.BIN").back() ^= 1;
        reject(phase);
        disk = profile;
    }
    runBoth(true);
    reject("saveresume");
    runBoth(false);
    runBoth(true);
    assert(disk.at("P200A.BIN") == profile.at("P200A.BIN"));
    std::printf("PASS disposable SP99/MP99 two cycles and collision refusal calls=%u writes=%u\n", calls, writes);
}
#else
void checkCallbacks() {
    const auto path = std::string(profileRoot()) + "/savegames/savegame99_mp.baronysave";
    const auto config = std::string(profileRoot()) + "/config/config.json";
    const auto tutorial = std::string(profileRoot()) + "/savegames/tutorial_scores.json";
    const auto probe = []() {
        const auto slot = std::string(profileRoot()) + "/savegames/savegame0.baronysave";
        Bytes snapshot;
        std::time_t stamp;
        return mayContainSave(slot.c_str()) && read(slot.c_str(), snapshot, stamp) == Result::ok &&
            snapshot == Bytes(15329, 62);
    };
    bool available = true;
    const Bytes value{'{','"','x','"',':','9','}'};
    Bytes data;
    std::time_t time = 0;
    auto scanMenu = [&] {
        unsigned candidates = 0;
        for (int slot = 0; slot < 200; ++slot) {
            const auto name = std::string(profileRoot()) + "/savegames/savegame" +
                std::to_string(slot % 100) + (slot < 100 ? "" : "_mp") + ".baronysave";
            if (mayContainSave(name.c_str())) ++candidates;
        }
        return candidates;
    };
    assert(!mayContainSave(config.c_str()));
    loadResult = SYSMODULE_ERR_FATAL;
    assert(read(path.c_str(), data, time) == Result::io && calls == 0 && moduleLoads == 1);
    loadResult = SYSMODULE_ERR_DUPLICATE;
    skipStatus = true;
    assert(read(path.c_str(), data, time) == Result::io && calls == 1 && moduleLoads == 2);
    moduleLoaded = false;
    loadResult = SYSMODULE_OK;
    skipStatus = false;
    missingFault = true;
    assert(read(path.c_str(), data, time) == Result::io && missingLoads == 1 && disk.empty());
    missingFault = false;
    const auto start = calls;
    assert(read(path.c_str(), data, time) == Result::missing && missingLoads == 2 && disk.empty());
    std::puts("PASS absent AutoLoad ends at status and only accepts expected callback error");
    for (int menu = 0; menu < 4; ++menu) assert(scanMenu() == 0);
    assert(calls == start + 1);
    assert(primeContinue(tutorial.c_str(), probe) && takeContinue(available) && !available);
    assert(!takeContinue(available) && calls == start + 1);
    std::puts("PASS 800 empty menu probes with one initial sysutil listing");
    freeKB = 20;
    assert(write(path.c_str(), value, 111) == Result::noSpace && disk.empty());
    freeKB = 21;
    shortOperation = true;
    assert(write(path.c_str(), value, 111) == Result::verification && disk.empty());
    shortOperation = false;
    assert(write(path.c_str(), value, 111) == Result::ok && disk.size() == 1);
    assert(!std::strcmp(parameters.listParameter, "BARONY1"));
    assert(write(config.c_str(), value, 222) == Result::ok && disk.size() == 2);
    const auto afterWrite = calls;
    assert(scanMenu() == 1 && mayContainSave(path.c_str()) && calls == afterWrite);
    assert(read(path.c_str(), data, time) == Result::ok && time == 111 && data == value);
    freeKB = 0;
    const auto first = disk;
    cancelled = true;
    assert(read(config.c_str(), data, time) == Result::io);
    cancelled = false;
    assert(write(config.c_str(), Bytes{'{','}'}, 404) == Result::io && disk == first);
    assert(read(config.c_str(), data, time) == Result::ok && time == 222 && data == value);
    std::puts("PASS failed settings read cannot overwrite an existing profile with defaults");
    listingOnly = true;
    assert(read(path.c_str(), data, time) == Result::io);
    listingOnly = false;
    assert(write(path.c_str(), value, 333) == Result::io && disk == first);
    assert(read(path.c_str(), data, time) == Result::ok && time == 111 && data == value);
    for (auto* fault : {&duplicate, &nonemptyNew, &protectedFile}) {
        *fault = true;
        assert(read(config.c_str(), data, time) == Result::incompatible);
        assert(write(path.c_str(), value, 333) == Result::incompatible && disk == first);
        *fault = false;
    }
    assert(write(path.c_str(), value, 333) == Result::noSpace && disk == first);
    freeKB = 2048;
    auto failure = [&](u32 code, Result status) {
        saveError = code;
        assert(write(path.c_str(), value, 333) == status && disk == first);
        saveError = 0;
    };
    failure(SYS_SAVE_RETURN_ERROR_NO_SPACE_LEFT, Result::noSpace);
    failure(SYS_SAVE_RETURN_ERROR_ALREADY_IN_USE, Result::busy);
    failure(SYS_SAVE_RETURN_ERROR_CORRUPTED, Result::corrupt);
    failure(SYS_SAVE_RETURN_ERROR_HDD_ERROR, Result::io);
    cancelSave = true;
    assert(write(path.c_str(), value, 333) == Result::io && disk == first);
    cancelSave = false;
    dropWrite = true;
    assert(write(path.c_str(), value, 333) == Result::verification && disk == first);
    dropWrite = false;
    assert(read(path.c_str(), data, time) == Result::ok && time == 111 && data == value);
    otherUser = true;
    assert(read(config.c_str(), data, time) == Result::wrongOwner);
    assert(write(path.c_str(), value, 333) == Result::wrongOwner && disk == first);
    otherUser = false;
    badListing = true;
    assert(read(path.c_str(), data, time) == Result::incompatible);
    badListing = false;
    cancelled = true;
    assert(read(path.c_str(), data, time) == Result::io);
    cancelled = false;
    shortOperation = true;
    assert(read(path.c_str(), data, time) == Result::verification);
    shortOperation = false;
    // A failed menu probe cannot give a new character permission to take
    // the slot, including a later delete triggered by death or restart.
    assert(write(path.c_str(), value, 333) == Result::verification && disk == first);
    assert(erase(path.c_str()) == Result::verification && disk == first);
    reenter = true;
    assert(read(path.c_str(), data, time) == Result::ok && time == 111 && data == value && !reenter);
    // A failed replacement of a known good slot can be retried normally.
    dropWrite = true;
    assert(write(path.c_str(), value, 333) == Result::verification && disk == first);
    dropWrite = false;
    assert(write(path.c_str(), value, 333) == Result::ok && disk.size() == 3);
    assert(read(path.c_str(), data, time) == Result::ok && time == 333);
    using Cache = detail::ReadCache;
    const auto warm = calls;
    data.front() ^= 1;
    Cache::simulatedMs += Cache::lifetimeMs - 1;
    for (int i = 0; i < 7; ++i)
        assert(read(path.c_str(), data, time) == Result::ok && data == value && time == 333);
    assert(calls == warm);
    disk.at("P199B.BIN").resize(9);
    ++Cache::simulatedMs;
    assert(read(path.c_str(), data, time) == Result::ok && time == 111);
    assert(calls == warm + 1);
    std::puts("PASS eight menu reads in one native request, immutable copy and fixed expiry");
    assert(erase(path.c_str()) == Result::ok && !exists(path.c_str()));
    assert(disk.at("P199A.BIN") == disk.at("P199B.BIN"));
    const auto afterDeath = calls;
    assert(scanMenu() == 0 && calls == afterDeath);
    assert(write(path.c_str(), value, 444) == Result::ok && scanMenu() == 1);
    assert(read(path.c_str(), data, time) == Result::ok && time == 444 && value == data);
    assert(erase(path.c_str()) == Result::ok && scanMenu() == 0);
    assert(read(config.c_str(), data, time) == Result::ok && time == 222);
    // Only a single small generation. The mirror costs 1 KiB, but replacing
    // the single existing file with a tombstone costs nothing.
    const auto one = std::string(profileRoot()) + "/savegames/savegame17.baronysave";
    assert(write(one.c_str(), value, 909) == Result::ok);
    freeKB = 0;
    assert(erase(one.c_str()) == Result::ok && !exists(one.c_str()));
    assert(disk.at("P017A.BIN").size() == detail::headerSize && !disk.count("P017B.BIN"));
    const auto cleaned = disk;
    assert(erase(one.c_str()) == Result::ok && disk == cleaned);
    assert(read(config.c_str(), data, time) == Result::ok && time == 222);
    std::puts("PASS full-drive single-generation deletion, repeated deletion and unrelated settings");

    const auto large = std::string(profileRoot()) + "/savegames/savegame12.baronysave";
    Bytes big(maxPayload, 'x');
    std::memcpy(big.data(), "{\"d\":\"", 6);
    std::memcpy(big.data() + big.size() - 2, "\"}", 2);
    freeKB = static_cast<int>((detail::maxRecord + 1023) / 1024) - 1;
    assert(write(large.c_str(), big, 800) == Result::noSpace && disk == cleaned);
    ++freeKB;
    assert(write(large.c_str(), big, 801) == Result::ok);
    assert(read(large.c_str(), data, time) == Result::ok && data == big && time == 801);
    const auto largeLoad = calls;
    assert(read(large.c_str(), data, time) == Result::ok && calls == largeLoad + 1 && data == big);
    const auto beforeOversize = calls;
    big.push_back(' ');
    assert(write(large.c_str(), big, 802) == Result::invalidSize && calls == beforeOversize);
    big.pop_back();
    assert(write(large.c_str(), big, 803) == Result::ok);
    freeKB = 0;
    assert(write(large.c_str(), value, 804) == Result::ok);
    assert(read(large.c_str(), data, time) == Result::ok && data == value && time == 804);
    assert(erase(large.c_str()) == Result::ok && !exists(large.c_str()));
    std::puts("PASS 4 MiB JSON exact free-space boundary, oversize rejection and shrinking replacement");
    freeKB = 4096;
    const auto beforeFill = disk;
    for (unsigned k = 0; k < detail::keyCount; ++k)
        for (unsigned i = 0; i < 2; ++i)
            disk.emplace(detail::bankName(k, i).data(), Bytes{0});
    assert(disk.size() == detail::keyCount * 2);
    assert(read(config.c_str(), data, time) == Result::ok && time == 222 && data == value);
    disk = beforeFill;
    Cache::simulatedMs += Cache::lifetimeMs;
    assert(read(config.c_str(), data, time) == Result::ok);
    assert(moduleLoads == 3);
    std::puts("PASS savedata module failure, concurrent load, initial load and existing module");
    std::puts("PASS 418-bank directory");
    const auto sp = std::string(profileRoot()) + "/savegames/savegame0.baronysave";
    const auto progress = std::string(profileRoot()) + "/savegames/compendium_progress.json";
    const auto items = std::string(profileRoot()) + "/savegames/compendium_items.json";
    const auto achievements = std::string(profileRoot()) + "/savegames/achievements.json";
    const auto scores = std::string(profileRoot()) + "/savegames/scores.json";
    // Simulate a slot appearing after the empty-menu directory snapshot.
    assert(write(sp.c_str(), value, 900) == Result::ok);
    const auto character = disk;
    disk.erase("P000A.BIN");
    assert(read(config.c_str(), data, time) == Result::ok && !mayContainSave(sp.c_str()));
    disk = character;
    assert(write(sp.c_str(), value, 901) == Result::wrongOwner && disk == character);
    assert(write(sp.c_str(), value, 902) == Result::wrongOwner && disk == character);
    assert(erase(sp.c_str()) == Result::wrongOwner && disk == character);
    assert(read(sp.c_str(), data, time) == Result::ok && time == 900);
    std::puts("PASS menu read errors, callback reentry and changed bank occupancy preserve old characters");
    // Match the single-player sequence of saves at a transition, death,
    // score publication, redundant cleanup, restart and clean shutdown.
    for (auto* file : {&sp, &items, &progress, &achievements})
        assert(write(file->c_str(), value, 903) == Result::ok);
    const auto healthy = disk;
    disk.at("P000B.BIN")[3] = '2';
    const auto future = disk;
    assert(read(sp.c_str(), data, time) == Result::incompatible);
    assert(write(sp.c_str(), value, 904) == Result::incompatible && disk == future);
    assert(erase(sp.c_str()) == Result::incompatible && disk == future);
    disk = healthy;
    assert(read(sp.c_str(), data, time) == Result::ok && time == 903);
    assert(erase(sp.c_str()) == Result::ok && !exists(sp.c_str()));
    assert(write(scores.c_str(), value, 905) == Result::ok);
    const auto deleted = disk;
    assert(erase(sp.c_str()) == Result::ok && disk == deleted);
    assert(write(sp.c_str(), value, 906) == Result::ok);
    assert(write(config.c_str(), value, 907) == Result::ok);
    assert(read(sp.c_str(), data, time) == Result::ok && time == 906);
    assert(read(scores.c_str(), data, time) == Result::ok && time == 905);
    assert(read(config.c_str(), data, time) == Result::ok && time == 907);
    assert(read(achievements.c_str(), data, time) == Result::ok && time == 903);
    auto at = calls;
    assert(read(sp.c_str(), data, time) == Result::ok && time == 906 && calls == at);
    ++revision;
    assert(read(progress.c_str(), data, time) == Result::ok);
    assert(read(sp.c_str(), data, time) == Result::ok && time == 906 && calls == at + 2);
    std::puts("PASS changed native file metadata invalidates another cached slot");
    at = calls;
    const auto duplicate = disk;
    assert(write(config.c_str(), value, 908) == Result::ok && calls == at + 1 && disk == duplicate);
    assert(read(sp.c_str(), data, time) == Result::ok && calls == at + 2);
    assert(read(config.c_str(), data, time) == Result::ok && time == 907);
    // Even a byte-identical write must observe an unreadable preflight.
    cancelled = true;
    assert(write(config.c_str(), value, 909) == Result::io && disk == duplicate);
    assert(read(sp.c_str(), data, time) == Result::io);
    cancelled = false;
    assert(read(sp.c_str(), data, time) == Result::ok && time == 906);
    // A failed read of another key also invalidates a previously warm slot.
    otherUser = true;
    assert(read(achievements.c_str(), data, time) == Result::wrongOwner);
    assert(read(sp.c_str(), data, time) == Result::wrongOwner);
    otherUser = false;
    assert(read(sp.c_str(), data, time) == Result::ok && time == 906);
    assert(read(config.c_str(), data, time) == Result::ok && time == 907);
    disk.at("P200A.BIN").resize(9);
    at = calls;
    assert(write(config.c_str(), value, 910) == Result::ok && calls == at + 3);
    assert(read(config.c_str(), data, time) == Result::ok && time == 910);
    assert(disk.at("P200A.BIN").size() == value.size() + detail::headerSize);
    auto changed = value;
    changed[5] = '8';
    dropWrite = true;
    assert(write(config.c_str(), changed, 911) == Result::verification);
    dropWrite = false;
    assert(read(config.c_str(), data, time) == Result::ok && data == value && time == 910);
    at = calls;
    assert(write(config.c_str(), changed, 912) == Result::ok && calls == at + 3);
    assert(read(config.c_str(), data, time) == Result::ok && data == changed && time == 912);
    assert(write(sp.c_str(), value, 913) == Result::ok);
    at = calls;
    assert(write(sp.c_str(), value, 914) == Result::ok && calls == at + 3);
    assert(read(sp.c_str(), data, time) == Result::ok && data == value && time == 914 && calls == at + 3);
    data[0] ^= 1;
    assert(read(sp.c_str(), data, time) == Result::ok && data == value && time == 914 && calls == at + 3);
    std::puts("PASS exact post-commit character readback reused without another service call");
    assert(erase(sp.c_str()) == Result::ok && !exists(sp.c_str()));
    std::puts("PASS preflight, error invalidation, interrupted write, backup repair and exact dedupe");
    Cache cache;
    static_assert(Cache::capacity == 128 * 1024);
    for (unsigned i = 1; i <= 9; ++i) cache.insert(i, value, i);
    assert(!cache.get(1, data, time) && cache.get(2, data, time) && data == value && time == 2);
    const Bytes half(Cache::capacity / 2, 42);
    cache.insert(10, half, 10);
    cache.insert(11, half, 11);
    assert(!cache.get(9, data, time) && cache.get(10, data, time) && time == 10 && data == half);
    cache.insert(12, big, 12);
    assert(!cache.get(12, data, time) && cache.get(11, data, time) && time == 11);
    Cache::simulatedMs = 1;
    assert(!cache.get(11, data, time));
    std::puts("PASS 128 KiB FIFO, eight keys, oversized bypass and clock rollback");
    std::puts("PASS unsupported profile refusal, transition autosaves, death, score, restart and settings");
    Progress update{Bytes(1211, 1), Bytes(1387, 2), Bytes(35837, 3)};
    const auto unaffected = disk;
    // The earlier failed achievements load still guards the entire group.
    assert(publishProgress(update, 919) == Result::wrongOwner && disk == unaffected);
    assert(read(achievements.c_str(), data, time) == Result::ok);
    auto count = transferred;
    at = calls;
    assert(publishProgress(update, 920) == Result::ok && calls == at + 3 && transferred == count + 3);
    assert(publishProgress(update, 921) == Result::ok && calls == at + 4 && transferred == count + 3);
    assert(read(items.c_str(), data, time) == Result::ok && data == update.items && time == 920);
    assert(read(progress.c_str(), data, time) == Result::ok && data == update.unlocks && time == 920);
    assert(read(achievements.c_str(), data, time) == Result::ok && data == update.achievements && time == 920);
    update.items.back() ^= 1;
    at = calls;
    assert(publishProgress(update, 922) == Result::ok && calls == at + 3 && transferred == count + 4);
    std::puts("PASS grouped transition 3 native calls, unchanged progress 1 load, changed key only");
    detail::discardCachedReads();
    at = calls;
    assert(primeProgressReads() == Result::ok);
    assert(read(items.c_str(), data, time) == Result::ok && data == update.items && time == 922);
    assert(read(progress.c_str(), data, time) == Result::ok && data == update.unlocks && time == 920);
    assert(read(achievements.c_str(), data, time) == Result::ok && data == update.achievements && time == 920);
    assert(calls == at + 1);
    cancelled = true;
    assert(primeProgressReads() == Result::io);
    cancelled = false;
    at = calls;
    assert(read(items.c_str(), data, time) == Result::ok && data == update.items && calls == at + 1);
    std::puts("PASS one validated startup fetch for three progress documents and cold fallback");
    const auto previous = disk;
    update.items.assign(8192, 4);
    update.unlocks.assign(8192, 5);
    update.achievements.assign(8192, 6);
    // Grouped checks must account for total growth, not the largest key.
    freeKB = 10;
    auto growFiveKB = [](unsigned key) {
        auto& a = disk.at(detail::bankName(key, 0).data());
        auto& b = disk.at(detail::bankName(key, 1).data());
        // Generations in this fixture are small, distinct and little endian.
        assert(a[8] != b[8]);
        auto size = a[8] < b[8] ? a.size() : b.size();
        return Bytes(((size + 1023) / 1024 + 5) * 1024 - detail::headerSize, 7);
    };
    Progress growing{growFiveKB(205), growFiveKB(204), growFiveKB(203)};
    assert(publishProgress(growing, 923) == Result::noSpace && disk == previous);
    freeKB = 8192;
    shortSaveStep = 1;
    assert(publishProgress(update, 924) == Result::verification && disk == previous);
    shortSaveStep = -1;
    cancelSave = true;
    assert(publishProgress(update, 925) == Result::io && disk == previous);
    cancelSave = false;
    changedBeforeStore = true;
    assert(publishProgress(update, 926) == Result::wrongOwner && disk == previous);
    changedBeforeStore = false;
    assert(publishProgress(update, 926) == Result::wrongOwner && disk == previous);
    for (auto* file : {&items, &progress, &achievements})
        assert(read(file->c_str(), data, time) == Result::ok);
    droppedSaveStep = 2;
    assert(publishProgress(update, 927) == Result::verification);
    droppedSaveStep = -1;
    assert(read(achievements.c_str(), data, time) == Result::ok && time == 920);
    assert(publishProgress(update, 928) == Result::ok);
    assert(read(achievements.c_str(), data, time) == Result::ok && data == update.achievements && time == 928);
    // Large old or new documents take the independent bounded journal path.
    update.items.assign(detail::progressLimit + 1, 4);
    assert(publishProgress(update, 929) == Result::ok);
    assert(read(items.c_str(), data, time) == Result::ok && data == update.items && time == 929);
    update.items = value;
    assert(publishProgress(update, 930) == Result::ok);
    assert(read(items.c_str(), data, time) == Result::ok && data == update.items && time == 930);
    const auto localItems = disk;
    update.multiplayerItems = true;
    update.achievements.clear();
    assert(publishProgress(update, 931) == Result::ok);
    assert(disk.at("P205A.BIN") == localItems.at("P205A.BIN") &&
           disk.at("P205B.BIN") == localItems.at("P205B.BIN"));
    for (const auto& [name, bytes] : unaffected)
        if (name.substr(0, 4) < "P203" || name.substr(0, 4) > "P206") assert(disk.at(name) == bytes);
    std::puts("PASS progress low space, short transfer, cancellation, stale owner, damaged readback, large and MP");
    const Bytes savedCharacter(15329, 62);
    assert(write(tutorial.c_str(), value, 989) == Result::ok);
    assert(write(sp.c_str(), savedCharacter, 990) == Result::ok);
    detail::discardCachedReads();
    at = calls;
    assert(primeContinue(tutorial.c_str(), probe));
    assert(read(tutorial.c_str(), data, time) == Result::ok && data == value);
    assert(takeContinue(available) && available && !takeContinue(available));
    assert(calls == at + 1);
    assert(primeContinue(tutorial.c_str(), [] { return false; }));
    assert(takeContinue(available) && !available); // validator's result, never listing presence
    assert(primeContinue(tutorial.c_str(), probe));
    assert(erase(sp.c_str()) == Result::ok && !takeContinue(available));
    assert(primeContinue(tutorial.c_str(), probe) && takeContinue(available) && !available);
    assert(primeContinue(tutorial.c_str(), probe));
    assert(write(sp.c_str(), savedCharacter, 991) == Result::ok && !takeContinue(available));
    assert(primeContinue(tutorial.c_str(), probe));
    assert(write(path.c_str(), value, 992) == Result::ok && !takeContinue(available));
    cancelled = true;
    assert(!primeContinue(tutorial.c_str(), probe) && !takeContinue(available));
    cancelled = false;
    assert(read(sp.c_str(), data, time) == Result::ok && data == savedCharacter);
    assert(primeContinue(tutorial.c_str(), probe));
    std::puts("PASS one-shot Play hint, shared tutorial read, validator, tombstone, SP/MP mutation and cancellation");
    const Bytes source(3072, 91);
    Bytes working = source;
    assert(read(tutorial.c_str(), data, time) == Result::ok && data == value);
    const auto tutorialTime = time;
    detail::ReadCache::simulatedMs += detail::ReadCache::lifetimeMs + 1;
    delayTransfer.store(true);
    reenter = true;
    at = calls;
    {
        TitleWrites scope;
        assert(write(config.c_str(), working, 995) == Result::ok);
        working.clear(); // Only the immutable snapshot may reach the worker.
        assert(read(tutorial.c_str(), data, time) == Result::ok && data == value && time == tutorialTime);
        assert(write(tutorial.c_str(), value, 996) == Result::ok);
        assert(calls == at);
    }
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!transferEntered.load() && std::chrono::steady_clock::now() < limit)
        std::this_thread::yield();
    assert(transferEntered.load());
    // This must not join the paused writer or acquire its journal gate.
    assert(takeContinue(available) && available && !takeContinue(available));
    Result completed;
    assert(!pollTitleWrites(completed));
    delayTransfer.store(false);
    assert(read(config.c_str(), data, time) == Result::ok && data == source && time == 995);
    assert(!reenter && pollTitleWrites(completed) && completed == Result::ok);
    assert(!pollTitleWrites(completed));
    assert(read(tutorial.c_str(), data, time) == Result::ok && data == value && time == 996);
    cancelSave = true;
    {
        TitleWrites scope;
        assert(write(config.c_str(), value, 997) == Result::ok);
    }
    assert(drainTitleWrites() == Result::io);
    cancelSave = false;
    assert(read(config.c_str(), data, time) == Result::ok && data == source && time == 995);
    {
        TitleWrites scope;
        assert(write(config.c_str(), value, 998) == Result::ok);
    }
    setWaitPump(nullptr);
    assert(!pollTitleWrites(completed));
    assert(read(config.c_str(), data, time) == Result::ok && data == value && time == 998);
    std::puts("PASS asynchronous title capture, reentry, ordered reads, cancellation and exit drain");
    assert(eraseOnDeath(config.c_str()) == Result::invalidPath && !deathPending());
    assert(primeContinue(tutorial.c_str(), probe));
    assert(!pollDeath(completed));
    transferEntered.store(false);
    delayTransfer.store(true);
    // Bound the wait even if a regression accidentally joins the paused writer.
    std::atomic<bool> timeout{false};
    std::thread watchdog([&] {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (delayTransfer.load() && std::chrono::steady_clock::now() < end)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (delayTransfer.exchange(false)) timeout.store(true);
    });
    at = calls;
    assert(eraseOnDeath(sp.c_str()) == Result::ok);
    while (!transferEntered.load() && delayTransfer.load()) std::this_thread::yield();
    assert(transferEntered.load() && deathPending() && !takeContinue(available));
    assert(!pollDeath(completed) && !mayContainSave(sp.c_str()) && !exists(sp.c_str()));
    assert(read(sp.c_str(), data, time) == Result::missing && data.empty() && !time);
    assert(eraseOnDeath(sp.c_str()) == Result::ok && deathPending());
    delayTransfer.store(false);
    watchdog.join();
    assert(!timeout.load());
    // Restart can write immediately, before the main loop has polled completion.
    assert(write(sp.c_str(), value, 999) == Result::ok && calls == at + 6);
    assert(!deathPending() && pollDeath(completed) && completed == Result::ok && !pollDeath(completed));
    assert(disk.at("P000A.BIN").size() == detail::headerSize);
    assert(disk.at("P000B.BIN").size() == detail::headerSize + value.size());
    assert(read(sp.c_str(), data, time) == Result::ok && data == value && time == 999);
    assert(eraseOnDeath(sp.c_str()) == Result::ok && erase(sp.c_str()) == Result::ok);
    assert(pollDeath(completed) && completed == Result::ok && calls == at + 9);
    assert(disk.at("P000A.BIN") == disk.at("P000B.BIN") && !mayContainSave(sp.c_str()));
    at = calls;
    assert(eraseOnDeath(sp.c_str()) == Result::ok && erase(sp.c_str()) == Result::ok);
    assert(!deathPending() && !pollDeath(completed) && calls == at);
    assert(!exists(sp.c_str()) && calls == at);
    // An unregistered thread cannot launch the native profile worker.
    // The dead slot must still vanish without foreground access, and
    // the next ordered write must be safe against a late deletion.
    assert(write(sp.c_str(), value, 1000) == Result::ok);
    at = calls;
    std::thread noWorker([&] { assert(eraseOnDeath(sp.c_str()) == Result::ok); });
    noWorker.join();
    assert(deathPending() && !mayContainSave(sp.c_str()) && !exists(sp.c_str()) && calls == at);
    assert(write(sp.c_str(), value, 1001) == Result::ok && calls == at + 6);
    assert(pollDeath(completed) && completed == Result::ok && !deathPending());
    assert(read(sp.c_str(), data, time) == Result::ok && data == value && time == 1001);
    const auto beforeCancel = disk;
    cancelSave = true;
    assert(eraseOnDeath(path.c_str()) == Result::ok);
    setWaitPump(nullptr);
    cancelSave = false;
    assert(!deathPending() && pollDeath(completed) && completed == Result::io && !pollDeath(completed));
    assert(disk == beforeCancel && mayContainSave(path.c_str()));
    assert(read(path.c_str(), data, time) == Result::ok && data == value && time == 992);
    assert(eraseOnDeath(path.c_str()) == Result::ok);
    setWaitPump(nullptr);
    assert(!deathPending() && pollDeath(completed) && completed == Result::ok && !pollDeath(completed));
    assert(disk.at("P199A.BIN") == disk.at("P199B.BIN") && disk.at("P199A.BIN").size() == detail::headerSize);
    assert(!mayContainSave(path.c_str()) && read(path.c_str(), data, time) == Result::missing);
    std::puts("PASS nonblocking death checks, duplicate erase, ordered SP restart, MP cancellation, retry and exit drain");
    std::printf("PASS simulated sysutil savedata calls=%u\n", calls);
}
#endif
