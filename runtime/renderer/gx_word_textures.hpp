#pragma once

#include "gx_array_upload.hpp"
#include "gx_vertex_input.hpp"
#include "resources.hpp"
#include "../webgpu/gpu.hpp"

#include <string>
#include <string_view>

// OpenGL ES 3.1 allows zero vertex-stage storage buffers. V3D 4.2
// implements exactly that minimum. Give the GX byte decoders the same
// little-endian words through two integer textures instead. Direct and
// indexed attributes retain their offsets, strides and byte swapping.
namespace aurora::gfx::word_textures {

inline bool enabled() { return webgpu::g_backendType == wgpu::BackendType::OpenGLES; }

inline bool vertex_bytes(size_t stride, bool expanded) {
    return enabled() && sportscompiled::renderer::UseVertexBytes(stride, expanded);
}

Range stage_vertices(const uint8_t* data, size_t stride, size_t count, size_t alignment, bool expanded);

// Only convert when every indexed element begins on a component
// boundary. Packed color types share enum values with numeric types.
inline uint8_t swap_width(int attr, uint8_t type, uint8_t stride, bool le) {
    if (le || attr == GX_VA_CLR0 || attr == GX_VA_CLR1) return 0;
    if (type == GX_F32 && stride % 4 == 0) return 4;
    if ((type == GX_U16 || type == GX_S16) && stride % 2 == 0) return 2;
    return 0;
}

Range stage_array(const uint8_t* data, size_t length, uint8_t width);

inline constexpr uint32_t kWidth = 2048;
inline constexpr uint32_t kRowBytes = kWidth * sizeof(uint32_t);
static_assert(VertexBufferSize % kRowBytes == 0 && StorageBufferSize % kRowBytes == 0);
static_assert(VertexBufferSize / kRowBytes <= kWidth && StorageBufferSize / kRowBytes <= kWidth);

inline wgpu::Texture create(const char* label, uint32_t size) {
    const wgpu::TextureDescriptor desc{
        .label = label,
        .usage = wgpu::TextureUsage::CopyDst | wgpu::TextureUsage::TextureBinding,
        .size = {kWidth, size / kRowBytes, 1},
        .format = wgpu::TextureFormat::R32Uint,
    };
    return webgpu::g_device.CreateTexture(&desc);
}

// The render worker consumes sealed passes while the next pass is still
// being recorded. Copy through the same high-water mark as the buffer
// path. Re-upload the last partial row once more bytes are published.
inline void upload(wgpu::CommandEncoder& cmd, const wgpu::Buffer& staging, uint64_t base,
                   uint32_t& copied, uint32_t end, const wgpu::Texture& words) {
    if (end <= copied) return;
    const uint32_t first = copied / kRowBytes;
    const uint32_t rows = (end + kRowBytes - 1) / kRowBytes - first;
    const wgpu::TexelCopyBufferInfo src{
        .layout = {.offset = base + first * kRowBytes, .bytesPerRow = kRowBytes, .rowsPerImage = rows},
        .buffer = staging,
    };
    const wgpu::TexelCopyTextureInfo dst{.texture = words, .origin = {0, first, 0}};
    const wgpu::Extent3D extent{kWidth, rows, 1};
    cmd.CopyBufferToTexture(&src, &dst, &extent);
    copied = end;
}

// Specialize the pinned shader generator after it has emitted all its
// GX format helpers. On Mesa 26 GLES, a second SetImmediates can leave
// the previous draw's vertex offsets active. Use a dynamic uniform range
// for the same 64 bytes, independent of material uniform reuse.
inline void specialize(std::string& wgsl) {
    const auto replace = [&](std::string_view from, std::string_view to) {
        size_t pos = 0;
        while ((pos = wgsl.find(from, pos)) != std::string::npos) {
            wgsl.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    static_assert(kWidth == (1u << 11));
    replace("var<immediate> imm: Immediate;", "@group(1) @binding(1) var<uniform> imm: Immediate;");
    replace("var<storage, read> vbuf: array<u32>", "var vbuf: texture_2d<u32>");
    replace("var<storage, read> abuf: array<u32>", "var abuf: texture_2d<u32>");
    replace("ptr<storage, array<u32>>", "texture_2d<u32>");
    replace("&vbuf", "vbuf");
    replace("&abuf", "abuf");
    // Keep the original out-of-range result. Bound the texture address
    // before the read so both paths through select are valid.
    replace("if (word_idx < arrayLength(p)) {\n    return p[word_idx];\n  }\n  return 0u;",
            "let row = word_idx >> 11u;\n"
            "  let rows = textureDimensions(p).y;\n"
            "  let texel = vec2u(word_idx & 2047u, min(row, rows - 1u));\n"
            "  return select(0u, textureLoad(p, texel, 0).x, row < rows);");
    // Aligned and fixed-offset fetches share the same range guard as
    // general loads, including the last word of a texture row.
    wgsl.append(R"(
fn aligned_index(p: texture_2d<u32>, off: u32, le: bool) -> u32 {
  let word = load_word(p, off >> 2u);
  return bswap16((word >> ((off & 2u) * 8u)) & 65535u, le);
}
fn middle_index(p: texture_2d<u32>, off: u32, le: bool) -> u32 {
  return bswap16((load_word(p, off >> 2u) >> 8u) & 65535u, le);
}
fn crossing_index(p: texture_2d<u32>, off: u32, le: bool) -> u32 {
  let i = off >> 2u;
  let a = load_word(p, i);
  let b = load_word(p, i + 1u);
  return bswap16((a >> 24u) | ((b & 255u) << 8u), le);
}
fn halfwords(p: texture_2d<u32>, off: u32, le: bool) -> u32 {
  let v = load_word(p, off >> 2u);
  return select(((v & 0x00ff00ffu) << 8u) | ((v >> 8u) & 0x00ff00ffu), v, le);
}
fn fixed_pair(p: texture_2d<u32>, off: u32, le: bool) -> vec2u {
  let a = halfwords(p, off, le);
  return vec2u(a & 65535u, a >> 16u);
}
fn fixed_triple(p: texture_2d<u32>, off: u32, le: bool) -> vec3u {
  let a = halfwords(p, off, le);
  let b = halfwords(p, off + 4u, le);
  let high = (off & 2u) != 0u;
  let shift = select(0u, 16u, high);
  return vec3u(a >> shift, select(a >> 16u, b, high), b >> shift) & vec3u(65535u);
}
fn aligned_u16_2(p: texture_2d<u32>, off: u32, frac: u32, le: bool) -> vec2f {
  return vec2f(fixed_pair(p, off, le)) / f32(1u << frac);
}
fn aligned_u16_3(p: texture_2d<u32>, off: u32, frac: u32, le: bool) -> vec3f {
  return vec3f(fixed_triple(p, off, le)) / f32(1u << frac);
}
fn aligned_s16_2(p: texture_2d<u32>, off: u32, frac: u32, le: bool) -> vec2f {
  let value = bitcast<vec2i>(fixed_pair(p, off, le) << vec2u(16u)) >> vec2u(16u);
  return vec2f(value) / f32(1u << frac);
}
fn aligned_s16_3(p: texture_2d<u32>, off: u32, frac: u32, le: bool) -> vec3f {
  let value = bitcast<vec3i>(fixed_triple(p, off, le) << vec3u(16u)) >> vec3u(16u);
  return vec3f(value) / f32(1u << frac);
}
fn aligned_u16_1(p: texture_2d<u32>, off: u32, frac: u32, le: bool) -> f32 {
  return f32(aligned_index(p, off, le)) / f32(1u << frac);
}
fn aligned_s16_1(p: texture_2d<u32>, off: u32, frac: u32, le: bool) -> f32 {
  let value = bitcast<i32>(aligned_index(p, off, le) << 16u) >> 16;
  return f32(value) / f32(1u << frac);
}
fn aligned_f32_1(p: texture_2d<u32>, off: u32, le: bool) -> f32 {
  return bitcast<f32>(bswap32(load_word(p, off >> 2u), le));
}
fn aligned_f32_2(p: texture_2d<u32>, off: u32, le: bool) -> vec2f {
  return vec2f(aligned_f32_1(p, off, le), aligned_f32_1(p, off + 4u, le));
}
fn aligned_f32_3(p: texture_2d<u32>, off: u32, le: bool) -> vec3f {
  return vec3f(aligned_f32_2(p, off, le), aligned_f32_1(p, off + 8u, le));
}
)");
    replace("abuf[imm.fog_range_base + u32(in.pos.x)]", "load_word(abuf, imm.fog_range_base + u32(in.pos.x))");
}

} // namespace aurora::gfx::word_textures
