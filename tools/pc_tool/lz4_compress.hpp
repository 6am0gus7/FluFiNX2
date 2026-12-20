// SPDX-License-Identifier: MIT
// Self-contained, fast raw LZ4 block compressor compatible with include/nx2link/lz4b.h
// (nx2_lz4_decompress_safe). Zero external dependencies; designed for 4 KiB..64 KiB LZ4B blocks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace nx2prep {

inline uint32_t lz4_rd32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline uint32_t lz4_hash4(uint32_t v) {
    return (v * 2654435761u) >> (32 - 12);
}

// Compresses a single block [src, src + src_size) (src_size <= 65536) into raw LZ4 block format.
// Only succeeds if compressed size is strictly less than dst_cap (caller passes src_size so
// incompressible blocks fall back to raw storage as required by LZ4B).
// Returns compressed byte count in (0, dst_cap), or 0 if block does not shrink below dst_cap.
inline size_t lz4_compress_block(const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_cap) {
    if (!src || src_size == 0 || !dst || dst_cap == 0) return 0;
    if (src_size < 13) return 0; // too small to benefit from LZ4 matches

    static constexpr size_t kHashSize = 1u << 12;
    static constexpr size_t kMinMatch = 4;
    static constexpr size_t kMfLimit = 12;
    static constexpr size_t kLastLiterals = 5;

    uint32_t table[kHashSize];
    std::memset(table, 0, sizeof(table));

    const uint8_t* const base = src;
    const uint8_t* ip = src;
    const uint8_t* anchor = src;
    const uint8_t* const iend = src + src_size;
    const uint8_t* const mflimit = iend - kMfLimit;
    const uint8_t* const matchlimit = iend - kLastLiterals;

    uint8_t* op = dst;
    uint8_t* const oend = dst + dst_cap;

    auto write_len = [&](size_t len) -> bool {
        while (len >= 255) {
            if (op >= oend) return false;
            *op++ = 255;
            len -= 255;
        }
        if (op >= oend) return false;
        *op++ = static_cast<uint8_t>(len);
        return true;
    };

    // Prime first entry and start searching at +1
    table[lz4_hash4(lz4_rd32(ip))] = 0;
    ++ip;

    while (ip < mflimit) {
        const uint8_t* match = nullptr;
        size_t step = 1;
        size_t search_miss = 64;
        for (;;) {
            const uint32_t cur_pos = static_cast<uint32_t>(ip - base);
            const uint32_t h = lz4_hash4(lz4_rd32(ip));
            const uint32_t ref_pos = table[h];
            table[h] = cur_pos;
            const uint8_t* cand = base + ref_pos;
            if (cur_pos > ref_pos && (cur_pos - ref_pos) <= 65535u && lz4_rd32(cand) == lz4_rd32(ip)) {
                match = cand;
                break;
            }
            ip += step;
            step = (++search_miss) >> 6;
            if (ip >= mflimit) break;
        }
        if (!match) break;

        // Extend match backwards while safe
        while (ip > anchor && match > base && ip[-1] == match[-1]) {
            --ip;
            --match;
        }

        // Emit literals [anchor, ip)
        const size_t lit_len = static_cast<size_t>(ip - anchor);
        if (op >= oend) return 0;
        uint8_t* token = op++;
        if (lit_len >= 15) {
            *token = 0xF0;
            if (!write_len(lit_len - 15)) return 0;
        } else {
            *token = static_cast<uint8_t>(lit_len << 4);
        }
        if (lit_len > static_cast<size_t>(oend - op)) return 0;
        if (lit_len) {
            std::memcpy(op, anchor, lit_len);
            op += lit_len;
        }

        // Emit offset (little-endian u16)
        const uint16_t off = static_cast<uint16_t>(ip - match);
        if (static_cast<size_t>(oend - op) < 2) return 0;
        op[0] = static_cast<uint8_t>(off & 0xFFu);
        op[1] = static_cast<uint8_t>(off >> 8);
        op += 2;

        // Extend match forward
        ip += kMinMatch;
        match += kMinMatch;
        const uint8_t* const match_start = ip;
        while (ip < matchlimit && *ip == *match) {
            ++ip;
            ++match;
        }
        const size_t match_extra = static_cast<size_t>(ip - match_start);
        if (match_extra >= 15) {
            *token |= 0x0F;
            if (!write_len(match_extra - 15)) return 0;
        } else {
            *token |= static_cast<uint8_t>(match_extra);
        }

        anchor = ip;
        if (ip >= mflimit) break;
        table[lz4_hash4(lz4_rd32(ip - 2))] = static_cast<uint32_t>((ip - 2) - base);
    }

    // Emit final literals [anchor, iend)
    const size_t last_lit = static_cast<size_t>(iend - anchor);
    if (op >= oend) return 0;
    if (last_lit >= 15) {
        *op++ = 0xF0;
        if (!write_len(last_lit - 15)) return 0;
    } else {
        *op++ = static_cast<uint8_t>(last_lit << 4);
    }
    if (last_lit > static_cast<size_t>(oend - op)) return 0;
    if (last_lit) {
        std::memcpy(op, anchor, last_lit);
        op += last_lit;
    }
    return static_cast<size_t>(op - dst);
}

} // namespace nx2prep
