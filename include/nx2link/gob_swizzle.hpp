// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace nx2link {

// Exact reference formula matching Switch 2 libounce cpuwinPixelOffset (Turing 16Bx2 block-linear, 128-row blocks).
inline std::uint32_t turing_gob_pixel_offset(std::uint32_t width, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t blocks_x = ((width << 2) + 63u) >> 6;
    const std::uint32_t block_y = y >> 7;
    const std::uint32_t block_x = x >> 4;
    std::uint32_t v = blocks_x * block_y + block_x;
    v = (v << 4) + ((y >> 3) & 0xFu);
    v = (v << 1) + ((x >> 3) & 1u);
    v = (v << 1) + ((y >> 2) & 1u);
    v = (v << 1) + ((x >> 2) & 1u);
    v = (v << 2) + (y & 3u);
    return (v << 4) + ((x & 3u) << 2);
}

inline std::size_t turing_gob_required_bytes(std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || (width & 15u) != 0 || (height & 7u) != 0) return 0;
    const std::size_t blocks_x = width >> 4;
    const std::size_t total_gobs_y = height >> 3;
    const std::size_t blocks_y = (total_gobs_y + 15u) >> 4;
    const std::size_t last_gobs = total_gobs_y - (blocks_y - 1u) * 16u;
    return ((blocks_y - 1u) * blocks_x + (blocks_x - 1u)) * 8192u + last_gobs * 512u;
}

// Fast block-order RGBA8 linear -> Turing 16Bx2 block-linear swizzle for 128-row block bands [by_begin, by_end).
// Writes each 8 KiB (16x128) block sequentially in 16-byte SIMD chunks with zero per-pixel offset math.
inline void swizzle_rgba8_to_turing_gob_band(const std::uint32_t* __restrict src,
                                             std::uint8_t* __restrict dst,
                                             std::uint32_t width,
                                             std::uint32_t height,
                                             std::uint32_t by_begin,
                                             std::uint32_t by_end) {
    const std::uint32_t blocks_x = width >> 4;
    const std::uint32_t total_gobs_y = height >> 3;
    const std::uint32_t blocks_y = (total_gobs_y + 15u) >> 4;
    by_end = std::min(by_end, blocks_y);
    for (std::uint32_t by = by_begin; by < by_end; ++by) {
        const std::uint32_t gob_start = by << 4;
        const std::uint32_t gob_count = std::min<std::uint32_t>(16u, total_gobs_y - gob_start);
        std::uint8_t* __restrict band_dst = dst + static_cast<std::size_t>(by) * blocks_x * 8192u;
        for (std::uint32_t bx = 0; bx < blocks_x; ++bx) {
            std::uint8_t* __restrict block_dst = band_dst + static_cast<std::size_t>(bx) * 8192u;
            const std::uint32_t x0 = bx << 4;
            for (std::uint32_t gy = 0; gy < gob_count; ++gy) {
                std::uint8_t* __restrict gob = block_dst + static_cast<std::size_t>(gy) * 512u;
                const std::uint32_t y0 = (gob_start + gy) << 3;
                const std::uint32_t* __restrict s0 = src + static_cast<std::size_t>(y0 + 0u) * width + x0;
                const std::uint32_t* __restrict s1 = s0 + width;
                const std::uint32_t* __restrict s2 = s1 + width;
                const std::uint32_t* __restrict s3 = s2 + width;
                const std::uint32_t* __restrict s4 = s3 + width;
                const std::uint32_t* __restrict s5 = s4 + width;
                const std::uint32_t* __restrict s6 = s5 + width;
                const std::uint32_t* __restrict s7 = s6 + width;

                // Sector 0 (dx=0..3, dy=0..3)
                std::memcpy(gob +   0, s0 +  0, 16);
                std::memcpy(gob +  16, s1 +  0, 16);
                std::memcpy(gob +  32, s2 +  0, 16);
                std::memcpy(gob +  48, s3 +  0, 16);
                // Sector 1 (dx=4..7, dy=0..3)
                std::memcpy(gob +  64, s0 +  4, 16);
                std::memcpy(gob +  80, s1 +  4, 16);
                std::memcpy(gob +  96, s2 +  4, 16);
                std::memcpy(gob + 112, s3 +  4, 16);
                // Sector 2 (dx=0..3, dy=4..7)
                std::memcpy(gob + 128, s4 +  0, 16);
                std::memcpy(gob + 144, s5 +  0, 16);
                std::memcpy(gob + 160, s6 +  0, 16);
                std::memcpy(gob + 176, s7 +  0, 16);
                // Sector 3 (dx=4..7, dy=4..7)
                std::memcpy(gob + 192, s4 +  4, 16);
                std::memcpy(gob + 208, s5 +  4, 16);
                std::memcpy(gob + 224, s6 +  4, 16);
                std::memcpy(gob + 240, s7 +  4, 16);
                // Sector 4 (dx=8..11, dy=0..3)
                std::memcpy(gob + 256, s0 +  8, 16);
                std::memcpy(gob + 272, s1 +  8, 16);
                std::memcpy(gob + 288, s2 +  8, 16);
                std::memcpy(gob + 304, s3 +  8, 16);
                // Sector 5 (dx=12..15, dy=0..3)
                std::memcpy(gob + 320, s0 + 12, 16);
                std::memcpy(gob + 336, s1 + 12, 16);
                std::memcpy(gob + 352, s2 + 12, 16);
                std::memcpy(gob + 368, s3 + 12, 16);
                // Sector 6 (dx=8..11, dy=4..7)
                std::memcpy(gob + 384, s4 +  8, 16);
                std::memcpy(gob + 400, s5 +  8, 16);
                std::memcpy(gob + 416, s6 +  8, 16);
                std::memcpy(gob + 432, s7 +  8, 16);
                // Sector 7 (dx=12..15, dy=4..7)
                std::memcpy(gob + 448, s4 + 12, 16);
                std::memcpy(gob + 464, s5 + 12, 16);
                std::memcpy(gob + 480, s6 + 12, 16);
                std::memcpy(gob + 496, s7 + 12, 16);
            }
        }
    }
}

} // namespace nx2link
