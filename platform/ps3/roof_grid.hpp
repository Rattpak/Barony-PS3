#pragma once
#include <cstdint>

namespace barony::render::roof {

// Each byte holds the entrance faces of one storey, low byte first.
// The caller records only opaque, depth-writing quads actually drawn.
// The eye must be in the lower storey and clear of the upper underside.
struct Grid {
    enum { West=1, East=2, North=4, South=8, Above=16, Under=32 };
    std::uint16_t cells[64][64]{};
    unsigned width=0, height=0;

    bool blocked(unsigned x,unsigned z) const {
        return x<width && z<height && (cells[x][z] & (closed<<8));
    }

    void solve(unsigned w,unsigned h,float tileX,float tileZ) {
        width=height=0;
        if(!(w<=64 && h<=64 && tileX>=0 && tileX<w && tileZ>=0 && tileZ<h)) return;
        width=w;
        height=h;
        const unsigned x0=unsigned(tileX), z0=unsigned(tileZ);

        // A ray can enter a cell only from the sides facing the eye, or
        // from below for the upper storey. For each such side we need
        // either its own quad or an already blocked nearer neighbour.
        // Solve both storeys together in bits 0 and 8. A shift of 16
        // ignores a face too close to the eye to survive near clipping.
        constexpr float margin=.375f;
        const unsigned skipSouth=tileZ-z0<=margin ? z0 : 0;
        const unsigned skipNorth=z0+1-tileZ<=margin ? z0+1 : h;
        const auto sweep=[&](unsigned x,const std::uint16_t* nearerX,unsigned shiftX) {
            auto* row=cells[x];
            const auto visit=[&](unsigned z,unsigned fromZ) {
                const unsigned f=row[z];
                const unsigned fromX=nearerX ? (f>>shiftX) | (nearerX[z]>>6) : both;
                unsigned proof=fromX & fromZ & both;
                if(!(proof & 1) && !(f & Under)) proof=0;
                row[z]=std::uint16_t((f & ~(both<<6)) | (proof<<6));
                return proof;
            };
            // The eye cell is always open below. Its own ceiling can
            // still block the upper storey.
            const unsigned start=visit(z0,nearerX ? both : 0x100u);
            unsigned prev=start;
            for(unsigned z=z0;z>0;--z) {
                const unsigned shift=z==skipSouth ? 16u : 3u; // South
                prev=visit(z-1,prev | (unsigned(row[z-1])>>shift));
            }
            prev=start;
            for(unsigned z=z0+1;z<h;++z) {
                const unsigned shift=z==skipNorth ? 16u : 2u; // North
                prev=visit(z,prev | (unsigned(row[z])>>shift));
            }
        };
        sweep(x0,nullptr,16);
        for(unsigned x=x0;x>0;--x)
            sweep(x-1,cells[x],tileX-x>margin ? 1u : 16u); // East
        for(unsigned x=x0+1;x<w;++x)
            sweep(x,cells[x-1],x-tileX>margin ? 0u : 16u); // West
    }

private:
    static constexpr unsigned closed=1u<<6;
    static constexpr unsigned both=0x101u;
};

} // namespace barony::render::roof
