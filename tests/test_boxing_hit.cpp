#include "startup_probe/boxing_hit.h"

#include <cassert>
#include <limits>

using namespace sportscompiled::probe;

int main() {
    static_assert(BoxingControls(120, 0).buttons == 0x1000);
    static_assert(BoxingControls(180, 0).buttons == 0x0C00);
    static_assert(BoxingControls(1500, 0).remote == RemoteAccel{128, 154, 128});
    static_assert(BoxingControls(1200, 12).buttons == 0);
    static_assert(BoxingControls(1200, 12).nunchuk[4] == 208);
    static_assert(BoxingControls(1205, 17).nunchuk[4] == 64);
    static_assert(BoxingControls(1210, 22).nunchuk[4] == 128);
    static_assert(BoxingControls(1234, 46).remote[2] == 208);
    static_assert(BoxingControls(1234, 46).nunchuk[4] == 128);

    BoxingHit hit;
    assert(!hit.Observe(3, 1.f));
    hit.Motion(3.f, 1.f);
    hit.Motion(1.f, 3.f);
    assert(!hit.Observe(4, .7f));
    assert(!hit.Started());
    assert(!hit.Observe(4, 1.f));
    assert(hit.Started());
    hit.Motion(3.f, 3.f);
    hit.Motion(3.f, 1.f);
    hit.Motion(0.f, 3.f);
    assert(!hit.Observe(4, .8f));
    hit.Motion(1.f, 3.f);
    assert(!hit.Observe(4, .98f));
    assert(!hit.Observe(4, -.1f));
    assert(!hit.Observe(4, std::numeric_limits<float>::quiet_NaN()));
    assert(!hit.Observe(3, .8f));
    assert(hit.Observe(4, .8f));
}
