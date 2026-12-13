#include "native_game.hpp"
#include "device.hpp"
#include "progress.hpp"
#include "read_cache.hpp"
#include "slots.hpp"
#include "startup.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <string_view>

namespace barony::storage {

const char* profileRoot() noexcept {
#if defined(BARONY_PS3_DEBUG_PROFILE) && defined(BARONY_DEBUG_STORAGE_FIXTURE) && !defined(BARONY_PS3)
    return "profile";
#elif defined(BARONY_PS3_DEBUG_PROFILE)
    return "/app_home/profile";
#elif defined(BARONY_PS3_STORAGE_PROBE)
    return "/savedata/BNYD30001-TEST";
#else
    return "/savedata/BNYPS3001";
#endif
}

const char* description(Result result) noexcept {
    switch (result) {
        case Result::ok: return "OK";
        case Result::missing: return "profile file missing";
        case Result::invalidPath: return "unknown profile path";
        case Result::invalidSize: return "invalid profile file size";
        case Result::corrupt: return "no valid generation";
        case Result::incompatible: return "unsupported profile version";
        case Result::wrongOwner: return "wrong profile or slot";
        case Result::noSpace: return "insufficient free space";
        case Result::noMemory: return "insufficient memory";
        case Result::busy: return "profile operation already active";
        case Result::io: return "storage I/O failed";
        case Result::verification: return "readback verification failed";
    }
    return "unknown storage error";
}

namespace detail {
Key keyOf(const char* path) noexcept {
    if (!path) return badKey;
    std::string_view file(path);
    const std::string_view root(profileRoot());
    if (file.substr(0, root.size()) != root) return badKey;
    file.remove_prefix(root.size());
    if (file.empty() || file.front() != '/') return badKey;
    file.remove_prefix(1);
    // IDs are on disk. Never reorder these entries.
    static constexpr std::string_view fixed[] = {
        "config/config.json", "savegames/scores.json", "savegames/scores_multiplayer.json",
        "savegames/achievements.json", "savegames/compendium_progress.json",
        "savegames/compendium_items.json", "savegames/compendium_items_mp.json",
        "savegames/tutorial_scores.json", "savegames/tutorial_scores_2.json"
    };
    static_assert(200 + sizeof(fixed) / sizeof(*fixed) == keyCount);
    for (Key i = 0; i < keyCount - 200; ++i) if (file == fixed[i]) return 200 + i;
    constexpr std::string_view prefix("savegames/savegame");
    if (file.substr(0, prefix.size()) != prefix) return badKey;
    file.remove_prefix(prefix.size());
    if (file.empty() || file.front() < '0' || file.front() > '9') return badKey;
    Key slot = file.front() - '0';
    file.remove_prefix(1);
    if (slot && !file.empty() && file.front() >= '0' && file.front() <= '9') {
        slot = 10 * slot + (file.front() - '0');
        file.remove_prefix(1);
    }
    if (file == ".baronysave") return slot;
    if (file == "_mp.baronysave") return 100 + slot;
    return badKey;
}

Name bankName(Key key, unsigned bank) noexcept {
    Name name{};
    if (key < keyCount && bank < 2)
        std::snprintf(name.data(), name.size(), "P%03u%c.BIN", key, bank ? 'B' : 'A');
    return name;
}

namespace {
// The CRC covers the complete header (except its own field) and payload.
// Every scalar on disk is little endian, independent of compiler and ABI.
std::uint32_t checksum(const Bytes& bytes) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> result{};
        for (unsigned i = 0; i < result.size(); ++i) {
            std::uint32_t c = i;
            for (unsigned bit = 0; bit < 8; ++bit)
                c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
            result[i] = c;
        }
        return result;
    }();
    std::uint32_t crc = ~0u;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i >= 24 && i < headerSize) continue;
        crc = (crc >> 8) ^ table[(crc ^ bytes[i]) & 0xffu];
    }
    return ~crc;
}
std::uint32_t get(const Bytes& b, unsigned offset) {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) v |= std::uint32_t(b[offset + i]) << (8 * i);
    return v;
}
void put(Bytes& b, unsigned offset, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[offset + i] = std::uint8_t(v >> (8 * i));
}
struct Entry {
    unsigned bank = 0;
    std::uint32_t generation = 0;
    std::time_t stamp = 0;
    bool redundant = false;
};

Result newest(Key key, const Pair& pair, Entry& selected) {
    Result result = Result::missing;
    unsigned complete = 0;
    for (unsigned bank = 0; bank < 2; ++bank) {
        const auto& b = pair[bank];
        if (b.empty()) continue;
        if (result == Result::missing) result = Result::corrupt;
        if (b.size() < headerSize || b.size() > maxRecord) continue;
        if (std::memcmp(b.data(), "BNY", 3) != 0) continue;
        if (b[3] != '1') return Result::incompatible;
        if (get(b, 20) != b.size() - headerSize || get(b, 24) != checksum(b)) continue;
        if (get(b, 4) != key) return Result::wrongOwner;
        std::uint32_t generation = get(b, 8);
        const std::uint64_t stamp = get(b, 12) | (std::uint64_t(get(b, 16)) << 32);
        if (!generation || stamp > std::uint64_t(std::numeric_limits<std::time_t>::max())) continue;
        if (generation == selected.generation && b != pair[selected.bank]) return Result::corrupt;
        if (generation > selected.generation)
            selected = {bank, generation, static_cast<std::time_t>(stamp)};
        if (b.size() > headerSize) ++complete;
        result = Result::ok;
    }
    selected.redundant = complete == 2;
    return result;
}

Result prepare(Key key, const Pair& pair, const Bytes* bytes, Entry& live,
        unsigned& target, bool& skip) {
    const auto result = newest(key, pair, live);
    if (result == Result::corrupt && bytes && pair[0].empty() != pair[1].empty()) {
        // Preserve an interrupted first generation and retry in the empty bank.
        target = pair[0].empty() ? 0 : 1;
    } else if (result != Result::ok && result != Result::missing) return result;
    else if (live.generation) target = 1 - live.bank;
    // Only an exact preflight with two healthy backups can suppress
    // unchanged metadata. Character timestamps affect the game hash.
    if (ReadCache::enabled && bytes && key >= 200 && live.redundant &&
            pair[live.bank].size() == headerSize + bytes->size() &&
            std::equal(bytes->begin(), bytes->end(), pair[live.bank].begin() + headerSize))
        skip = true;
    if (!bytes && (result == Result::missing || (pair[live.bank].size() == headerSize &&
            (pair[target].empty() || pair[0] == pair[1])))) skip = true;
    return !skip && live.generation == UINT32_MAX ? Result::incompatible : Result::ok;
}

Bytes encode(Key key, const Bytes* bytes, std::time_t stamp, const Entry& live) {
    Bytes next(headerSize + (bytes ? bytes->size() : 0));
    std::memcpy(next.data(), "BNY1", 4);
    put(next, 4, key);
    put(next, 8, live.generation + 1);
    put(next, 12, std::uint32_t(stamp));
    put(next, 16, std::uint32_t(std::uint64_t(stamp) >> 32));
    put(next, 20, std::uint32_t(next.size() - headerSize));
    if (bytes) std::copy(bytes->begin(), bytes->end(), next.begin() + headerSize);
    put(next, 24, checksum(next));
    return next;
}

bool published(Key key, const Pair& pair, unsigned bank, const Bytes& record) {
    Entry live;
    return pair[bank] == record && newest(key, pair, live) == Result::ok && live.bank == bank;
}
} // namespace

#ifdef BARONY_NATIVE_GAME
Result inspectNativeSlot(const Pair& pair, char* detail, std::size_t capacity, bool restarted) {
    Entry live;
    const auto status = newest(0, pair, live);
    if (status != Result::ok) return status;
    // The starter autosave and floor save must leave two healthy and
    // consecutive generations. An ordinary load can recover from just one.
    const auto& current = pair[live.bank];
    const auto& previous = pair[1 - live.bank];
    if (live.generation < 2 || live.stamp <= 0 || current.size() <= headerSize)
        return Result::verification;
    if (restarted) {
        // Restart has replaced one of the two identical, verified tombstones.
        if (previous.size() != headerSize || std::memcmp(previous.data(), "BNY1", 4) ||
                get(previous, 4) || get(previous, 12) || get(previous, 16) || get(previous, 20) ||
                get(previous, 24) != checksum(previous)) return Result::verification;
    } else if (!live.redundant) return Result::verification;
    if (get(previous, 8) != live.generation - 1) return Result::verification;
    int n = std::snprintf(detail, capacity, "bytes=%u generation=%u crc=%u stamp=%llu",
        unsigned(current.size() - headerSize), unsigned(live.generation), unsigned(get(current, 24)),
        static_cast<unsigned long long>(live.stamp));
    return n > 0 && std::size_t(n) < capacity ? Result::ok : Result::verification;
}
#endif

Result Journal::load(Key key, Bytes& bytes, std::time_t& stamp) {
    if (key >= keyCount) return Result::invalidPath;
    Pair pair;
    Result result = media.fetch(key, pair);
    if (result != Result::ok) return result;
    Entry live;
    result = newest(key, pair, live);
    if (result != Result::ok) return result;
    auto& current = pair[live.bank];
    if (current.size() == headerSize) return Result::missing;
    current.erase(current.begin(), current.begin() + headerSize);
    bytes.swap(current);
    stamp = live.stamp;
    return Result::ok;
}

Result Journal::commit(Key key, const Bytes* bytes, std::time_t stamp) {
    if (key >= keyCount) return Result::invalidPath;
    if (bytes && (bytes->empty() || bytes->size() > maxPayload)) return Result::invalidSize;
    if (std::uint64_t(stamp) > std::uint64_t(std::numeric_limits<std::time_t>::max())) return Result::io;
    Entry live;
    unsigned target = 0;
    bool singleBank = false;
    std::uint32_t priorCRC = 0;
    {
        Pair pair;
        Result result = media.fetch(key, pair);
        if (result != Result::ok) return result;
        bool skip = false;
        result = prepare(key, pair, bytes, live, target, skip);
        if (result != Result::ok || skip) return result;
        singleBank = !bytes && pair[target].empty();
        if (singleBank) priorCRC = get(pair[live.bank], 24);
    }
    Bytes next = encode(key, bytes, stamp, live);
    Result result = media.store(key, target, next, !bytes);
    bool deletingSingle = false;
    if (!bytes && singleBank && result == Result::noSpace) {
        // The first autosave has no second file. On a full drive even a
        // 28-byte mirror can require an extra KiB. Only replace the sole
        // existing record after confirming the service published nothing.
        Pair retry;
        Entry previous;
        result = media.fetch(key, retry);
        if (result != Result::ok) return result;
        if (!retry[target].empty() || newest(key, retry, previous) != Result::ok ||
                previous.bank != live.bank || previous.generation != live.generation ||
                get(retry[live.bank], 24) != priorCRC)
            return Result::verification;
        target = live.bank;
        deletingSingle = true;
        result = media.store(key, target, next, false);
    }
    if (result != Result::ok) return result;
    Pair check;
    result = media.fetch(key, check);
    if (result != Result::ok) return result;
    if (bytes) return published(key, check, target, next) ? Result::ok : Result::verification;
    if (check[target] != next || (deletingSingle ?
            !check[1 - target].empty() : check[1 - target] != next))
        return Result::verification;
    return Result::ok;
}
} // namespace detail

namespace {
std::atomic_flag active = ATOMIC_FLAG_INIT;
detail::ReadCache reads;
enum class ContinueHint : unsigned { none, checking, absent, present };
std::atomic<ContinueHint> firstPlay{ContinueHint::none};

void invalidateContinue() noexcept {
    firstPlay.store(ContinueHint::none, std::memory_order_release);
}
// A valid deletion record is still a file in a directory listing. Retain
// only the absence hint, never the payload or a positive validity decision.
std::array<bool, detail::keyCount> deleted{};
// The menu may select the first slot whose reader returns false, and
// settings initialize to defaults before load. Neither is authority to
// overwrite an unread profile after a transient I/O failure.
std::array<Result, detail::keyCount> readErrors{};

Result allowReplacement(detail::Journal& journal, detail::Key key) {
    if (key >= detail::keyCount) return Result::invalidPath;
    if (readErrors[key] == Result::ok) return Result::ok;
    Bytes prior;
    std::time_t priorStamp{};
    const auto status = journal.load(key, prior, priorStamp);
    if (status == Result::ok) return readErrors[key];
    // An interrupted first generation may still be initialized. The
    // journal checks this separately and rejects two corrupt banks.
    if (status != Result::missing && status != Result::corrupt) return status;
    readErrors[key] = Result::ok;
    return Result::ok;
}
struct Release {
    ~Release() { active.clear(std::memory_order_release); }
};

// Only the immutable, already serialized settings and first-time prompt
// may be in flight. No game/UI references are held by the writer.
struct TitleRecord {
    detail::Key key = detail::badKey;
    Bytes data;
    std::time_t stamp = 0;
};
std::array<TitleRecord, 2> titleRecords;
// The first tutorial prompt edits the exact document loaded (or created)
// during tutorial initialization. Keep that input only until title confirm.
// It never satisfies a journal preflight, a write verification or a save slot.
TitleRecord tutorialInput;
detail::Key startupTutorial = detail::badKey;
void rememberTutorial(detail::Key key, const Bytes& data, std::time_t stamp) noexcept {
    if (key != startupTutorial || key == detail::badKey) return;
    tutorialInput = {};
    if (!data.empty() && data.size() < 65536) {
        try { tutorialInput = {key, data, stamp}; }
        catch (const std::bad_alloc&) {} // the ordinary read remains available
    }
}
unsigned titleCount = 0;
bool capturingTitle = false;
std::atomic<bool> titleReady{false};
std::atomic<bool> titleFallback{false};
Result titleError = Result::ok;

Result commitWrite(detail::Journal& journal, detail::Key key, const Bytes& bytes, std::time_t stamp) {
    reads.clear();
    const auto allowed = allowReplacement(journal, key);
    if (allowed != Result::ok) return allowed;
    if (key < 200) deleted[key] = false;
    const auto status = journal.commit(key, &bytes, stamp);
    // Character writes cannot deduplicate. At this point a separate
    // cold load has already proven the exact bytes and newest bank.
    if (status == Result::ok && key < 200) reads.insert(key, bytes, stamp);
    if (status == Result::wrongOwner) readErrors[key] = status;
    return status;
}

// Only the slot number crosses threads. All later mutations use the
// same serial journal gate. The death camera never joins a live job.
std::atomic<detail::Key> pendingDeath{detail::badKey};
bool deferredDeath = false; // only accessed inside the journal gate
std::atomic<bool> deathReady{false};
Result deathResult = Result::ok;
detail::Key verifiedDeath = detail::badKey;

Result commitErase(detail::Journal& journal, detail::Key key, bool death) {
    if (key < 200) invalidateContinue();
    if (key == startupTutorial) tutorialInput = {};
    // Restart and Quit repeat the terminal erase. Only reuse a confirmed
    // tombstone while the slot and its directory snapshot are unchanged.
    if (key < 200 && key == verifiedDeath && deleted[key]) return Result::ok;
    const auto allowed = allowReplacement(journal, key);
    if (allowed != Result::ok) return allowed;
    const auto status = journal.commit(key, nullptr, 0);
    if (key < 200) deleted[key] = status == Result::ok;
    if (death && status == Result::ok) verifiedDeath = key;
    return status;
}

void publishDeath() noexcept {
    const auto key = pendingDeath.load(std::memory_order_acquire);
    try {
        detail::Journal journal{detail::device()};
        deathResult = commitErase(journal, key, true);
    } catch (const std::bad_alloc&) {
        deathResult = Result::noMemory;
    } catch (...) {
        deathResult = Result::io;
    }
    pendingDeath.store(detail::badKey, std::memory_order_release);
    deathReady.store(true, std::memory_order_release);
}

void publishTitle() noexcept {
    for (unsigned i = 0; i < titleCount; ++i) {
        auto& item = titleRecords[i];
        Result status;
        try {
            detail::Journal journal{detail::device()};
            status = commitWrite(journal, item.key, item.data, item.stamp);
        } catch (const std::bad_alloc&) {
            status = Result::noMemory;
        } catch (...) {
            status = Result::io;
        }
        if (status != Result::ok) {
            if (titleError == Result::ok) titleError = status;
            std::printf("[storage] title write %u failed: %s\n", item.key, description(status));
        }
        item = {};
    }
    titleCount = 0;
    titleReady.store(true, std::memory_order_release);
}

template<typename Action>
Result run(Action action, bool mutation = false) noexcept {
    if (active.test_and_set(std::memory_order_acquire)) return Result::busy;
    Release release;
    // The background writer owns the journal until joined. Holding the
    // gate while pumping sysutil also rejects reentrant profile callbacks.
    if (!detail::joinProfileWorker()) return Result::busy;
    // If the native worker could not start, the dead slot is already
    // invisible to gameplay. Retire it at the next ordered operation
    // (score save, restart, menu or shutdown), never on the fatal tick.
    if (deferredDeath) {
        deferredDeath = false;
        publishDeath();
    }
    // A simultaneous profile caller may have owned the gate when the
    // title callback ended. Complete that batch before the next request.
    if (titleFallback.exchange(false, std::memory_order_acquire)) {
        capturingTitle = false;
        publishTitle();
    }
    // Invalidate before preflight, including failed or interrupted writes.
    if (mutation) reads.clear();
    try {
        const auto result = action(detail::Journal{detail::device()});
        if (result != Result::ok && result != Result::missing) reads.clear();
        return result;
    } catch (const std::bad_alloc&) {
        reads.clear();
        return Result::noMemory;
    } catch (...) {
        reads.clear();
        return Result::io;
    }
}
} // namespace

TitleWrites::TitleWrites() noexcept {
    if (!detail::foregroundThread()) return;
    collecting = run([](detail::Journal) {
        if (capturingTitle) return Result::busy;
        capturingTitle = true;
        return Result::ok;
    }) == Result::ok;
}

TitleWrites::~TitleWrites() {
    if (!collecting) return;
    const auto status = run([](detail::Journal) {
        capturingTitle = false;
        tutorialInput = {};
        startupTutorial = detail::badKey;
        titleReady.store(false, std::memory_order_release);
        if (titleCount && !detail::startProfileWorker(publishTitle)) publishTitle();
        return Result::ok;
    });
    if (status != Result::ok) titleFallback.store(true, std::memory_order_release);
}

Result drainTitleWrites() noexcept {
    return run([](detail::Journal) {
        const auto status = titleError;
        titleError = Result::ok;
        titleReady.store(false, std::memory_order_release);
        return status;
    });
}

bool pollTitleWrites(Result& result) noexcept {
    if (!titleReady.load(std::memory_order_acquire) && !titleFallback.load(std::memory_order_acquire))
        return false;
    result = drainTitleWrites();
    return result != Result::busy;
}

bool primeContinue(const char* tutorialPath, bool (*anySave)()) noexcept {
    using namespace detail;
    invalidateContinue();
    if (!ReadCache::enabled || !anySave) return false;
    const auto status = run([&](Journal journal) {
        ProgressRecord tutorial, character;
        tutorial.key = keyOf(tutorialPath);
        tutorialInput = {};
        startupTutorial = (tutorial.key == 207 || tutorial.key == 208) ? tutorial.key : badKey;
        const auto result = journal.media.play(tutorial, character);
        if (result != Result::ok) return result;
        // Only validated generations enter the existing, bounded read cache.
        // Decode the actual save below, after releasing the storage gate.
        for (auto* file : {&tutorial, &character}) {
            if (file->key == badKey) continue;
            Entry live;
            const auto found = newest(file->key, file->banks, live);
            if (found == Result::missing) continue;
            if (found != Result::ok) return found;
            auto& bytes = file->banks[live.bank];
            if (bytes.size() == headerSize) {
                if (file->key < 200) deleted[file->key] = true;
                continue;
            }
            bytes.erase(bytes.begin(), bytes.begin() + headerSize);
            reads.insert(file->key, bytes, live.stamp);
        }
        firstPlay.store(ContinueHint::checking, std::memory_order_release);
        return Result::ok;
    });
    if (status != Result::ok) return false;
    try {
        const auto hint = anySave() ? ContinueHint::present : ContinueHint::absent;
        auto checking = ContinueHint::checking;
        return firstPlay.compare_exchange_strong(checking, hint, std::memory_order_acq_rel);
    } catch (...) {
        invalidateContinue();
        return false;
    }
}

bool takeContinue(bool& available) noexcept {
    // Deliberately independent of the title writer's journal gate. No slot
    // data or mutation authority crosses this one-shot presentation hint.
    const auto hint = firstPlay.exchange(ContinueHint::none, std::memory_order_acq_rel);
    if (hint != ContinueHint::present && hint != ContinueHint::absent) return false;
    available = hint == ContinueHint::present;
    return true;
}

Result primeProgressReads() noexcept {
    using namespace detail;
    if (!ReadCache::enabled) return Result::ok;
    return run([](Journal journal) {
        reads.clear();
        ProgressGroup group;
        Bytes requested;
        for (unsigned i = 0; i < group.size(); ++i) {
            group[i].key = 203 + i; // achievements, unlocks, single-player events
            group[i].value = &requested;
        }
        const auto fetched = journal.media.progress(group, false);
        if (fetched != Result::ok) return fetched;
        for (auto& item : group) {
            Entry live;
            const auto status = newest(item.key, item.banks, live);
            if (status == Result::missing) continue;
            if (status != Result::ok) return status;
            auto& bytes = item.banks[live.bank];
            bytes.erase(bytes.begin(), bytes.begin() + headerSize);
            reads.insert(item.key, bytes, live.stamp);
        }
        return Result::ok;
    });
}

void detail::discardCachedReads() noexcept {
    reads.clear();
    tutorialInput = {};
    deleted.fill(false);
    verifiedDeath = badKey;
    // Preserve readErrors. A refreshed directory listing is not a
    // successful load of a previously unreadable character.
}

bool managed(const char* path) noexcept { return detail::keyOf(path) != detail::badKey; }

bool mayContainSave(const char* path) noexcept {
    const auto key = detail::keyOf(path);
    if (key >= 200 || pendingDeath.load(std::memory_order_acquire) == key) return false;
    // Unavailable hints fall through to normal reads and error reporting.
    const auto status = run([&](detail::Journal journal) {
        return !deleted[key] && journal.media.mayContain(key) ? Result::ok : Result::missing;
    });
    return status != Result::missing;
}

Result read(const char* path, Bytes& bytes, std::time_t& stamp) noexcept {
    bytes.clear();
    stamp = 0;
    const auto key = detail::keyOf(path);
    if (key < 200 && pendingDeath.load(std::memory_order_acquire) == key) return Result::missing;
    const auto status = run([&](detail::Journal journal) {
        if (key >= detail::keyCount) return Result::invalidPath;
        // A confirmed death remains absent until a new character write
        // or a changed directory invalidates it. Direct readers bypass
        // mayContainSave(), so avoid a second native read here too.
        if (key < 200 && key == verifiedDeath && deleted[key]) return Result::missing;
        if (capturingTitle && key == tutorialInput.key && detail::foregroundThread()) {
            bytes = tutorialInput.data;
            stamp = tutorialInput.stamp;
            return Result::ok;
        }
        // Preserve the failed-probe state even if allocation throws.
        readErrors[key] = Result::io;
        auto result = Result::ok;
        if (!reads.get(key, bytes, stamp)) {
            result = journal.load(key, bytes, stamp);
            if (result == Result::ok) reads.insert(key, bytes, stamp);
        }
        if (key < 200) deleted[key] = result == Result::missing;
        if (key == startupTutorial) {
            if (result == Result::ok) rememberTutorial(key, bytes, stamp);
            else tutorialInput = {};
        }
        readErrors[key] = result == Result::missing ? Result::ok : result;
        return result;
    });
    if (key < 200 && status != Result::ok && status != Result::missing) invalidateContinue();
    return status;
}
Result write(const char* path, const Bytes& bytes, std::time_t stamp) noexcept {
    return run([&](detail::Journal journal) {
        const auto key = detail::keyOf(path);
        if (key < 200) invalidateContinue();
        if (key == verifiedDeath) verifiedDeath = detail::badKey;
        if (key == startupTutorial) tutorialInput = {};
        if (capturingTitle && detail::foregroundThread() && (key == 200 || key == 207 || key == 208) &&
                titleCount < titleRecords.size() && !bytes.empty() && bytes.size() <= 128 * 1024) {
            try {
                titleRecords[titleCount] = {key, bytes, stamp};
                ++titleCount;
                return Result::ok;
            } catch (const std::bad_alloc&) {} // Fall back to synchronous I/O.
        }
        if (titleCount) publishTitle();
        const auto status = commitWrite(journal, key, bytes, stamp);
        if (status == Result::ok) rememberTutorial(key, bytes, stamp);
        return status;
    });
}
Result erase(const char* path) noexcept {
    return run([&](detail::Journal journal) {
        return commitErase(journal, detail::keyOf(path), false);
    }, true);
}

Result eraseOnDeath(const char* path) noexcept {
    const auto key = detail::keyOf(path);
    if (key >= 200) return Result::invalidPath;
    if (pendingDeath.load(std::memory_order_acquire) == key) return Result::ok;
    return run([&](detail::Journal journal) {
        invalidateContinue();
        if (verifiedDeath == key && deleted[key]) return Result::ok;
        if constexpr (!detail::nativeWorker) return commitErase(journal, key, true);
        pendingDeath.store(key, std::memory_order_release);
        deferredDeath = !detail::foregroundThread() || !detail::startProfileWorker(publishDeath);
        return Result::ok;
    }, true);
}

bool deathPending() noexcept {
    return pendingDeath.load(std::memory_order_acquire) != detail::badKey;
}

bool pollDeath(Result& result) noexcept {
    if (!deathReady.load(std::memory_order_acquire)) return false;
    const auto status = run([&](detail::Journal) {
        if (!deathReady.exchange(false, std::memory_order_acquire)) return Result::missing;
        result = deathResult;
        return Result::ok;
    });
    return status == Result::ok;
}
bool exists(const char* path) noexcept {
    Bytes bytes;
    std::time_t stamp;
    return read(path, bytes, stamp) == Result::ok;
}

Result publishProgress(const Progress& progress, std::time_t stamp) noexcept {
    using namespace detail;
    return run([&](Journal journal) {
        if (std::uint64_t(stamp) > std::uint64_t(std::numeric_limits<std::time_t>::max()))
            return Result::io;
        ProgressGroup group;
        group[0].key = progress.multiplayerItems ? 206 : 205;
        group[0].value = &progress.items;
        group[1].key = 204;
        group[1].value = &progress.unlocks;
        group[2].key = 203;
        if (!progress.achievements.empty()) group[2].value = &progress.achievements;
        bool separate = !ReadCache::enabled;
        for (auto& file : group) {
            if (!file.value) continue;
            if (file.value->empty() || file.value->size() > maxPayload) return Result::invalidSize;
            if (file.value->size() > progressLimit) separate = true;
            const auto status = allowReplacement(journal, file.key);
            if (status != Result::ok) return status;
        }
        auto transfer = [&](bool writing) {
            const auto result = journal.media.progress(group, writing);
            if (result == Result::wrongOwner)
                for (auto& file : group) if (file.value) readErrors[file.key] = result;
            return result;
        };
        auto status = separate ? Result::invalidSize : transfer(false);
        // Retain the original 4 MiB per-file limit. Fall back only before
        // publication when concurrent buffers would exceed the group cap.
        if (status == Result::invalidSize) {
            for (auto& file : group) file.banks = {};
            for (auto& file : group) {
                if (!file.value) continue;
                status = journal.commit(file.key, file.value, stamp);
                if (status == Result::wrongOwner) readErrors[file.key] = status;
                if (status != Result::ok) return status;
            }
            return Result::ok;
        }
        if (status != Result::ok) return status;
        bool changed = false;
        for (auto& file : group) {
            if (!file.value) continue;
            Entry live;
            bool skip = false;
            status = prepare(file.key, file.banks, file.value, live, file.target, skip);
            if (status != Result::ok) return status;
            file.banks = {};
            if (!skip) {
                file.next = encode(file.key, file.value, stamp, live);
                changed = true;
            }
        }
        if (!changed) return Result::ok;
        status = transfer(true);
        if (status != Result::ok) return status;
        status = transfer(false);
        if (status != Result::ok) return status;
        for (const auto& file : group) {
            if (!file.next.empty() && !published(file.key, file.banks, file.target, file.next))
                return Result::verification;
        }
        return Result::ok;
    }, true);
}

} // namespace barony::storage
