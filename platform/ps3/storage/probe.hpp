#pragma once

#ifndef BARONY_PS3_STORAGE_PROBE
#error This fixture is for the dedicated Debug savedata check only.
#endif

namespace barony::storage {
using ProbeStage = void (*)(const char*, bool, const char*);
bool probe(const char* scenario, ProbeStage stage);
}
