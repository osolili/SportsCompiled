#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sportscompiled::renderer {

// Convert a guest array once as it enters the frame's staging buffer.
// Both the source address and the end of a validated span may be unaligned.
template<typename Component>
inline void SwapComponents(uint8_t* dst, const uint8_t* src, size_t size) {
    static_assert(sizeof(Component) == 2 || sizeof(Component) == 4);
    const size_t end = size - size % sizeof(Component);
    for (size_t i = 0; i < end; i += sizeof(Component)) {
        Component value;
        std::memcpy(&value, src + i, sizeof(value));
        if constexpr (sizeof(Component) == 4) value = __builtin_bswap32(value);
        else value = __builtin_bswap16(value);
        std::memcpy(dst + i, &value, sizeof(value));
    }
    if (end < size) std::memcpy(dst + end, src + end, size - end);
}

inline void SwapComponents(uint8_t* dst, const uint8_t* src, size_t size, uint8_t width) {
    if (width == 4) SwapComponents<uint32_t>(dst, src, size);
    else SwapComponents<uint16_t>(dst, src, size);
}

} // namespace sportscompiled::renderer
