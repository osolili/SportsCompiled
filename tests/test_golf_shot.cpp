#include "startup_probe/golf_shot.h"

#include <cassert>
#include <limits>

using namespace sportscompiled::probe;

int main() {
    static_assert(GolfButtons(368) == 0x1000);
    static_assert(GolfButtons(400) == 0);
    static_assert(GolfButtons(465) == 0x0800);
    static_assert(GolfButtons(590) == 0);
    static_assert(GolfAcceleration(300) == kRestAccel);
    static_assert(GolfAcceleration(440) == RemoteAccel{128, 154, 128});
    static_assert(GolfAcceleration(502) == RemoteAccel{124, 231, 128});
    static_assert(GolfAcceleration(530)[0] < 128);
    static_assert(GolfAcceleration(543) == GolfAcceleration(440));
    GolfShot drive;
    assert(!drive.Observe(620, {2, 0, 1000}));
    assert(!drive.Observe(400, {1, 10, 1900}));
    assert(!drive.Observe(490, {2, 10, 1000}));
    assert(!drive.Observe(650, {1, 10, 1000}));
    assert(!drive.Observe(900, {2, 10, 1899}));
    assert(!drive.Observe(950, {2, std::numeric_limits<float>::infinity(), 1000}));
    assert(drive.Observe(1040, {2, 40, 770}));
}
