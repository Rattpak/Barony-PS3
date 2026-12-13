#pragma once

namespace barony::storage {
// Only for menu probes. Definitively absent slots need no JSON reader.
// A positive result still requires normal validation before use.
bool mayContainSave(const char* path) noexcept;
}
