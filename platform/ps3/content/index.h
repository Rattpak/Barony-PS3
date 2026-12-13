#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum BaronyPath {
    BARONY_OUTSIDE = -1, /* no index or non-content path, use native filesystem */
    BARONY_MISSING = 0,
    BARONY_FILE = 1,
    BARONY_DIRECTORY = 2
};

/* resolved and size are optional. The path may also be the destination.
 * Only files and directories on the mounted read-only root can be resolved.
 * A short buffer yields BARONY_MISSING without touching the destination. */
enum BaronyPath barony_lookup(const char* path, char* resolved, size_t capacity, uint32_t* size);

#ifdef __cplusplus
}
#endif
