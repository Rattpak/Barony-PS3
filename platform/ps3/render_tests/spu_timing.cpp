#include "../spu/timing.hpp"
#include <cstdlib>

static void check(bool good) { if (!good) std::abort(); }

int main()
{
    constexpr unsigned hz = 79800000;
    barony::spu::Timing t{};
    check(!t.take(0).valid);
    t.outstanding = true;
    t.complete(false, hz / 1000);
    t.complete(false, hz / 1000); // same ticket seen again at finish
    t.outstanding = true;
    t.complete(true, hz / 2000);
    t.wait += 97;
    ++t.missed;
    t.outstanding = true;
    auto w = t.take(hz);
    check(w.valid && w.jobs == 2 && w.viewUs == 1000 && w.roofUs == 500);
    check(w.missed == 1 && w.waitUs == 97 && w.peakUs == 1000);
    // A discarded result can still arrive across a sample boundary.
    t.complete(true, hz / 500);
    w = t.take(hz);
    check(w.jobs == 1 && w.viewUs == 0 && w.roofUs == 2000 && w.peakUs == 2000);
    check(!w.waitUs && !w.missed);
    t.outstanding = true;
    t.complete(false, hz / 400, true);
    w = t.take(hz);
    check(w.voxelUs == 2500 && w.peakUs == 2500 && !w.viewUs && !w.roofUs);
    t.outstanding = true;
    t.complete(false, 0);
    check(!t.take(hz).valid);
    w = t.take(hz);
    check(w.valid && !w.jobs && !w.peakUs);
}
