#pragma once

#include <cstdint>

struct TranslatedFunctionInfo;

namespace sportscompiled::hw { class GxInterface; }

namespace sportscompiled::probe {

const TranslatedFunctionInfo* NativeTargetEntry(uint32_t address, bool verify);
void VerifyTennisContactTarget(uint32_t player, uint32_t ball);
bool CheckTennisTargetCoverage();
bool CheckTennisTargetFixtures(hw::GxInterface& gx);

} // namespace sportscompiled::probe
