#include "startup_probe/baseball_hit.h"

#include <cassert>

using namespace sportscompiled::probe;
using Event = BaseballHit::Event;

static Event Track(BaseballHit& batting, float x, float z) {
    return batting.Observe(BaseballPosition{x, 8, z});
}

static BaseballHit Pitch() {
    BaseballHit batting;
    const auto rest = batting.Acceleration();
    for (int depth = 70; depth >= 28; depth -= 2) {
        assert(Track(batting, depth, depth) == Event::None);
    }
    assert(Track(batting, 26, 26) == Event::Swing);
    assert(batting.Acceleration() != rest);
    for (int depth = 24; depth >= 6; depth -= 2) {
        assert(Track(batting, depth, depth) == Event::None);
    }
    return batting;
}

int main() {
    auto batting = Pitch();
    assert(Track(batting, 9, 7) == Event::Contact);
    for (int i = 1; i < 13; ++i) assert(Track(batting, 9 + 4 * i, 7 + i) == Event::None);
    assert(Track(batting, 65, 21) == Event::Hit);
    assert(Track(batting, 70, 24) == Event::None);
    assert(batting.Acceleration() == (RemoteAccel{128, 154, 128}));

    auto miss = Pitch();
    for (int i = 4; i >= -32; i -= 2) assert(Track(miss, i, i) == Event::None);
    for (int i = -30; i <= 60; i += 2) assert(Track(miss, i, i) == Event::None);

    auto lost = Pitch();
    assert(Track(lost, 9, 7) == Event::Contact);
    assert(lost.Observe(std::nullopt) == Event::None);
    assert(Track(lost, 46, 15) == Event::None);
    assert(Track(lost, 65, 21) == Event::None);
}
