#pragma once

struct view_t;
struct map_t;
namespace barony::spu {
// One camera at a time. These calls bracket lightmap and minimap work.
void beginVisibility(map_t&, view_t&);
void finishVisibility(map_t&, view_t&);
// Bits 0..4 describe the center and neighbors at +1,+height,-1,-height.
// Absent if the lightmap starts before the SPU finishes the mask.
const unsigned char* tileMask(const map_t&, const view_t&);
}
