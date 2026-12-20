#pragma once
// Fast software BC1-BC5 (DXT1/DXT3/DXT5/DXT5A/DXN) decoder for mobile GPUs
// (Adreno, Mali, PowerVR, Xclipse) that lack hardware textureCompressionBC.
// Supports both full-resolution RGBA8 decode and 2x2 fast half-res decode for
// low-RAM / entry-level 64-bit phones (4x less VRAM & memory bandwidth).
#include <cstddef>
#include <cstdint>

namespace android_gpu {

enum class BcFormat : uint8_t {
    BC1_RGBA,   // DXT1 (8 bytes / 4x4 block)
    BC2_RGBA,   // DXT2/3 (16 bytes / 4x4 block)
    BC3_RGBA,   // DXT4/5 (16 bytes / 4x4 block)
    BC4_UNORM,  // DXT5A / ATI1 (8 bytes / 4x4 block -> RGBA8 with R=val)
    BC4_SNORM,
    BC5_UNORM,  // DXN / ATI2 (16 bytes / 4x4 block -> RGBA8 with R=x, G=y, B=0, A=255)
    BC5_SNORM,
};

// Decodes a single mip level from BC blocks into tightly packed RGBA8 pixels.
// If half_res is true and width >= 2 && height >= 2, emits a fast (width/2)x(height/2)
// box-filtered RGBA8 image directly during block decoding (zero extra allocation).
void DecodeBcToRgba8(BcFormat fmt, const uint8_t* src, uint32_t width, uint32_t height,
                     uint8_t* dst, uint32_t dst_pitch_bytes, bool half_res = false);

// Computes output RGBA8 dimensions and byte count for a given BC level.
inline void BcOutputSize(uint32_t width, uint32_t height, bool half_res,
                         uint32_t& out_w, uint32_t& out_h, size_t& out_bytes) {
    if (half_res && width >= 2 && height >= 2) {
        out_w = width >> 1;
        out_h = height >> 1;
    } else {
        out_w = width ? width : 1;
        out_h = height ? height : 1;
    }
    out_bytes = size_t(out_w) * size_t(out_h) * 4u;
}

}  // namespace android_gpu
