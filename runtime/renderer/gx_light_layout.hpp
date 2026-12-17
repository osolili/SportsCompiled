#pragma once

#include <bit>
#include <cstdint>

namespace sportscompiled::renderer {

// The channel control registers select lights, while the light values
// themselves can change without recompiling a shader. Preserve GX order
// when packing the union used by RGB, alpha and emboss texture generators.
class LightLayout {
public:
    static constexpr unsigned slots = 8;

    constexpr void Include(uint8_t mask) { used_ |= mask; }
    constexpr unsigned Count() const { return std::popcount(used_); }
    constexpr unsigned Index(unsigned slot) const {
        return std::popcount(used_ & ((1u << slot) - 1u));
    }
    template<class Visit>
    constexpr void ForEach(Visit visit) const {
        for (unsigned bits = used_; bits; bits &= bits - 1)
            visit(static_cast<unsigned>(std::countr_zero(bits)));
    }

private:
    uint8_t used_ = 0;
};

} // namespace sportscompiled::renderer
