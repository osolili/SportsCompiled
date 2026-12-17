#pragma once

#include "startup_probe/host_audio.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

namespace sportscompiled::probe {

// All counters refer to completed host presentations. Keep individual
// intervals for exact percentiles, and break the clock across cutscenes.
class FrameTiming {
public:
    using Clock = std::chrono::steady_clock;

    struct Sample {
        Clock::time_point time;
        uint32_t game_frame;
        double draw_ms;
        double present_ms;
        uint64_t storage_bytes;
        HostAudioStatus audio;
        double surface_ms = 0;
        uint64_t uniform_bytes = 0;
        uint32_t draw_calls = 0;
        Clock::time_point submitted_at{};
        unsigned match = 0, point = 0, match_frame = 0;
    };

    struct Slowest {
        Sample frame{};
        double ms = 0;
        double before_submit_ms = 0, after_submit_ms = 0;
        bool split = false;
    };

    struct Summary {
        size_t intervals = 0;
        double seconds = 0, fps = 0, game_hz = 0;
        double median_ms = 0, p95_ms = 0, max_ms = 0;
        double mean_draw_ms = 0, mean_present_ms = 0;
        double mean_storage_mib = 0, peak_storage_mib = 0;
        unsigned over_33ms = 0, over_50ms = 0;
        uint64_t dropped_audio_frames = 0;
        unsigned empty_audio_periods = 0;
        double mean_surface_ms = 0, peak_surface_ms = 0;
        uint64_t game_updates = 0;
        uint32_t largest_gap = 0;
        double mean_uniform_mib = 0, peak_uniform_mib = 0, mean_draw_calls = 0;
        Slowest slowest{};
    };

    void Break() {
        continuous_ = false;
        window_intervals_ = 0;
        window_seconds_ = recent_fps_ = 0;
    }
    size_t Size() const { return intervals_.size(); }
    double Seconds() const { return seconds_; }
    double RecentFps() const { return recent_fps_; }

    void Present(const Sample& sample) {
        if (continuous_ && sample.time > previous_.time) {
            const auto elapsed = sample.time - previous_.time;
            const auto ms = std::chrono::duration<double, std::milli>(elapsed).count();
            if (ms > slowest_.ms) {
                slowest_ = {sample, ms};
                // This display interval straddles submission. Drawing can
                // begin before the previous swap, so its time is separate.
                if (sample.submitted_at != Clock::time_point{} &&
                    previous_.time <= sample.submitted_at && sample.submitted_at <= sample.time) {
                    slowest_.split = true;
                    slowest_.before_submit_ms = std::chrono::duration<double, std::milli>(
                        sample.submitted_at - previous_.time).count();
                    slowest_.after_submit_ms = ms - slowest_.before_submit_ms;
                }
            }
            intervals_.push_back(ms);
            seconds_ += ms / 1000.;
            // The TV counter spans one second of adjacent presentations.
            // Keep it independent of the longer console report windows.
            ++window_intervals_;
            window_seconds_ += ms / 1000.;
            if (window_seconds_ >= 1.) {
                recent_fps_ = window_intervals_ / window_seconds_;
                window_seconds_ = 0;
                window_intervals_ = 0;
            }
            const auto updates = sample.game_frame - previous_.game_frame;
            frames_ += updates;
            largest_gap_ = std::max(largest_gap_, updates);
            draw_ms_ += sample.draw_ms;
            present_ms_ += sample.present_ms;
            surface_ms_ += sample.surface_ms;
            max_surface_ms_ = std::max(max_surface_ms_, sample.surface_ms);
            storage_ += sample.storage_bytes;
            peak_ = std::max(peak_, sample.storage_bytes);
            uniforms_ += sample.uniform_bytes;
            peak_uniforms_ = std::max(peak_uniforms_, sample.uniform_bytes);
            draws_ += sample.draw_calls;
            over_33_ += ms > 1000. / 30;
            over_50_ += ms > 50;
            dropped_ += sample.audio.dropped_frames - previous_.audio.dropped_frames;
            empty_ += sample.audio.empty_periods - previous_.audio.empty_periods;
        }
        previous_ = sample;
        continuous_ = true;
    }

    Summary Take() {
        if (intervals_.empty()) return {};
        std::sort(intervals_.begin(), intervals_.end());
        const auto n = intervals_.size();
        constexpr double mib = 1024. * 1024.;
        const Summary result{
            n, seconds_, n / seconds_, frames_ / seconds_,
            intervals_[(n - 1) / 2], intervals_[n - 1 - n / 20], intervals_.back(),
            draw_ms_ / n, present_ms_ / n, storage_ / mib / n, peak_ / mib,
            over_33_, over_50_, dropped_, empty_,
            surface_ms_ / n, max_surface_ms_,
            frames_, largest_gap_,
            uniforms_ / mib / n, peak_uniforms_ / mib, static_cast<double>(draws_) / n,
            slowest_,
        };
        // Preserve the previous sample across consecutive report windows.
        intervals_.clear();
        slowest_ = {};
        seconds_ = draw_ms_ = present_ms_ = surface_ms_ = max_surface_ms_ = 0;
        frames_ = storage_ = peak_ = dropped_ = 0;
        uniforms_ = peak_uniforms_ = draws_ = 0;
        largest_gap_ = 0;
        over_33_ = over_50_ = empty_ = 0;
        return result;
    }

private:
    bool continuous_ = false;
    Sample previous_{};
    Slowest slowest_{};
    std::vector<double> intervals_;
    double seconds_ = 0, draw_ms_ = 0, present_ms_ = 0;
    double surface_ms_ = 0, max_surface_ms_ = 0;
    double recent_fps_ = 0, window_seconds_ = 0;
    unsigned window_intervals_ = 0;
    uint64_t frames_ = 0, storage_ = 0, peak_ = 0, dropped_ = 0;
    uint64_t uniforms_ = 0, peak_uniforms_ = 0, draws_ = 0;
    uint32_t largest_gap_ = 0;
    unsigned over_33_ = 0, over_50_ = 0, empty_ = 0;
};

} // namespace sportscompiled::probe
