#include "startup_probe/audio_clock.h"

#include <cassert>
#include <cmath>

using sportscompiled::probe::AudioClock;

int main() {
    AudioClock clock;
    for (int i = 0; i < 1000; ++i)
        assert(clock.Observe(i % 2 ? 110 : 81) == 1.f);

    // Simulate five minutes on a device with a 0.7% clock mismatch. Read
    // in 16 ms chunks. Without feedback the queue would run dry or overflow.
    for (float device : {0.993f, 1.007f}) {
        AudioClock controller;
        double depth = AudioClock::kTargetMs;
        unsigned time = 0;
        float previous = 1.f;
        for (unsigned i = 0; i < 100'000; ++i) {
            float ratio = controller.Observe(static_cast<float>(depth));
            assert(ratio >= .99f && ratio <= 1.01f);
            assert(std::abs(previous - ratio) < .00051f);
            depth += 3;
            time += 3;
            if (time >= 16) {
                time -= 16;
                depth -= 16 * device * ratio;
            }
            assert(depth > 40 && depth < 152);
            previous = ratio;
        }
        assert(std::abs(previous * device - 1) < .001f);
    }
}
