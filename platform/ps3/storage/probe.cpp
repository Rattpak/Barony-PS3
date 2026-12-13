#include "probe.hpp"
#include "probe_internal.hpp"
#include "device.hpp"

#include <cstring>
#include <string>

namespace barony::storage {
namespace {
struct Sample {
    Bytes payload;
    std::time_t stamp;
};

Sample record(char token, std::size_t length, std::time_t stamp) {
    std::string json = R"({"fixture":"savedata-v1","data":")";
    json.append(length, token);
    json += "\"}";
    return {Bytes(json.begin(), json.end()), stamp};
}

Result verify(const char* path, const Sample& expected, bool allowMissing = false,
        const Sample* alternate = nullptr) {
    Bytes data;
    std::time_t stamp = 0;
    const auto result = read(path, data, stamp);
    if (allowMissing && result == Result::missing) return Result::ok;
    if (result != Result::ok) return result;
    if (data == expected.payload && stamp == expected.stamp) return Result::ok;
    if (alternate && data == alternate->payload && stamp == alternate->stamp) return Result::ok;
    return Result::wrongOwner;
}

Result save(const char* path, const Sample& value, detail::Fault fault = detail::Fault::none) {
    detail::inject(fault);
    const auto result = write(path, value.payload, value.stamp);
    detail::inject(detail::Fault::none);
    return result;
}

bool confirmedTear(const Sample& survivor) {
    detail::Pair pair;
    if (detail::device().fetch(99, pair) != Result::ok) return false;
    // A physical file shorter than the header is represented by one byte.
    const auto valid = survivor.payload.size() + detail::headerSize;
    return (pair[0].size() == 1 && pair[1].size() == valid) ||
        (pair[1].size() == 1 && pair[0].size() == valid);
}

bool clean(const char* path) {
    detail::Pair pair;
    Bytes data;
    std::time_t stamp = 0;
    return read(path, data, stamp) == Result::missing &&
        detail::device().fetch(detail::keyOf(path), pair) == Result::ok &&
        pair[0] == pair[1] && pair[0].size() == detail::headerSize;
}
} // namespace

bool probe(const char* scenario, ProbeStage stage) {
    if (!stage || !scenario) return false;
    const bool resume = !std::strcmp(scenario, "saveresume");
    if (!resume && std::strcmp(scenario, "savecheck")) return false;
    BNY_SAVE_TRACE("begin %s\n", scenario);
    const char* step = "save_profile";
    auto fail = [&](Result status) {
        BNY_SAVE_TRACE("%s failed %s\n", step, description(status));
        stage(step, false, description(status == Result::ok ? Result::verification : status));
        return false;
    };
    try {
        const std::string root(profileRoot());
        if (root != "/savedata/BNYD30001-TEST") return fail(Result::wrongOwner);
        const auto marker = root + "/config/config.json";
        const auto single = root + "/savegames/savegame99.baronysave";
        const auto multi = root + "/savegames/savegame99_mp.baronysave";
        const auto* sp = single.c_str();
        const auto* mp = multi.c_str();
        const Sample settings{Bytes(detail::fixtureMarker,
            detail::fixtureMarker + sizeof(detail::fixtureMarker) - 1), 17};
        const Sample first = record('a', 15303, 101);
        const Sample second = record('b', 89599, 102);
        const Sample partner = record('p', 32769, 202);
        BNY_SAVE_TRACE("read marker\n");
        auto status = verify(marker.c_str(), settings);
        BNY_SAVE_TRACE("marker %s\n", description(status));
        const bool fresh = status == Result::missing;
        if (fresh && !resume) {
            status = save(marker.c_str(), settings);
            if (status == Result::ok) status = verify(marker.c_str(), settings);
        }
        if (status != Result::ok) return fail(status);
        // Check both logical slots before replacing either, including
        // when the last run stopped midway through initialization.
        status = verify(sp, second, !resume, resume ? nullptr : &first);
        if (status != Result::ok) return fail(status);
        status = verify(mp, partner, !resume, resume ? nullptr : &first);
        if (status != Result::ok) return fail(status);
        stage(step, true, fresh ? "BNYD30001-TEST new marker" : "BNYD30001-TEST marker verified");
        if (!resume) {
            step = "save_generations";
            for (const char* path : {sp, mp}) {
                status = save(path, first);
                if (status != Result::ok) return fail(status);
                const auto& latest = path == sp ? second : partner;
                status = save(path, latest);
                if (status != Result::ok) return fail(status);
                status = verify(path, latest);
                if (status != Result::ok) return fail(status);
            }
            stage(step, true, "SP99 MP99 two generations each");
            step = "save_recovery";
            status = save(sp, first, detail::Fault::full);
            if (status != Result::noSpace) return fail(status);
            status = verify(sp, second);
            if (status != Result::ok) return fail(status);
            status = save(sp, first, detail::Fault::torn);
            if (status != Result::verification) return fail(status);
            status = verify(sp, second);
            if (status != Result::ok || !confirmedTear(second)) return fail(status);
            stage(step, true, "simulated low space and truncated inactive bank");
            step = "save_pending";
            status = verify(mp, partner);
            if (status != Result::ok) return fail(status);
            status = verify(marker.c_str(), settings);
            if (status != Result::ok) return fail(status);
            stage(step, true, "cold resume required");
        } else {
            step = "save_restored";
            if (!confirmedTear(second)) return fail(Result::verification);
            stage(step, true, "SP99 recovered MP99 and settings unchanged");
            step = "save_deleted";
            for (const char* path : {sp, mp}) {
                status = erase(path);
                if (status != Result::ok || !clean(path)) return fail(status);
            }
            stage(step, true, "SP99 MP99 mirrored tombstones");
            step = "save_clean";
            status = verify(marker.c_str(), settings);
            if (status != Result::ok) return fail(status);
            stage(step, true, "marker retained no live characters");
        }
        return true;
    } catch (...) {
        detail::inject(detail::Fault::none);
        return fail(Result::noMemory);
    }
}
} // namespace barony::storage
