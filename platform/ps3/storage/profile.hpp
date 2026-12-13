#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <vector>

namespace barony::storage {

// Upstream still builds paths relative to outputdir. For the savedata backend
// this prefix is logical only. No attempt is made to mount a user home.
const char* profileRoot() noexcept;
bool managed(const char* path) noexcept;
using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t maxPayload = 4 * 1024 * 1024;
enum class Result {
    ok, missing, invalidPath, invalidSize, corrupt, incompatible, wrongOwner,
    noSpace, noMemory, busy, io, verification
};
const char* description(Result result) noexcept;

// Report an error to callers even when serialization itself succeeded.
Result read(const char* path, Bytes& bytes, std::time_t& stamp) noexcept;
Result write(const char* path, const Bytes& bytes, std::time_t stamp) noexcept;
Result erase(const char* path) noexcept;
bool exists(const char* path) noexcept;

// Only for a terminal player death. Success accepts a request, whose
// verification result is delivered by pollDeath on the game thread.
// File-backed development builds complete inline, like ordinary erase().
Result eraseOnDeath(const char* path) noexcept;
bool deathPending() noexcept;
bool pollDeath(Result& result) noexcept;

// Optional main-thread presentation while a sysutil worker is running.
// Register before opening any files. Never issue a save from this function.
void setWaitPump(void (*present)(bool writing)) noexcept;

} // namespace barony::storage
