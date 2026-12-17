#pragma once

#include <bit>
#include <cstdint>

namespace sportscompiled::renderer {

// GX shares its 20 position and texture matrix slots. An unindexed draw
// needs the current position/normal pair and the fixed texture transforms
// used by this shader. Texture generators can also name a position slot.
// Keep that slot independent of changes to the current position matrix.
class MatrixLayout {
public:
    static constexpr unsigned positions = 10;
    static constexpr unsigned slots = 20;

    // A per-vertex matrix index can choose a different slot for every
    // vertex. Preserve the entire original indexing scheme in that case.
    void UseVertexIndices() {
        compact_ = false;
        fixed_ = (1u << slots) - 1;
    }
    void UseTexture(unsigned slot) {
        if (slot < slots) fixed_ |= 1u << slot;
    }
    bool SinglePosition() const { return compact_; }
    unsigned PositionTextureCount() const { return compact_ + std::popcount(fixed_); }
    unsigned NormalCount() const { return compact_ ? 1 : positions; }
    unsigned TextureIndex(unsigned slot) const {
        return slot < slots ? compact_ + std::popcount(fixed_ & ((1u << slot) - 1)) : 0;
    }

    template<class Append>
    void ForEachTexture(Append append) const {
        for (auto mask = fixed_; mask; mask &= mask - 1) append(unsigned(std::countr_zero(mask)));
    }

private:
    uint32_t fixed_ = 0;
    bool compact_ = true;
};

} // namespace sportscompiled::renderer
