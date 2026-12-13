#pragma once

#include "profile.hpp"
#include <array>

namespace barony::storage::detail {

// 0..99 single-player, 100..199 multiplayer, 200+ fixed profile files.
using Key = unsigned;
constexpr Key badKey = ~Key(0);
constexpr Key keyCount = 209;
constexpr std::size_t headerSize = 28;
constexpr std::size_t maxRecord = headerSize + maxPayload;
using Pair = std::array<Bytes, 2>;
using Name = std::array<char, 13>;
Key keyOf(const char* path) noexcept;
Name bankName(Key key, unsigned bank) noexcept;
constexpr std::size_t progressLimit = 256 * 1024;
struct ProgressRecord {
    Key key = badKey;
    const Bytes* value = nullptr;
    Pair banks;
    Bytes next;
    unsigned target = 0;
};
using ProgressGroup = std::array<ProgressRecord, 3>;
#ifdef BARONY_NATIVE_GAME
Result inspectNativeSlot(const Pair& pair, char* detail, std::size_t capacity, bool restarted);
#endif

struct Device {
    virtual ~Device() = default;
    virtual bool mayContain(Key) { return true; }
    // An empty bank denotes an absent physical file. A present but empty
    // record is returned as one invalid byte so it cannot mask corruption.
    virtual Result fetch(Key key, Pair& pair) = 0;
    virtual Result store(Key key, unsigned bank, const Bytes& record, bool mirror) = 0;
    // Only the native service supports grouped publication.
    virtual Result progress(ProgressGroup&, bool) { return Result::invalidPath; }
    // Optional startup read. Never used by a write or its verification.
    virtual Result play(ProgressRecord&, ProgressRecord&) { return Result::invalidPath; }
};
Device& device();
// Only called while a serialized storage operation owns the device.
void discardCachedReads() noexcept;
// Called only inside the serialized profile gate.
#if (defined(BARONY_PS3) || defined(BARONY_SAVEDATA_TEST)) && \
    (!defined(BARONY_PS3_DEBUG_PROFILE) || defined(BARONY_NATIVE_GAME)) && !defined(BARONY_PS3_STORAGE_PROBE)
inline constexpr bool nativeWorker = true;
bool foregroundThread() noexcept;
bool startProfileWorker(void (*work)()) noexcept;
bool joinProfileWorker() noexcept;
#else
inline constexpr bool nativeWorker = false;
inline bool foregroundThread() noexcept { return false; }
inline bool startProfileWorker(void (*)()) noexcept { return false; }
inline bool joinProfileWorker() noexcept { return true; }
#endif

struct Journal {
    Device& media;
    Result load(Key key, Bytes& bytes, std::time_t& stamp);
    // A null payload is a permanent deletion. Mirror its tombstone into
    // both banks to prevent resurrecting a previous character after death.
    Result commit(Key key, const Bytes* bytes, std::time_t stamp);
};

} // namespace barony::storage::detail
