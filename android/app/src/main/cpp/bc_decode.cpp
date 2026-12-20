#include "bc_decode.h"

#include <algorithm>
#include <cstring>

namespace android_gpu {

namespace {

inline uint8_t Expand5To8(uint32_t c) { return uint8_t((c << 3) | (c >> 2)); }
inline uint8_t Expand6To8(uint32_t c) { return uint8_t((c << 2) | (c >> 4)); }

inline uint16_t ReadU16LE(const uint8_t* p) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}

inline uint32_t ReadU32LE(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline uint64_t ReadU48LE(const uint8_t* p) {
    return uint64_t(p[0]) | (uint64_t(p[1]) << 8) | (uint64_t(p[2]) << 16) |
           (uint64_t(p[3]) << 24) | (uint64_t(p[4]) << 32) | (uint64_t(p[5]) << 40);
}

inline void BuildColorPalette(uint16_t c0, uint16_t c1, bool dxt1_punchthrough, uint8_t out[4][4]) {
    uint32_t r0 = Expand5To8((c0 >> 11) & 0x1F);
    uint32_t g0 = Expand6To8((c0 >> 5) & 0x3F);
    uint32_t b0 = Expand5To8(c0 & 0x1F);

    uint32_t r1 = Expand5To8((c1 >> 11) & 0x1F);
    uint32_t g1 = Expand6To8((c1 >> 5) & 0x3F);
    uint32_t b1 = Expand5To8(c1 & 0x1F);

    out[0][0] = uint8_t(r0); out[0][1] = uint8_t(g0); out[0][2] = uint8_t(b0); out[0][3] = 255;
    out[1][0] = uint8_t(r1); out[1][1] = uint8_t(g1); out[1][2] = uint8_t(b1); out[1][3] = 255;

    if (!dxt1_punchthrough || c0 > c1) {
        out[2][0] = uint8_t((2 * r0 + r1 + 1) / 3);
        out[2][1] = uint8_t((2 * g0 + g1 + 1) / 3);
        out[2][2] = uint8_t((2 * b0 + b1 + 1) / 3);
        out[2][3] = 255;
        out[3][0] = uint8_t((r0 + 2 * r1 + 1) / 3);
        out[3][1] = uint8_t((g0 + 2 * g1 + 1) / 3);
        out[3][2] = uint8_t((b0 + 2 * b1 + 1) / 3);
        out[3][3] = 255;
    } else {
        out[2][0] = uint8_t((r0 + r1) >> 1);
        out[2][1] = uint8_t((g0 + g1) >> 1);
        out[2][2] = uint8_t((b0 + b1) >> 1);
        out[2][3] = 255;
        out[3][0] = 0; out[3][1] = 0; out[3][2] = 0; out[3][3] = 0;
    }
}

inline void BuildAlphaPaletteU(uint8_t a0, uint8_t a1, uint8_t out[8]) {
    out[0] = a0;
    out[1] = a1;
    if (a0 > a1) {
        out[2] = uint8_t((6 * a0 + 1 * a1 + 3) / 7);
        out[3] = uint8_t((5 * a0 + 2 * a1 + 3) / 7);
        out[4] = uint8_t((4 * a0 + 3 * a1 + 3) / 7);
        out[5] = uint8_t((3 * a0 + 4 * a1 + 3) / 7);
        out[6] = uint8_t((2 * a0 + 5 * a1 + 3) / 7);
        out[7] = uint8_t((1 * a0 + 6 * a1 + 3) / 7);
    } else {
        out[2] = uint8_t((4 * a0 + 1 * a1 + 2) / 5);
        out[3] = uint8_t((3 * a0 + 2 * a1 + 2) / 5);
        out[4] = uint8_t((2 * a0 + 3 * a1 + 2) / 5);
        out[5] = uint8_t((1 * a0 + 4 * a1 + 2) / 5);
        out[6] = 0;
        out[7] = 255;
    }
}

inline void BuildAlphaPaletteS(int8_t a0, int8_t a1, uint8_t out[8]) {
    auto clamp_u8 = [](int v) -> uint8_t { return uint8_t(std::clamp(v + 128, 0, 255)); };
    int s0 = a0, s1 = a1;
    out[0] = clamp_u8(s0);
    out[1] = clamp_u8(s1);
    if (s0 > s1) {
        out[2] = clamp_u8((6 * s0 + 1 * s1) / 7);
        out[3] = clamp_u8((5 * s0 + 2 * s1) / 7);
        out[4] = clamp_u8((4 * s0 + 3 * s1) / 7);
        out[5] = clamp_u8((3 * s0 + 4 * s1) / 7);
        out[6] = clamp_u8((2 * s0 + 5 * s1) / 7);
        out[7] = clamp_u8((1 * s0 + 6 * s1) / 7);
    } else {
        out[2] = clamp_u8((4 * s0 + 1 * s1) / 5);
        out[3] = clamp_u8((3 * s0 + 2 * s1) / 5);
        out[4] = clamp_u8((2 * s0 + 3 * s1) / 5);
        out[5] = clamp_u8((1 * s0 + 4 * s1) / 5);
        out[6] = 0;
        out[7] = 255;
    }
}

inline void DecodeBlock4x4(BcFormat fmt, const uint8_t* blk, uint8_t px[16][4]) {
    switch (fmt) {
        case BcFormat::BC1_RGBA: {
            uint8_t pal[4][4];
            BuildColorPalette(ReadU16LE(blk), ReadU16LE(blk + 2), true, pal);
            uint32_t bits = ReadU32LE(blk + 4);
            for (int i = 0; i < 16; ++i) {
                uint32_t idx = (bits >> (i * 2)) & 3u;
                std::memcpy(px[i], pal[idx], 4);
            }
            break;
        }
        case BcFormat::BC2_RGBA: {
            uint8_t pal[4][4];
            BuildColorPalette(ReadU16LE(blk + 8), ReadU16LE(blk + 10), false, pal);
            uint32_t bits = ReadU32LE(blk + 12);
            for (int i = 0; i < 16; ++i) {
                uint32_t idx = (bits >> (i * 2)) & 3u;
                std::memcpy(px[i], pal[idx], 3);
                uint32_t nibble = (blk[i >> 1] >> ((i & 1) * 4)) & 0x0Fu;
                px[i][3] = uint8_t(nibble | (nibble << 4));
            }
            break;
        }
        case BcFormat::BC3_RGBA: {
            uint8_t apal[8];
            BuildAlphaPaletteU(blk[0], blk[1], apal);
            uint64_t abits = ReadU48LE(blk + 2);
            uint8_t pal[4][4];
            BuildColorPalette(ReadU16LE(blk + 8), ReadU16LE(blk + 10), false, pal);
            uint32_t bits = ReadU32LE(blk + 12);
            for (int i = 0; i < 16; ++i) {
                uint32_t idx = (bits >> (i * 2)) & 3u;
                uint32_t aidx = uint32_t((abits >> (i * 3)) & 7u);
                px[i][0] = pal[idx][0];
                px[i][1] = pal[idx][1];
                px[i][2] = pal[idx][2];
                px[i][3] = apal[aidx];
            }
            break;
        }
        case BcFormat::BC4_UNORM:
        case BcFormat::BC4_SNORM: {
            uint8_t rpal[8];
            if (fmt == BcFormat::BC4_UNORM) {
                BuildAlphaPaletteU(blk[0], blk[1], rpal);
            } else {
                BuildAlphaPaletteS(int8_t(blk[0]), int8_t(blk[1]), rpal);
            }
            uint64_t rbits = ReadU48LE(blk + 2);
            for (int i = 0; i < 16; ++i) {
                uint8_t r = rpal[(rbits >> (i * 3)) & 7u];
                px[i][0] = r; px[i][1] = r; px[i][2] = r; px[i][3] = 255;
            }
            break;
        }
        case BcFormat::BC5_UNORM:
        case BcFormat::BC5_SNORM: {
            uint8_t rpal[8], gpal[8];
            if (fmt == BcFormat::BC5_UNORM) {
                BuildAlphaPaletteU(blk[0], blk[1], rpal);
                BuildAlphaPaletteU(blk[8], blk[9], gpal);
            } else {
                BuildAlphaPaletteS(int8_t(blk[0]), int8_t(blk[1]), rpal);
                BuildAlphaPaletteS(int8_t(blk[8]), int8_t(blk[9]), gpal);
            }
            uint64_t rbits = ReadU48LE(blk + 2);
            uint64_t gbits = ReadU48LE(blk + 10);
            for (int i = 0; i < 16; ++i) {
                px[i][0] = rpal[(rbits >> (i * 3)) & 7u];
                px[i][1] = gpal[(gbits >> (i * 3)) & 7u];
                px[i][2] = 0;
                px[i][3] = 255;
            }
            break;
        }
    }
}

}  // namespace

void DecodeBcToRgba8(BcFormat fmt, const uint8_t* src, uint32_t width, uint32_t height,
                     uint8_t* dst, uint32_t dst_pitch_bytes, bool half_res) {
    if (!src || !dst || width == 0 || height == 0) return;

    const bool is_8byte = (fmt == BcFormat::BC1_RGBA || fmt == BcFormat::BC4_UNORM || fmt == BcFormat::BC4_SNORM);
    const size_t blk_bytes = is_8byte ? 8u : 16u;
    const uint32_t bx_count = (width + 3u) >> 2;
    const uint32_t by_count = (height + 3u) >> 2;
    const bool do_half = half_res && width >= 2 && height >= 2;
    const uint32_t out_w = do_half ? (width >> 1) : width;
    const uint32_t out_h = do_half ? (height >> 1) : height;

    uint8_t px[16][4];
    for (uint32_t by = 0; by < by_count; ++by) {
        const uint8_t* row_src = src + size_t(by) * bx_count * blk_bytes;
        for (uint32_t bx = 0; bx < bx_count; ++bx) {
            DecodeBlock4x4(fmt, row_src + size_t(bx) * blk_bytes, px);

            if (!do_half) {
                const uint32_t max_y = std::min<uint32_t>(4, out_h - by * 4);
                const uint32_t max_x = std::min<uint32_t>(4, out_w - bx * 4);
                for (uint32_t y = 0; y < max_y; ++y) {
                    uint8_t* out = dst + size_t(by * 4 + y) * dst_pitch_bytes + size_t(bx * 4) * 4;
                    std::memcpy(out, px[y * 4], size_t(max_x) * 4);
                }
            } else {
                // Fast 2x2 box filter straight from decoded 4x4 block -> 2x2 output pixels
                const uint32_t ox_base = bx * 2;
                const uint32_t oy_base = by * 2;
                for (uint32_t sy = 0; sy < 2; ++sy) {
                    const uint32_t oy = oy_base + sy;
                    if (oy >= out_h) break;
                    uint8_t* out = dst + size_t(oy) * dst_pitch_bytes + size_t(ox_base) * 4;
                    for (uint32_t sx = 0; sx < 2; ++sx) {
                        const uint32_t ox = ox_base + sx;
                        if (ox >= out_w) break;
                        const uint8_t* p0 = px[(sy * 2) * 4 + (sx * 2)];
                        const uint8_t* p1 = px[(sy * 2) * 4 + (sx * 2 + 1)];
                        const uint8_t* p2 = px[(sy * 2 + 1) * 4 + (sx * 2)];
                        const uint8_t* p3 = px[(sy * 2 + 1) * 4 + (sx * 2 + 1)];
                        out[sx * 4 + 0] = uint8_t((p0[0] + p1[0] + p2[0] + p3[0] + 2) >> 2);
                        out[sx * 4 + 1] = uint8_t((p0[1] + p1[1] + p2[1] + p3[1] + 2) >> 2);
                        out[sx * 4 + 2] = uint8_t((p0[2] + p1[2] + p2[2] + p3[2] + 2) >> 2);
                        out[sx * 4 + 3] = uint8_t((p0[3] + p1[3] + p2[3] + p3[3] + 2) >> 2);
                    }
                }
            }
        }
    }
}

}  // namespace android_gpu
