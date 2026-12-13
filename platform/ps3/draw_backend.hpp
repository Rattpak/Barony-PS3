#pragma once
#include "picking/selection.hpp"
#include "gpu/gpu.hpp"
namespace barony::render {
bool imageQuad(gpu::Rect source, gpu::Rect destination, int textureWidth, int textureHeight,
               int viewportWidth, int viewportHeight);
void setPickSample(picking::Sample* sample);
bool pickingActive();
void destroy();
#ifdef BARONY_PS3_DEBUG_PROFILE
void profilePick(unsigned tick,const picking::Rect& camera);
void profileFrame(unsigned tick, bool menu);
void profileLight(const float* rgba, int w, int h, int x, int y, float factor);
#endif
}
