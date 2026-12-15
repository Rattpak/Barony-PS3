#pragma once
#include <stdint.h>

// A negative first word distinguishes this command from a visibility
// job (whose first word is the positive map width).
enum { BARONY_ROOF = -1 };
typedef struct {
    int kind;
    unsigned w,h,x,z,skipWest,skipEast,skipNorth,skipSouth;
} RoofJob;
typedef struct { uint16_t row[64][64]; } RoofCells;

// Keep all comparisons with the near plane on the PPU. The SPU only
// combines face bits from the submitted geometry and nearer neighbours.
static inline RoofJob roof_job(unsigned w,unsigned h,float tx,float tz)
{
    const unsigned x=(unsigned)tx,z=(unsigned)tz;
    const RoofJob job={BARONY_ROOF,w,h,x,z,
        x+1-tx<=.375f ? x+1 : w, tx-x<=.375f ? x : 0,
        z+1-tz<=.375f ? z+1 : h, tz-z<=.375f ? z : 0};
    return job;
}

static inline unsigned roof_cell(uint16_t* out,unsigned f,unsigned fromX,unsigned fromZ)
{
    unsigned proof=fromX & fromZ & 0x101u;
    // The upper storey is reachable from an open lower storey unless
    // there is an opaque underside.
    if (!(proof & 1) && !(f & 32)) proof=0;
    *out=(uint16_t)((f & ~0x4040u) | (proof<<6));
    return proof;
}

static inline void roof_row(const RoofJob* p,const uint16_t* in,uint16_t* out,
                            const uint16_t* nearX,unsigned shiftX)
{
    const unsigned z=p->z;
    const unsigned center=nearX ? (in[z]>>shiftX) | (nearX[z]>>6) : 0x100;
    const unsigned start=roof_cell(out+z,in[z],center,0x101);
    unsigned prev=start;
    for (unsigned i=z;i>0;--i) {
        const unsigned f=in[i-1];
        const unsigned x=nearX ? (f>>shiftX) | (nearX[i-1]>>6) : 0x101;
        prev=roof_cell(out+i-1,f,x,prev | (f>>(i==p->skipSouth ? 16 : 3)));
    }
    prev=start;
    for (unsigned i=z+1;i<p->h;++i) {
        const unsigned f=in[i];
        const unsigned x=nearX ? (f>>shiftX) | (nearX[i]>>6) : 0x101;
        prev=roof_cell(out+i,f,x,prev | (f>>(i==p->skipNorth ? 16 : 2)));
    }
}

static inline void roof_solve(const RoofJob* p,const RoofCells* in,RoofCells* out)
{
    const unsigned x=p->x;
    roof_row(p,in->row[x],out->row[x],0,16);
    for (unsigned i=x;i>0;--i)
        roof_row(p,in->row[i-1],out->row[i-1],out->row[i],i==p->skipEast ? 16 : 1);
    for (unsigned i=x+1;i<p->w;++i)
        roof_row(p,in->row[i],out->row[i],out->row[i-1],i==p->skipWest ? 16 : 0);
}
