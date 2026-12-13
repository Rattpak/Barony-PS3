#include "selection.hpp"

#include <cmath>

namespace barony::picking {
namespace {

bool fits(Rect r, int w, int h)
{
    return w > 0 && h > 0 && r.x >= 0 && r.y >= 0 && r.width > 0 && r.height > 0
        && r.width <= w - r.x && r.height <= h - r.y;
}

bool contains(Rect r, Pixel p)
{
    return p.x >= r.x && p.y >= r.y && p.x - r.x < r.width && p.y - r.y < r.height;
}

int scaleCenter(unsigned relative, unsigned logical, unsigned target)
{
    return int((uint64_t(relative) * 2 + 1) * target / (uint64_t(logical) * 2));
}

// Verify the final address using division before multiplying pitches. This
// allows an incomplete final row of padding and works for a 32-bit size_t.
bool addressable(size_t bytes, size_t pitch, size_t stride,
                 unsigned width, unsigned height, size_t componentSize)
{
    if (!width || !height || !pitch || !stride || bytes < componentSize ||
        pitch < componentSize || width - 1 > (pitch - componentSize) / stride) return false;
    const size_t rowBytes = (width - 1) * stride + componentSize;
    return rowBytes <= bytes && height - 1 <= (bytes - rowBytes) / pitch;
}

bool visible(unsigned value, int x, int y)
{
    if (value == 10) return true;
    if (value == 0) return false;
    if (value == 5) return ((x ^ y) & 1) != 0;
    const unsigned shift = value < 5 ? 5 - value : value - 5;
    const unsigned mask = (1u << shift) - 1;
    return ((unsigned(x | y) & mask) == 0) == (value < 5);
}

bool finite(const Vertex &v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)
        && std::isfinite(v.w) && std::isfinite(v.u) && std::isfinite(v.v);
}

unsigned texel(double uv, unsigned extent)
{
    if (uv <= 0) return 0;
    if (uv >= 1) return extent - 1;
    return unsigned(uv * extent);
}

struct Relative {
    double x, y, w;
    double edge(const Relative &b) const { return x * b.y - y * b.x; }
    bool ownsEdge(const Relative &b, double sign) const
    {
        // Top-left fill convention in Y-up coordinates. The derivative of
        // the projected edge has this sign even when one endpoint has w < 0.
        const double dy = sign * (w * b.y - y * b.w);
        return dy < 0 || (dy == 0 && sign * (w * b.x - x * b.w) < 0);
    }
};

} // namespace

bool locate(const View &v, Pixel p, Source origin, Pixel &out)
{
    out = {-1, -1};
    if (!fits(v.camera, v.displayWidth, v.displayHeight)
        || !fits(v.render, v.targetWidth, v.targetHeight)) return false;
    if (origin != Source::Pointer) {
        if (p.y < 0 || p.y > v.displayHeight) return false;
        p.y = v.displayHeight - p.y - (origin == Source::GlReadPixel ? 1 : 0);
    }
    if (!contains(v.camera, p)) return false;
    out.x = v.render.x + scaleCenter(p.x - v.camera.x, v.camera.width, v.render.width);
    out.y = v.render.y + scaleCenter(p.y - v.camera.y, v.camera.height, v.render.height);
    return true;
}

bool readUid(const volatile uint8_t *base, size_t length, size_t pitch,
             const View &v, Pixel p, uint32_t &out)
{
    out = 0;
    if (!base || !fits(v.render, v.targetWidth, v.targetHeight) || !contains(v.render, p)
        || !addressable(length, pitch, 4, v.targetWidth, v.targetHeight, 4)) return false;
    const volatile uint8_t *color = base + size_t(p.y)*pitch + size_t(p.x)*4;
    out = decode({color[1], color[2], color[3], color[0]});
    return true;
}

Sample::Sample(const View &v, Pixel input, Source origin)
{
    if (!locate(v, input, origin, pixel)) {
        status = Error::OutsideViewport;
        return;
    }
    width = v.render.width;
    height = v.render.height;
    centerX = (pixel.x - v.render.x) * 2.0 + 1.0 - width;
    centerY = height - (pixel.y - v.render.y) * 2.0 - 1.0;
    bottomY = v.targetHeight - 1 - pixel.y;
}

bool Sample::mayCover(const Vertex &lo, const Vertex &hi) const
{
    if (status != Error::None) return false;
    if (!finite(lo) || !finite(hi)) return true; // defer malformed vertices to submit
    if (hi.w <= 0 || lo.z > hi.w || hi.z < -hi.w) return false;
    // Allow either endpoint of the W interval. In particular, an object
    // crossing the eye can still contain a visible face.
    auto axis = [&](float a, float b, double size, double center) {
        return a * size <= center * (center < 0 ? lo.w : hi.w)
            && b * size >= center * (center < 0 ? hi.w : lo.w);
    };
    return axis(lo.x, hi.x, width, centerX) && axis(lo.y, hi.y, height, centerY);
}

void Sample::submit(const Draw &draw, const Vertex &a, const Vertex &b, const Vertex &c)
{
    if (status != Error::None || draw.role == Role::Skip) return;
    if (!(draw.farDepth >= 0.f && draw.farDepth <= 1.f) || draw.dither > 10) {
        status = Error::InvalidDraw;
        return;
    }
    if (!draw.dither || (draw.role == Role::Entity && !visible(draw.dither, pixel.x, bottomY))) return;
    if (!finite(a) || !finite(b) || !finite(c)) {
        status = Error::InvalidVertex;
        return;
    }

    // Translate the query ray to the origin in homogeneous clip space.
    // The three cross products are proportional to the perspective-correct
    // weights. Clipping at this one sample avoids dividing by a vertex's w,
    // including triangles that cross the eye or the near plane.
    auto relative = [this](const Vertex &v) -> Relative {
        return {v.x*width - centerX*v.w, v.y*height - centerY*v.w, v.w};
    };
    const Relative p = relative(a), q = relative(b), r = relative(c);
    double i = q.edge(r), j = r.edge(p), k = p.edge(q);
    const double sum = i + j + k;
    if (sum == 0 || (sum < 0 && draw.cullBack)) return;
    const double sign = sum > 0 ? 1.0 : -1.0;
    i *= sign;
    j *= sign;
    k *= sign;
    if (i < 0 || j < 0 || k < 0) return;
    if ((i == 0 && !q.ownsEdge(r, sign)) || (j == 0 && !r.ownsEdge(p, sign))
        || (k == 0 && !p.ownsEdge(q, sign))) return;

    const double w = i*a.w + j*b.w + k*c.w;
    const double z = i*a.z + j*b.z + k*c.z;
    if (w <= 0 || z < -w || z > w) return;
    const uint32_t z24 = uint32_t((1.0 + z / w) * 0.5 * draw.farDepth * 0xffffff + 0.5);
    if (z24 >= depth) return;

    if (draw.coverage) {
        const AlphaMask &m = *draw.coverage;
        const unsigned columns = m.packed && m.width ? 1 + (m.width-1)/8 : m.width;
        if (!m.first || !addressable(m.length, m.pitch, m.stride, columns, m.height, 1)) {
            status = Error::InvalidMask;
            return;
        }
        const double scale = 1.0 / (i + j + k);
        const size_t x = texel((i*a.u + j*b.u + k*c.u) * scale, m.width);
        const size_t y = texel((i*a.v + j*b.v + k*c.v) * scale, m.height);
        const uint8_t coverage = m.first[y*m.pitch + (m.packed ? x/8 : x)*m.stride];
        if (!(coverage & (m.packed ? 1u << (x%8) : 255u))) return;
    }
    if (draw.depthWrite) depth = z24;
    selected = draw.role == Role::Entity ? draw.uid : 0;
}

} // namespace barony::picking
