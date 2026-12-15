// Exercise the game-side dispatch with a synchronous copy of the SPU kernel.
// The mock never treats an abandoned DMA as ready until explicitly released.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define __PPU__ 1
#include "../roof_cover.hpp"
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::abort(); } } while(0)

namespace barony::platform {
void log(const char*) {}
}
namespace barony::spu {
RoofCells src{},dst{};
bool busy=false,late=false,disabled=false,drop=false;
bool ready() { return !disabled && !busy; }
bool done() { return busy && !late; }
void* input() { CHECK(ready()); return &src; }
const void* output() { CHECK(!busy && !late); return &dst; }
bool submit(unsigned count,unsigned bytes,unsigned size,const void* arg,unsigned params) {
    CHECK(ready() && count==1 && size==bytes && params==sizeof(RoofJob));
    const auto& p=*static_cast<const RoofJob*>(arg);
    CHECK(p.kind==BARONY_ROOF && bytes==p.w*sizeof src.row[0]);
    if(drop) return false;
    busy=true;
    roof_solve(&p,&src,&dst);
    return true;
}
bool finish(unsigned timeout) {
    CHECK(busy && timeout==0);
    if(late) return false;
    busy=false;
    return true;
}
}

int main() {
    using namespace barony;
    using namespace barony::render::roof;
    Layer l{};
    auto frame=[&](float eye) {
        l.begin(48,48,eye+.5f,1,3.5f);
        l.viewport={0,0,1920,1080};
        l.grid.cells[7][3]=Grid::Under | ((Grid::West|Grid::East)<<8);
        l.finish();
        CHECK(l.ready);
    };
    auto verify=[&](bool pending) {
        CHECK(l.pending==pending);
        l.resolve();
        CHECK(!l.pending && l.solution.blocked(7,3) && !l.solution.blocked(3,3));
    };
    frame(3); verify(true);
    frame(3); verify(false);
    CHECK(l.generation==1);
    spu::late=true;
    frame(4); verify(true);
    CHECK(spu::busy);
    frame(5); verify(false);
    spu::busy=spu::late=false;
    frame(6); CHECK(l.pending);
    l.reset();
    CHECK(!l.ready && l.valid && !spu::busy);
    frame(6); verify(false);
    frame(5); CHECK(l.pending);
    spu::late=true;
    l.reset();
    CHECK(!l.ready && !l.valid && spu::busy);
    spu::busy=spu::late=false;
    frame(5); verify(true);
    spu::drop=true;
    frame(7); verify(false);
    spu::disabled=true;
    frame(8); verify(false);
    std::puts("PASS roof dispatch, reused view, late DMA, unused view, rejected dispatch and PPU fallback");
}
