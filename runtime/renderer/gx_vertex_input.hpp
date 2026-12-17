#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sportscompiled::renderer {

// The small GX vertex records in Tennis mostly contain matrix numbers
// and byte or halfword indices. Give the GPU up to four Uint8x4 inputs.
// Points and lines read other vertices while expanding a primitive.
constexpr bool UseVertexBytes(size_t stride, bool expanded) {
    return !expanded && stride != 0 && stride <= 16;
}

// GPU vertex buffers need a multiple of four bytes per vertex. The start
// offsets of the attributes within a vertex stay in GX byte order.
constexpr size_t VertexByteStride(size_t stride) {
    return (stride + 3) & ~size_t{3};
}

template<size_t Bytes>
inline void PadVertices(uint8_t* dst, const uint8_t* src, size_t count) {
    constexpr auto padded = VertexByteStride(Bytes);
    for (size_t i = 0; i < count; ++i) {
        std::memcpy(dst, src, Bytes);
        std::memset(dst + Bytes, 0, padded - Bytes);
        dst += padded;
        src += Bytes;
    }
}

inline void CopyVertexBytes(uint8_t* dst, const uint8_t* src, size_t count, size_t stride) {
    // Dispatch once per draw to keep tiny copies inline on ARM. Already
    // aligned records use the original contiguous upload.
    switch (stride) {
    case 1: return PadVertices<1>(dst, src, count);
    case 2: return PadVertices<2>(dst, src, count);
    case 3: return PadVertices<3>(dst, src, count);
    case 5: return PadVertices<5>(dst, src, count);
    case 6: return PadVertices<6>(dst, src, count);
    case 7: return PadVertices<7>(dst, src, count);
    case 9: return PadVertices<9>(dst, src, count);
    case 10: return PadVertices<10>(dst, src, count);
    case 11: return PadVertices<11>(dst, src, count);
    case 13: return PadVertices<13>(dst, src, count);
    case 14: return PadVertices<14>(dst, src, count);
    case 15: return PadVertices<15>(dst, src, count);
    default: std::memcpy(dst, src, count * stride);
    }
}

} // namespace sportscompiled::renderer
