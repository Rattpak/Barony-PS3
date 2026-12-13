#pragma once
#include "content.hpp"
#include "index.h"

namespace barony::content {
// Configure before mounting PhysicsFS, reset after closing every reader.
// This checks only the manifest. verify() checks the physical bytes.
bool loadIndex(const Root& root, std::FILE* manifest, std::string_view fingerprint, Result& result);
void resetIndex();

// PhysicsFS returns the mount path, not the actual capitalization of a
// requested asset. Restore the full physical path for direct SDL loaders.
inline void resolve(std::string& path) {
    char actual[1024];
    if (barony_lookup(path.c_str(), actual, sizeof(actual), nullptr) == BARONY_FILE)
        path = actual;
}
}
