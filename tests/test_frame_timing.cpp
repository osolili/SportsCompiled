#include "startup_probe/frame_timing.h"

#include <cassert>
#include <cmath>

using sportscompiled::probe::FrameTiming;
using namespace std::chrono_literals;

int main() {
    FrameTiming timing;
    FrameTiming::Sample sample{};
    timing.Present(sample);
    assert(timing.Take().intervals == 0);
    for (unsigned i = 0; i < 20; ++i) {
        sample.time += i == 0 ? 60ms : i == 10 ? 40ms : 15ms;
        sample.submitted_at = sample.time - 7ms;
        sample.match = 1;
        sample.point = 2;
        sample.match_frame = 380 + i;
        sample.game_frame += 2;
        sample.storage_bytes = (i == 0 ? 21 : 1) * 1024 * 1024;
        sample.uniform_bytes = (i < 10 ? 1 : 3) * 1024 * 1024;
        sample.draw_calls = 200 + i;
        sample.draw_ms = 5;
        sample.present_ms = 3;
        sample.surface_ms = i == 7 ? 11 : 1;
        ++sample.audio.empty_periods;
        sample.audio.dropped_frames += 8;
        timing.Present(sample);
    }
    assert(timing.Size() == 20);
    assert(std::abs(timing.Seconds() - .37) < 1e-6);
    const auto summary = timing.Take();
    assert(timing.Seconds() == 0);
    assert(summary.intervals == 20);
    assert(summary.game_updates == 40 && summary.largest_gap == 2);
    assert(std::abs(summary.seconds - .37) < 1e-6);
    assert(std::abs(summary.fps - 20. / .37) < 1e-5);
    assert(std::abs(summary.game_hz - 40. / .37) < 1e-5);
    assert(summary.median_ms == 15 && summary.p95_ms == 40 && summary.max_ms == 60);
    const auto& slow = summary.slowest;
    assert(slow.split && slow.before_submit_ms == 53 && slow.after_submit_ms == 7);
    assert(slow.frame.game_frame == 2 && slow.frame.match == 1 && slow.frame.point == 2);
    assert(slow.frame.match_frame == 380 && slow.frame.draw_calls == 200 && slow.frame.surface_ms == 1);
    assert(summary.over_33ms == 2 && summary.over_50ms == 1);
    assert(summary.mean_draw_ms == 5 && summary.mean_present_ms == 3);
    assert(summary.mean_surface_ms == 1.5 && summary.peak_surface_ms == 11);
    assert(summary.mean_storage_mib == 2 && summary.peak_storage_mib == 21);
    assert(summary.mean_uniform_mib == 2 && summary.peak_uniform_mib == 3);
    assert(summary.mean_draw_calls == 209.5);
    assert(summary.empty_audio_periods == 20 && summary.dropped_audio_frames == 160);
    assert(timing.Size() == 0);
    sample.time += 20ms;
    sample.surface_ms = 0;
    sample.uniform_bytes = sample.draw_calls = 0;
    ++sample.game_frame;
    timing.Present(sample);
    timing.Break();
    sample.time += 3s;
    sample.game_frame += 180;
    sample.audio.empty_periods += 30;
    timing.Present(sample);
    sample.time += 20ms;
    ++sample.game_frame;
    timing.Present(sample);
    assert(std::abs(timing.Seconds() - .04) < 1e-6);
    const auto next = timing.Take();
    assert(next.intervals == 2 && next.game_hz == 50 && next.fps == 50);
    assert(next.game_updates == 2 && next.largest_gap == 1);
    assert(next.slowest.ms == 20 && !next.slowest.split); // Old submit time predates this interval.
    assert(next.empty_audio_periods == 0 && next.dropped_audio_frames == 0);
    assert(next.mean_surface_ms == 0 && next.peak_surface_ms == 0);
    assert(next.mean_uniform_mib == 0 && next.peak_uniform_mib == 0 && next.mean_draw_calls == 0);
    timing.Break();
    assert(timing.RecentFps() == 0);
    timing.Present(sample);
    for (int frame = 0; frame < 32; ++frame) {
        sample.time += 31250us;
        sample.game_frame += 2;
        timing.Present(sample);
        if (frame == 10) timing.Take();
    }
    assert(timing.RecentFps() == 32);
    timing.Break();
    sample.time += 10s;
    timing.Present(sample);
    assert(timing.RecentFps() == 0);
}
