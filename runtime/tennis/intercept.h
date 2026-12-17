#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::tennis {

// RSPE01 Rev 1. Predictions are stored in reverse time order. Front players
// consider the first 11 of the 32 samples filled by the trajectory predictor.
inline constexpr uint32_t kSelectIntercept = 0x80217748;
inline constexpr uint32_t kFirstPrediction = 708;
inline constexpr uint32_t kPredictionStride = 20;
inline constexpr uint32_t kLastFrontPrediction = kFirstPrediction - 10 * kPredictionStride;
inline constexpr uint32_t kChosenPrediction = 728;
inline constexpr uint32_t kForceFirstPrediction = 768;

void SelectIntercept(CpuContext* cpu);

} // namespace sportscompiled::tennis
