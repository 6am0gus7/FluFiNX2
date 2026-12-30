// SPDX-License-Identifier: MIT
#include "nx2link/sw1_container.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <sstream>
#ifdef __SWITCH2__
#include "archive.hpp"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <switch.h>
#include <zstd.h>
#else
#define NX2_LZ4B_NO_SPINLOCK
#ifdef NX2_PC_TOOL
#include <set>
#include <zstd.h>
#endif
#endif
#include "nx2link/lz4b.h"

namespace nx2link {
namespace {

uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
uint64_t rd64(const uint8_t* p) { return uint64_t(rd32(p)) | uint64_t(rd32(p + 4)) << 32; }

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return s;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t')) ++a;
    return s.substr(a);
}

bool parse_hex(const std::string& hex, uint8_t* out, size_t bytes) {
    if (hex.size() != bytes * 2) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < bytes; ++i) {
        int hi = nib(hex[i * 2]), lo = nib(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = uint8_t((hi << 4) | lo);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Portable AES-128 (FIPS-197)
constexpr uint8_t kSbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};
constexpr uint8_t kInvSbox[256] = {
    0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
    0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
    0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
    0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
    0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
    0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
    0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
    0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
    0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
    0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
    0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
    0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
    0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
    0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
    0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
    0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d
};
constexpr uint8_t kRcon[11] = {0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};

uint8_t xtime(uint8_t x) { return uint8_t((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; ++i) {
        if (b & 1) r ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return r;
}

void key_expand(const uint8_t key[16], uint8_t rk[176]) {
    std::memcpy(rk, key, 16);
    for (int i = 4; i < 44; ++i) {
        uint8_t t[4];
        std::memcpy(t, rk + (i - 1) * 4, 4);
        if (i % 4 == 0) {
            uint8_t u = t[0];
            t[0] = kSbox[t[1]] ^ kRcon[i / 4];
            t[1] = kSbox[t[2]];
            t[2] = kSbox[t[3]];
            t[3] = kSbox[u];
        }
        for (int j = 0; j < 4; ++j) rk[i * 4 + j] = rk[(i - 4) * 4 + j] ^ t[j];
    }
}

void add_rk(uint8_t s[16], const uint8_t* rk) {
    for (int i = 0; i < 16; ++i) s[i] ^= rk[i];
}

// ---------------------------------------------------------------------------
// Container / RomFS helpers
struct Entry {
    std::string name;
    uint64_t offset{};
    uint64_t size{};
};

bool read_pfs0(const Input& in, uint64_t base, uint64_t limit, std::vector<Entry>& out) {
    if (limit < 0x10) return false;
    auto hdr = in.read(base, 0x10);
    if (std::memcmp(hdr.data(), "PFS0", 4) != 0) return false;
    const uint32_t count = rd32(hdr.data() + 4);
    const uint32_t str_size = rd32(hdr.data() + 8);
    if (count == 0 || count > 4096 || str_size > (4u << 20)) return false;
    const uint64_t table_size = uint64_t(count) * 0x18;
    const uint64_t data_base = 0x10 + table_size + str_size;
    if (data_base > limit) return false;
    auto table = in.read(base + 0x10, size_t(table_size + str_size));
    const uint8_t* strings = table.data() + table_size;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* e = table.data() + i * 0x18;
        const uint64_t off = rd64(e);
        const uint64_t sz = rd64(e + 8);
        const uint32_t name_off = rd32(e + 16);
        if (name_off >= str_size || data_base + off > limit || sz > limit - (data_base + off)) continue;
        size_t len = 0;
        while (name_off + len < str_size && strings[name_off + len] != 0) ++len;
        out.push_back({std::string(reinterpret_cast<const char*>(strings + name_off), len), base + data_base + off, sz});
    }
    return !out.empty();
}

bool read_hfs0(const Input& in, uint64_t base, uint64_t limit, std::vector<Entry>& out) {
    if (limit < 0x10) return false;
    auto hdr = in.read(base, 0x10);
    if (std::memcmp(hdr.data(), "HFS0", 4) != 0) return false;
    const uint32_t count = rd32(hdr.data() + 4);
    const uint32_t str_size = rd32(hdr.data() + 8);
    if (count == 0 || count > 4096 || str_size > (4u << 20)) return false;
    const uint64_t table_size = uint64_t(count) * 0x40;
    const uint64_t data_base = 0x10 + table_size + str_size;
    if (data_base > limit) return false;
    auto table = in.read(base + 0x10, size_t(table_size + str_size));
    const uint8_t* strings = table.data() + table_size;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* e = table.data() + i * 0x40;
        const uint64_t off = rd64(e);
        const uint64_t sz = rd64(e + 8);
        const uint32_t name_off = rd32(e + 16);
        if (name_off >= str_size || data_base + off > limit || sz > limit - (data_base + off)) continue;
        size_t len = 0;
        while (name_off + len < str_size && strings[name_off + len] != 0) ++len;
        out.push_back({std::string(reinterpret_cast<const char*>(strings + name_off), len), base + data_base + off, sz});
    }
    return !out.empty();
}

void read_ctr_range(const Input& in, uint64_t nca_base, uint64_t rel_off, const uint8_t key[16],
                    const uint8_t upper_ctr[8], uint8_t* dst, size_t size) {
    const uint64_t aligned = rel_off & ~15ull;
    const size_t skip = size_t(rel_off - aligned);
    const size_t total = ((skip + size) + 15) & ~size_t(15);
    std::vector<uint8_t> tmp(total);
    in.read(nca_base + aligned, tmp.data(), total);
    uint8_t iv[16]{};
    // Nintendo NCA CTR: upper 8 bytes are big-endian generation/ctr from FS header +0x140 (stored LE in header -> reversed)
    for (int i = 0; i < 8; ++i) iv[i] = upper_ctr[7 - i];
    const uint64_t blk = aligned >> 4;
    for (int i = 0; i < 8; ++i) iv[8 + i] = uint8_t(blk >> (56 - i * 8));
#ifdef __SWITCH2__
    Aes128CtrContext ctx;
    aes128CtrContextCreate(&ctx, key, iv);
    aes128CtrCrypt(&ctx, tmp.data(), tmp.data(), total);
#else
    aes128_ctr_crypt(key, iv, tmp.data(), total);
#endif
    std::memcpy(dst, tmp.data() + skip, size);
}

void parse_nacp(const std::vector<uint8_t>& nacp, Sw1Metadata& out) {
    if (nacp.size() < 0x3090) return;
    // Prefer English/AmericanEnglish (0), then British (1), then any non-empty language slot (0..15).
    for (unsigned lang = 0; lang < 16; ++lang) {
        const uint8_t* slot = nacp.data() + lang * 0x300;
        size_t tlen = 0;
        while (tlen < 0x200 && slot[tlen] != 0) ++tlen;
        if (tlen > 0) {
            out.title.assign(reinterpret_cast<const char*>(slot), tlen);
            size_t plen = 0;
            while (plen < 0x100 && slot[0x200 + plen] != 0) ++plen;
            out.publisher.assign(reinterpret_cast<const char*>(slot + 0x200), plen);
            break;
        }
    }
    size_t vlen = 0;
    while (vlen < 0x10 && nacp[0x3060 + vlen] != 0) ++vlen;
    out.display_version.assign(reinterpret_cast<const char*>(nacp.data() + 0x3060), vlen);
    out.save_size = rd64(nacp.data() + 0x3080);
    out.journal_size = rd64(nacp.data() + 0x3088);
}

bool extract_control_romfs(const Input& in, uint64_t nca_base, const uint8_t hdr[0xC00],
                           const uint8_t body_key[16], Sw1Metadata& out) {
    // Section 0 table entry at +0x240, FS header 0 at +0x400
    const uint32_t media_start = rd32(hdr + 0x240);
    const uint32_t media_end = rd32(hdr + 0x244);
    if (media_end <= media_start) return false;
    const uint64_t sec_off = uint64_t(media_start) * 0x200;
    const uint8_t* fsh = hdr + 0x400;
    if (fsh[2] != 0) return false; // 0 = RomFS
    // IVFC header starts at fsh + 0x08; magic "IVFC"
    if (std::memcmp(fsh + 0x08, "IVFC", 4) != 0) return false;
    // IVFC header starts at fsh + 0x08 (0x10-byte header: magic, 0x20000, master_hash_size, num_levels).
    // Level 5 (data level, index 5) starts at fsh + 0x08 + 0x10 + 5 * 0x18 = fsh + 0x90.
    const uint64_t romfs_rel = rd64(fsh + 0x90);
    const uint64_t romfs_size = rd64(fsh + 0x98);
    if (romfs_size < 0x50) return false;
    const uint8_t* upper_ctr = fsh + 0x140;
    const uint64_t romfs_off = sec_off + romfs_rel;

    uint8_t rhead[0x50]{};
    read_ctr_range(in, nca_base, romfs_off, body_key, upper_ctr, rhead, sizeof(rhead));
    if (rd64(rhead) != 0x50) return false;
    const uint64_t file_meta_off = rd64(rhead + 0x38);
    const uint64_t file_meta_size = rd64(rhead + 0x40);
    const uint64_t file_data_off = rd64(rhead + 0x48);
    if (file_meta_size == 0 || file_meta_size > (2u << 20)) return false;

    std::vector<uint8_t> files(static_cast<size_t>(file_meta_size));
    read_ctr_range(in, nca_base, romfs_off + file_meta_off, body_key, upper_ctr, files.data(), files.size());

    // Walk all file entries in RomFS file metadata table
    uint64_t best_icon_off = 0, best_icon_size = 0;
    int best_icon_prio = 999;
    bool got_nacp = false;
    for (size_t pos = 0; pos + 0x20 <= files.size();) {
        const uint8_t* e = files.data() + pos;
        const uint64_t foff = rd64(e + 0x08);
        const uint64_t fsize = rd64(e + 0x10);
        const uint32_t nlen = rd32(e + 0x1C);
        const size_t step = (0x20 + nlen + 3) & ~size_t(3);
        if (pos + 0x20 + nlen > files.size() || step == 0) break;
        const std::string name(reinterpret_cast<const char*>(e + 0x20), nlen);
        const std::string low = lower_ascii(name);
        if (low == "control.nacp" && fsize >= 0x4000 && fsize <= 0x10000) {
            std::vector<uint8_t> nacp(static_cast<size_t>(fsize));
            read_ctr_range(in, nca_base, romfs_off + file_data_off + foff, body_key, upper_ctr, nacp.data(), nacp.size());
            parse_nacp(nacp, out);
            got_nacp = true;
        } else if (low.rfind("icon_", 0) == 0 && low.size() > 9 && low.substr(low.size() - 4) == ".dat" &&
                   fsize >= 64 && fsize <= (512u << 10)) {
            int prio = (low == "icon_americanenglish.dat") ? 0 : (low == "icon_britishenglish.dat" ? 1 : 2);
            if (prio < best_icon_prio) {
                best_icon_prio = prio;
                best_icon_off = foff;
                best_icon_size = fsize;
            }
        }
        pos += step;
    }
    if (best_icon_size > 0) {
        out.icon.resize(size_t(best_icon_size));
        read_ctr_range(in, nca_base, romfs_off + file_data_off + best_icon_off, body_key, upper_ctr, out.icon.data(), out.icon.size());
    }
    return got_nacp;
}

void aes128_ecb_encrypt_rk(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    std::memcpy(s, in, 16);
    add_rk(s, rk);
    for (int r = 1; r <= 10; ++r) {
        for (int i = 0; i < 16; ++i) s[i] = kSbox[s[i]];
        uint8_t t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        if (r < 10) {
            for (int c = 0; c < 4; ++c) {
                uint8_t* col = s + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                uint8_t x = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= x ^ xtime(a0 ^ a1);
                col[1] ^= x ^ xtime(a1 ^ a2);
                col[2] ^= x ^ xtime(a2 ^ a3);
                col[3] ^= x ^ xtime(a3 ^ a0);
            }
        }
        add_rk(s, rk + r * 16);
    }
    std::memcpy(out, s, 16);
}

} // namespace

void aes128_ecb_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    uint8_t rk[176];
    key_expand(key, rk);
    aes128_ecb_encrypt_rk(rk, in, out);
}

void aes128_ecb_decrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    uint8_t rk[176], s[16];
    key_expand(key, rk);
    std::memcpy(s, in, 16);
    add_rk(s, rk + 160);
    for (int r = 9; r >= 0; --r) {
        uint8_t t = s[13]; s[13] = s[9]; s[9] = s[5]; s[5] = s[1]; s[1] = t;
        t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[3]; s[3] = s[7]; s[7] = s[11]; s[11] = s[15]; s[15] = t;
        for (int i = 0; i < 16; ++i) s[i] = kInvSbox[s[i]];
        add_rk(s, rk + r * 16);
        if (r > 0) {
            for (int c = 0; c < 4; ++c) {
                uint8_t* col = s + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                col[0] = gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9);
                col[1] = gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13);
                col[2] = gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11);
                col[3] = gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14);
            }
        }
    }
    std::memcpy(out, s, 16);
}

void aes128_xts_decrypt(const uint8_t key[32], uint64_t start_sector, uint8_t* data, size_t size) {
    constexpr size_t kSector = 0x200;
    for (size_t off = 0; off + kSector <= size; off += kSector, ++start_sector) {
        uint8_t tweak[16]{};
        // Nintendo AES-XTS uses big-endian sector index in the last 8 bytes of the tweak.
        for (int i = 0; i < 8; ++i) tweak[8 + i] = uint8_t(start_sector >> (56 - i * 8));
        aes128_ecb_encrypt_block(key + 16, tweak, tweak);
        for (size_t b = 0; b < kSector; b += 16) {
            uint8_t buf[16];
            for (int i = 0; i < 16; ++i) buf[i] = data[off + b + i] ^ tweak[i];
            aes128_ecb_decrypt_block(key, buf, buf);
            for (int i = 0; i < 16; ++i) data[off + b + i] = buf[i] ^ tweak[i];
            uint8_t carry = 0;
            for (int i = 0; i < 16; ++i) {
                uint8_t next = (tweak[i] >> 7) & 1;
                tweak[i] = uint8_t((tweak[i] << 1) | carry);
                carry = next;
            }
            if (carry) tweak[0] ^= 0x87;
        }
    }
}

void aes128_ctr_crypt(const uint8_t key[16], const uint8_t iv_in[16], uint8_t* data, size_t size) {
    uint8_t rk[176];
    key_expand(key, rk);
    uint8_t ctr[16];
    std::memcpy(ctr, iv_in, 16);
    for (size_t off = 0; off < size; off += 16) {
        uint8_t ks[16];
        aes128_ecb_encrypt_rk(rk, ctr, ks);
        const size_t n = std::min<size_t>(16, size - off);
        for (size_t i = 0; i < n; ++i) data[off + i] ^= ks[i];
        for (int i = 15; i >= 0; --i) {
            if (++ctr[i] != 0) break;
        }
    }
}

ContainerKind detect_container_kind(const std::string& filename) {
    const std::string low = lower_ascii(filename);
    auto ends = [&](const char* ext) {
        const size_t n = std::strlen(ext);
        return low.size() >= n && low.compare(low.size() - n, n, ext) == 0;
    };
    if (ends(".nup")) return ContainerKind::Nup;
    if (ends(".nsp")) return ContainerKind::Nsp;
    if (ends(".nsz")) return ContainerKind::Nsz;
    if (ends(".xci")) return ContainerKind::Xci;
    return ContainerKind::Unknown;
}

PlatformKind classify_title_id(uint64_t title_id) {
    const uint8_t top = uint8_t(title_id >> 56);
    if (top == 0x01) return PlatformKind::Switch1;
    if (top == 0x04) return PlatformKind::Switch2;
    return PlatformKind::Unknown;
}

bool load_prod_keys(const std::filesystem::path& path, KeySet& out, std::string& error) {
    out = {};
    std::ifstream in(path);
    if (!in) {
        error = tr("prod.keys não encontrado", "prod.keys not found", "prod.keys no encontrado");
        return false;
    }
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = lower_ascii(trim(line.substr(0, eq)));
        const std::string v = trim(line.substr(eq + 1));
        if (k == "header_key") {
            if (parse_hex(v, out.header_key.data(), 32)) out.has_header_key = true;
        } else if (k.rfind("key_area_key_application_", 0) == 0 && k.size() == 27) {
            uint8_t idx = 0;
            std::array<uint8_t, 16> val{};
            if (parse_hex(k.substr(25), &idx, 1) && parse_hex(v, val.data(), 16)) out.kak_app[idx] = val;
        } else if (k.rfind("titlekek_", 0) == 0 && k.size() == 11) {
            uint8_t idx = 0;
            std::array<uint8_t, 16> val{};
            if (parse_hex(k.substr(9), &idx, 1) && parse_hex(v, val.data(), 16)) out.titlekek[idx] = val;
        }
    }
    if (!out.has_header_key) {
        error = tr("prod.keys sem header_key", "prod.keys missing header_key", "prod.keys no contiene header_key");
        return false;
    }
    return true;
}

bool load_default_prod_keys(const std::string& card_root, KeySet& out, std::string& found_path, std::string& error) {
    for (const char* rel : {"/switch/prod.keys", "/switch/flufinx2/prod.keys", "/switch/n-launcher/prod.keys"}) {
        const std::string full = card_root + rel;
        std::string err;
        if (load_prod_keys(std::filesystem::u8path(full), out, err)) {
            found_path = rel;
            return true;
        }
    }
    error = tr("Coloque prod.keys em /switch/prod.keys",
               "Place prod.keys in /switch/prod.keys",
               "Coloca prod.keys en /switch/prod.keys");
    return false;
}

bool read_sw1_metadata(const Input& input, const KeySet& keys, Sw1Metadata& out, std::string& error) {
    out = {};
    if (input.size() < 0x200) {
        error = tr("Arquivo muito pequeno", "File is too small", "Archivo demasiado pequeño");
        return false;
    }
    std::vector<Entry> entries;
    auto probe = input.read(0, 0x200);
    if (std::memcmp(probe.data(), "PFS0", 4) == 0) {
        out.container = ContainerKind::Nsp;
        if (!read_pfs0(input, 0, input.size(), entries)) {
            error = tr("Tabela PFS0 inválida", "Invalid PFS0 table", "Tabla PFS0 no válida");
            return false;
        }
    } else if (std::memcmp(probe.data() + 0x100, "HEAD", 4) == 0) {
        out.container = ContainerKind::Xci;
        const uint64_t hfs_off = rd64(probe.data() + 0x130);
        const uint64_t hfs_sz = rd64(probe.data() + 0x138);
        if (hfs_off >= input.size() || hfs_sz == 0 || hfs_sz > input.size() - hfs_off) {
            error = tr("Cabeçalho XCI inválido", "Invalid XCI header", "Cabecera XCI no válida");
            return false;
        }
        std::vector<Entry> parts;
        if (!read_hfs0(input, hfs_off, input.size() - hfs_off, parts)) {
            error = tr("Partição raiz HFS0 inválida", "Invalid HFS0 root partition", "Partición raíz HFS0 no válida");
            return false;
        }
        bool found_secure = false;
        for (const auto& p : parts) {
            if (lower_ascii(p.name) == "secure") {
                found_secure = read_hfs0(input, p.offset, p.size, entries);
                break;
            }
        }
        if (!found_secure) {
            error = tr("Partição secure não encontrada no XCI",
                       "Secure partition not found in XCI",
                       "Partición secure no encontrada en el XCI");
            return false;
        }
    } else {
        error = tr("Formato não reconhecido (esperado NSP/PFS0 ou XCI)",
                   "Unrecognized format (expected NSP/PFS0 or XCI)",
                   "Formato no reconocido (se esperaba NSP/PFS0 o XCI)");
        return false;
    }

    if (!keys.has_header_key) {
        error = tr("Coloque prod.keys em /switch/prod.keys",
                   "Place prod.keys in /switch/prod.keys",
                   "Coloca prod.keys en /switch/prod.keys");
        return false;
    }

    // Collect tickets (rights_id -> encrypted 16-byte title key)
    std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> tickets;
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        if (low.size() > 4 && low.substr(low.size() - 4) == ".tik" && e.size >= 0x2C0 && e.size <= 0x4000) {
            auto tik = input.read(e.offset, 0x2C0);
            std::array<uint8_t, 16> rid{}, tkey{};
            std::memcpy(tkey.data(), tik.data() + 0x180, 16);
            std::memcpy(rid.data(), tik.data() + 0x2A0, 16);
            tickets[rid] = tkey;
        }
    }

    bool found_any_nca = false;
    bool got_control = false;
    bool has_base_prog = false, has_bktr_prog = false, has_upd_tid = false, has_dlc_tid = false;
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        const bool is_nca = low.size() > 4 && low.substr(low.size() - 4) == ".nca";
        const bool is_ncz = low.size() > 4 && low.substr(low.size() - 4) == ".ncz";
        if ((!is_nca && !is_ncz) || e.size < 0xC00) continue;
        if (is_ncz && out.container == ContainerKind::Nsp) out.container = ContainerKind::Nsz;
        auto hdr = input.read(e.offset, 0xC00);
        aes128_xts_decrypt(keys.header_key.data(), 0, hdr.data(), hdr.size());
        if (std::memcmp(hdr.data() + 0x200, "NCA3", 4) != 0 && std::memcmp(hdr.data() + 0x200, "NCA2", 4) != 0) continue;
        found_any_nca = true;
        const uint8_t content_type = hdr[0x205];
        const uint64_t tid = rd64(hdr.data() + 0x210);
        if (tid != 0) {
            if ((tid & 0xFFFull) == 0x800) has_upd_tid = true;
            else if ((tid & 0xFFFull) != 0) has_dlc_tid = true;
            if (out.title_id == 0 || content_type == 0 || content_type == 2) {
                out.title_id = tid;
                out.base_title_id = tid & ~0xFFFull;
                out.platform = classify_title_id(out.base_title_id);
            }
        }
        if (content_type == 0) {
            bool nca_is_bktr = false;
            for (int i = 0; i < 4; ++i) {
                const uint32_t mend = rd32(hdr.data() + 0x244 + i * 0x10);
                if (!mend) continue;
                const uint8_t* fsh = hdr.data() + 0x400 + i * 0x200;
                if (std::memcmp(fsh + 0x110, "BKTR", 4) == 0 && std::memcmp(fsh + 0x130, "BKTR", 4) == 0) {
                    nca_is_bktr = true;
                    break;
                }
            }
            if (nca_is_bktr) has_bktr_prog = true;
            else has_base_prog = true;
        }
        if (is_nca && content_type == 2 && !got_control) {
            uint8_t key_gen = hdr[0x206];
            if (hdr[0x220] > key_gen) key_gen = hdr[0x220];
            if (key_gen > 0) --key_gen;
            std::array<uint8_t, 16> rid{};
            std::memcpy(rid.data(), hdr.data() + 0x230, 16);
            bool has_rights = false;
            for (uint8_t b : rid) has_rights |= (b != 0);
            uint8_t body_key[16]{};
            bool have_key = false;
            if (has_rights) {
                auto tk_it = tickets.find(rid);
                auto kek_it = keys.titlekek.find(key_gen);
                if (tk_it != tickets.end() && kek_it != keys.titlekek.end()) {
                    aes128_ecb_decrypt_block(kek_it->second.data(), tk_it->second.data(), body_key);
                    have_key = true;
                }
            } else {
                auto kak_it = keys.kak_app.find(key_gen);
                if (kak_it != keys.kak_app.end()) {
                    aes128_ecb_decrypt_block(kak_it->second.data(), hdr.data() + 0x320, body_key);
                    have_key = true;
                }
            }
            if (have_key) {
                got_control = extract_control_romfs(input, e.offset, hdr.data(), body_key, out);
            }
        }
    }
    if (!found_any_nca) {
        error = tr("Nenhum NCA válido (verifique prod.keys)",
                   "No valid NCA found (check prod.keys)",
                   "No se encontró ningún NCA válido (revisa prod.keys)");
        return false;
    }
    out.is_update = (has_bktr_prog || has_upd_tid) && !has_base_prog;
    out.is_dlc = has_dlc_tid && !has_base_prog && !out.is_update;
    return true;
}

namespace {

std::string flat_line(std::string s) {
    for (char& c : s) {
        if (c == '\r' || c == '\n') c = ' ';
    }
    return s;
}

void parse_npdm_bytes(const uint8_t* data, size_t size, Sw1ExtractInfo& info) {
    if (!data || size < 0x80 || std::memcmp(data, "META", 4) != 0) return;
    const uint8_t flags = data[0x0C];
    info.npdm_flags = flags;
    info.aspace = (flags >> 1) & 7;
    if ((flags & 1) == 0 && info.kind == 1) info.kind = 4; // 32-bit Switch 1 game
    const uint32_t sys_res = rd32(data + 0x14);
    info.sys_res_mb = sys_res >> 20;
    const uint32_t aci_off = rd32(data + 0x70);
    if (aci_off + 0x30 <= size && std::memcmp(data + aci_off, "ACI0", 4) == 0) {
        const uint32_t sac_off = rd32(data + aci_off + 0x28);
        const uint32_t sac_sz = rd32(data + aci_off + 0x2C);
        if (aci_off + sac_off + sac_sz <= size) {
            const uint8_t* sac = data + aci_off + sac_off;
            std::string found;
            for (uint32_t i = 0; i < sac_sz;) {
                const uint8_t ctrl = sac[i++];
                const uint32_t n = (ctrl & 7u) + 1u;
                if (i + n > sac_sz) break;
                const std::string svc(reinterpret_cast<const char*>(sac + i), n);
                i += n;
                if (svc == "bt" || svc == "btm:u") {
                    if (found.find(svc) == std::string::npos) {
                        if (!found.empty()) found += ",";
                        found += svc;
                    }
                }
            }
            info.special_svcs = found;
        }
    }
}

bool load_info_txt(const std::filesystem::path& path, Sw1ExtractInfo& info) {
    std::ifstream in(path);
    if (!in) return false;
    info = {};
    std::string line;
    bool has_tid = false;
    while (std::getline(in, line)) {
        line = trim(line);
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "title_id") { info.title_id = std::strtoull(v.c_str(), nullptr, 16); has_tid = true; }
        else if (k == "kind") info.kind = std::atoi(v.c_str());
        else if (k == "aspace") info.aspace = std::atoi(v.c_str());
        else if (k == "save") info.save_size = std::strtoull(v.c_str(), nullptr, 10);
        else if (k == "journal") info.journal_size = std::strtoull(v.c_str(), nullptr, 10);
        else if (k == "romfs_dir") info.romfs_is_dir = (v == "1");
        else if (k == "npdm_flags") info.npdm_flags = static_cast<uint8_t>(std::strtoul(v.c_str(), nullptr, 16));
        else if (k == "sys_res_mb") info.sys_res_mb = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 10));
        else if (k == "special_svcs") info.special_svcs = v;
        else if (k == "title") info.title = v;
        else if (k == "publisher") info.publisher = v;
        else if (k == "version") info.version = v;
    }
    if (has_tid && (info.title_id >> 56) == 0x04 && info.kind == 1) info.kind = 2;
    return has_tid && info.title_id != 0;
}

bool write_info_txt(const std::filesystem::path& path, const Sw1ExtractInfo& info) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    char tid_hex[20], flags_hex[8];
    std::snprintf(tid_hex, sizeof(tid_hex), "%016llx", static_cast<unsigned long long>(info.title_id));
    std::snprintf(flags_hex, sizeof(flags_hex), "%02x", unsigned(info.npdm_flags));
    out << "title_id=" << tid_hex << "\n"
        << "kind=" << info.kind << "\n"
        << "aspace=" << info.aspace << "\n"
        << "save=" << info.save_size << "\n"
        << "journal=" << info.journal_size << "\n"
        << "romfs_dir=" << (info.romfs_is_dir ? "1" : "0") << "\n"
        << "npdm_flags=" << flags_hex << "\n"
        << "sys_res_mb=" << info.sys_res_mb << "\n"
        << "special_svcs=" << flat_line(info.special_svcs) << "\n"
        << "title=" << flat_line(info.title) << "\n"
        << "publisher=" << flat_line(info.publisher) << "\n"
        << "version=" << flat_line(info.version) << "\n";
    return bool(out);
}

bool derive_nca_body_key(const uint8_t hdr[0xC00], const KeySet& keys,
                         const std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>>& tickets,
                         uint8_t body_key[16]) {
    uint8_t key_gen = hdr[0x206];
    if (hdr[0x220] > key_gen) key_gen = hdr[0x220];
    if (key_gen > 0) --key_gen;
    std::array<uint8_t, 16> rid{};
    std::memcpy(rid.data(), hdr + 0x230, 16);
    bool has_rights = false;
    for (uint8_t b : rid) has_rights |= (b != 0);
    if (has_rights) {
        auto tk_it = tickets.find(rid);
        auto kek_it = keys.titlekek.find(key_gen);
        if (tk_it == tickets.end() || kek_it == keys.titlekek.end()) return false;
        aes128_ecb_decrypt_block(kek_it->second.data(), tk_it->second.data(), body_key);
        return true;
    }
    auto kak_it = keys.kak_app.find(key_gen);
    if (kak_it == keys.kak_app.end()) return false;
    aes128_ecb_decrypt_block(kak_it->second.data(), hdr + 0x320, body_key);
    return true;
}

struct CachedReader {
    const Input& in;
    std::vector<FILE*> handles;
    explicit CachedReader(const Input& input) : in(input), handles(input.parts().size(), nullptr) {}
    ~CachedReader() {
        for (FILE* f : handles) if (f) std::fclose(f);
    }
    void read(uint64_t offset, void* output, size_t count) {
        if (count == 0) return;
        const auto& parts = in.parts();
        if (offset > in.size() || count > in.size() - offset) throw std::runtime_error("Truncated input");
        auto* out = static_cast<char*>(output);
        auto it = std::upper_bound(parts.begin(), parts.end(), offset,
                                   [](uint64_t at, const Part& p) { return at < p.start; });
        if (it != parts.begin()) --it;
        size_t idx = static_cast<size_t>(it - parts.begin());
        while (count > 0 && idx < parts.size()) {
            const auto& part = parts[idx];
            const uint64_t local = offset - part.start;
            const size_t take = static_cast<size_t>(std::min<uint64_t>(count, part.size - local));
            if (!handles[idx]) {
#ifdef _WIN32
                handles[idx] = _wfopen(part.path.c_str(), L"rb");
#else
                handles[idx] = std::fopen(part.path.c_str(), "rb");
#endif
                if (!handles[idx]) throw std::runtime_error("Cannot open input part");
                std::setvbuf(handles[idx], nullptr, _IOFBF, 256u << 10);
            }
#ifdef _WIN32
            if (_fseeki64(handles[idx], static_cast<long long>(local), SEEK_SET) != 0)
                throw std::runtime_error("Seek failed on input part");
#else
            if (fseeko(handles[idx], static_cast<off_t>(local), SEEK_SET) != 0)
                throw std::runtime_error("Seek failed on input part");
#endif
            if (std::fread(out, 1, take, handles[idx]) != take)
                throw std::runtime_error("Short read on input part");
            offset += take;
            out += take;
            count -= take;
            ++idx;
        }
    }
};

void read_ctr_cached(CachedReader& reader, uint64_t nca_base, uint64_t rel_off, const uint8_t key[16],
                     const uint8_t upper_ctr[8], uint8_t* dst, size_t size, std::vector<uint8_t>& tmp,
                     bool encrypted = true) {
    if (size == 0) return;
    if (!encrypted) {
        reader.read(nca_base + rel_off, dst, size);
        return;
    }
    const uint64_t aligned = rel_off & ~15ull;
    const size_t skip = static_cast<size_t>(rel_off - aligned);
    const size_t total = ((skip + size) + 15) & ~size_t(15);
    if (tmp.size() < total) tmp.resize(total);
    const uint64_t avail = reader.in.size() > nca_base + aligned ? reader.in.size() - (nca_base + aligned) : 0;
    const size_t to_read = static_cast<size_t>(std::min<uint64_t>(total, avail));
    if (to_read < skip + size) throw std::runtime_error("Truncated NCA section");
    reader.read(nca_base + aligned, tmp.data(), to_read);
    if (to_read < total) std::memset(tmp.data() + to_read, 0, total - to_read);
    uint8_t iv[16]{};
    for (int i = 0; i < 8; ++i) iv[i] = upper_ctr[7 - i];
    const uint64_t blk = aligned >> 4;
    for (int i = 0; i < 8; ++i) iv[8 + i] = uint8_t(blk >> (56 - i * 8));
#ifdef __SWITCH2__
    Aes128CtrContext ctx;
    aes128CtrContextCreate(&ctx, key, iv);
    aes128CtrCrypt(&ctx, tmp.data(), tmp.data(), total);
#else
    aes128_ctr_crypt(key, iv, tmp.data(), total);
#endif
    std::memcpy(dst, tmp.data() + skip, size);
}

std::string fmt_progress(const std::string& label, uint64_t done, uint64_t total, uint32_t files_done) {
    const unsigned pct = total > 0 ? static_cast<unsigned>(std::min<uint64_t>(100, (done * 100) / total)) : 0;
    char buf[160];
    if (files_done > 0) {
        std::snprintf(buf, sizeof(buf), "%s · %u%% · %llu / %llu MB · %u %s",
                      label.c_str(), pct,
                      static_cast<unsigned long long>(done >> 20),
                      static_cast<unsigned long long>((total + (1ull << 20) - 1) >> 20),
                      files_done, tr("arqs", "files", "archs"));
    } else {
        std::snprintf(buf, sizeof(buf), "%s · %u%% · %llu / %llu MB",
                      label.c_str(), pct,
                      static_cast<unsigned long long>(done >> 20),
                      static_cast<unsigned long long>((total + (1ull << 20) - 1) >> 20));
    }
    return buf;
}

bool stream_ctr_to_file(CachedReader& reader, uint64_t nca_base, uint64_t rel_off, uint64_t size,
                        const uint8_t key[16], const uint8_t upper_ctr[8], const std::filesystem::path& dst,
                        std::vector<uint8_t>& buf, std::vector<uint8_t>& tmp,
                        uint64_t& done_bytes, uint64_t total_bytes, uint32_t& files_done, bool count_files,
                        uint64_t& last_report_bytes, const Sw1Progress& progress,
                        const std::string& label, std::string& error, bool encrypted = true, uint64_t part_size = 0) {
    PartedFile out;
    if (!out.open(dst, part_size)) {
        error = std::string(tr("Falha ao criar arquivo: ", "Failed to create file: ", "Error al crear el archivo: ")) + dst.filename().u8string();
        return false;
    }
    const size_t chunk = buf.size();
    uint64_t pos = 0;
    while (pos < size) {
        const size_t take = static_cast<size_t>(std::min<uint64_t>(chunk, size - pos));
        read_ctr_cached(reader, nca_base, rel_off + pos, key, upper_ctr, buf.data(), take, tmp, encrypted);
        if (!out.write(buf.data(), take)) {
            error = tr("Falha ao gravar no SD (espaço insuficiente ou limite FAT32?)",
                       "Failed to write to SD card (out of space or FAT32 limit?)",
                       "Error al escribir en la SD (¿sin espacio o límite de FAT32?)");
            return false;
        }
        pos += take;
        done_bytes += take;
        if (progress && total_bytes > 0 && (done_bytes - last_report_bytes >= (4u << 20) || done_bytes >= total_bytes)) {
            last_report_bytes = done_bytes;
            progress(fmt_progress(label, done_bytes, total_bytes, count_files ? files_done : 0),
                     double(done_bytes) / double(total_bytes));
        }
    }
    if (!out.close()) {
        error = tr("Falha ao fechar arquivo gravado no SD",
                   "Failed to close file written to SD card",
                   "Error al cerrar el archivo escrito en la SD");
        return false;
    }
    if (count_files) {
        ++files_done;
        if (progress && total_bytes > 0 && (files_done % 25 == 0)) {
            last_report_bytes = done_bytes;
            progress(fmt_progress(label, done_bytes, total_bytes, files_done),
                     double(done_bytes) / double(total_bytes));
        }
    }
    return true;
}

#ifdef NX2_PC_TOOL
bool g_host_large_file_support = false;
std::string g_target_program_nca;
uint64_t g_override_title_id = 0;
std::string g_override_title;
std::string g_override_publisher;
std::string g_override_version;
std::vector<uint8_t> g_override_icon;
#endif

bool can_create_large_file(const std::filesystem::path& path, uint64_t size) {
    if (size < 0xFFFFF000ull) return true;
#ifdef __SWITCH2__
    // Probe FAT32 vs exFAT directly via Horizon FS: FAT32 rejects files >= 4 GiB immediately.
    FsFileSystem* sd = fsdevGetDeviceFileSystem("sdmc");
    if (!sd) return false;
    std::string p = path.u8string();
    if (p.rfind("sdmc:", 0) == 0) p = p.substr(5);
    if (p.empty() || p[0] != '/') return false;
    fsFsDeleteFile(sd, p.c_str());
    Result rc = fsFsCreateFile(sd, p.c_str(), static_cast<s64>(size), 0);
    if (R_SUCCEEDED(rc)) {
        fsFsDeleteFile(sd, p.c_str());
        return true;
    }
    return false;
#elif defined(NX2_PC_TOOL)
    (void)path;
    return g_host_large_file_support;
#else
    (void)path;
    return false;
#endif
}

bool extract_loose_romfs_dir(CachedReader& reader, uint64_t nca_base, uint64_t romfs_off, uint64_t data_off,
                             const std::vector<uint8_t>& dirs, const std::vector<uint8_t>& files,
                             uint32_t dir_off, const std::filesystem::path& cur_dir,
                             const uint8_t key[16], const uint8_t upper_ctr[8],
                             std::vector<uint8_t>& buf, std::vector<uint8_t>& tmp,
                             uint64_t& done_bytes, uint64_t total_bytes, uint32_t& files_done,
                             uint64_t& last_report_bytes, const Sw1Progress& progress,
                             std::string& error, bool encrypted = true) {
    if (dir_off == 0xFFFFFFFFu || dir_off + 0x18 > dirs.size()) return true;
    std::error_code ec;
    std::filesystem::create_directories(cur_dir, ec);
    // Files in this directory
    uint32_t foff = rd32(dirs.data() + dir_off + 0x0C);
    while (foff != 0xFFFFFFFFu && foff + 0x20 <= files.size()) {
        const uint8_t* fe = files.data() + foff;
        const uint32_t next_f = rd32(fe + 0x04);
        const uint64_t rel = rd64(fe + 0x08);
        const uint64_t sz = rd64(fe + 0x10);
        const uint32_t nlen = rd32(fe + 0x1C);
        if (foff + 0x20 + nlen <= files.size() && nlen > 0) {
            const std::string name(reinterpret_cast<const char*>(fe + 0x20), nlen);
            if (!stream_ctr_to_file(reader, nca_base, romfs_off + data_off + rel, sz, key, upper_ctr,
                                    cur_dir / std::filesystem::u8path(name), buf, tmp, done_bytes, total_bytes,
                                    files_done, true, last_report_bytes, progress,
                                    tr("Extraindo RomFS (FAT32)", "Extracting RomFS (FAT32)", "Extrayendo RomFS (FAT32)"), error, encrypted)) {
                return false;
            }
        }
        foff = next_f;
    }
    // Subdirectories
    uint32_t child = rd32(dirs.data() + dir_off + 0x08);
    while (child != 0xFFFFFFFFu && child + 0x18 <= dirs.size()) {
        const uint8_t* de = dirs.data() + child;
        const uint32_t sibling = rd32(de + 0x04);
        const uint32_t nlen = rd32(de + 0x14);
        if (child + 0x18 + nlen <= dirs.size() && nlen > 0) {
            const std::string name(reinterpret_cast<const char*>(de + 0x18), nlen);
            if (!extract_loose_romfs_dir(reader, nca_base, romfs_off, data_off, dirs, files, child,
                                         cur_dir / std::filesystem::u8path(name), key, upper_ctr,
                                         buf, tmp, done_bytes, total_bytes, files_done, last_report_bytes,
                                         progress, error, encrypted)) {
                return false;
            }
        }
        child = sibling;
    }
    return true;
}

struct BktrPatch {
    struct Reloc { uint64_t virt, phys; uint32_t in_patch; };
    struct SubCtr { uint64_t at; uint32_t val; };
    uint64_t patched_size{};
    std::vector<Reloc> relocs;
    std::vector<SubCtr> ctrs;

    static bool is_bktr(const uint8_t* fsh) {
        return std::memcmp(fsh + 0x110, "BKTR", 4) == 0 && std::memcmp(fsh + 0x130, "BKTR", 4) == 0;
    }

    bool load(CachedReader& upd_reader, uint64_t upd_nca_off, uint64_t upd_sec_base,
              const uint8_t upd_key[16], const uint8_t upd_ctr[8], const uint8_t* fsh,
              bool upd_enc, std::vector<uint8_t>& tmp, uint64_t ctr_sec_base = 0) {
        if (!is_bktr(fsh)) return false;
        const uint64_t rel_off = rd64(fsh + 0x100), rel_sz = rd64(fsh + 0x108);
        const uint64_t sub_off = rd64(fsh + 0x120), sub_sz = rd64(fsh + 0x128);
        if (rel_sz < 0x10 || rel_sz > (32u << 20)) return false;
        auto ctr_decrypt_buf = [&](std::vector<uint8_t>& data, uint64_t sec_rel_off) {
            const uint64_t nca_pos = ctr_sec_base + sec_rel_off;
            const uint64_t aligned = nca_pos & ~15ull;
            const size_t skip = static_cast<size_t>(nca_pos - aligned);
            const size_t total = ((skip + data.size()) + 15) & ~size_t(15);
            std::vector<uint8_t> work(total, 0);
            std::memcpy(work.data() + skip, data.data(), data.size());
            uint8_t iv[16]{};
            for (int i = 0; i < 8; ++i) iv[i] = upd_ctr[7 - i];
            const uint64_t blk = aligned >> 4;
            for (int i = 0; i < 8; ++i) iv[8 + i] = uint8_t(blk >> (56 - i * 8));
#ifdef __SWITCH2__
            Aes128CtrContext ctx;
            aes128CtrContextCreate(&ctx, upd_key, iv);
            aes128CtrCrypt(&ctx, work.data(), work.data(), total);
#else
            aes128_ctr_crypt(upd_key, iv, work.data(), total);
#endif
            std::memcpy(data.data(), work.data() + skip, data.size());
        };
        std::vector<uint8_t> t(static_cast<size_t>(rel_sz));
        read_ctr_cached(upd_reader, upd_nca_off, upd_sec_base + rel_off, upd_key, upd_ctr, t.data(), t.size(), tmp, upd_enc);
        uint32_t buckets = rd32(t.data() + 4);
        bool tables_were_enc = false;
        if (!upd_enc && (rd32(t.data()) != 0 || buckets == 0 || buckets > 1024 || size_t(0x4000) * buckets + 0x10 > t.size())) {
            ctr_decrypt_buf(t, rel_off);
            buckets = rd32(t.data() + 4);
            tables_were_enc = true;
        }
        patched_size = rd64(t.data() + 8);
        relocs.clear();
        for (uint32_t b = 0; b < buckets; ++b) {
            const size_t at = size_t(0x4000) * (b + 1);
            if (at + 0x10 > t.size()) return false;
            const uint32_t count = rd32(t.data() + at + 4);
            for (uint32_t e = 0; e < count; ++e) {
                const uint8_t* p = t.data() + at + 0x10 + size_t(e) * 0x14;
                if (p + 0x14 > t.data() + t.size()) return false;
                relocs.push_back({rd64(p), rd64(p + 8), rd32(p + 16)});
            }
        }
        bool any_in_patch = false;
        for (const auto& r : relocs) if (r.in_patch) { any_in_patch = true; break; }
        if (!any_in_patch) return !relocs.empty();
        if (sub_sz < 0x10 || sub_sz > (32u << 20)) return false;
        std::vector<uint8_t> c(static_cast<size_t>(sub_sz));
        read_ctr_cached(upd_reader, upd_nca_off, upd_sec_base + sub_off, upd_key, upd_ctr, c.data(), c.size(), tmp, upd_enc);
        uint32_t cb = rd32(c.data() + 4);
        if (!upd_enc && (tables_were_enc || rd32(c.data()) != 0 || cb == 0 || cb > 1024 || size_t(0x4000) * cb + 0x10 > c.size())) {
            ctr_decrypt_buf(c, sub_off);
            cb = rd32(c.data() + 4);
        }
        ctrs.clear();
        for (uint32_t b = 0; b < cb; ++b) {
            const size_t at = size_t(0x4000) * (b + 1);
            if (at + 0x10 > c.size()) return false;
            const uint32_t count = rd32(c.data() + at + 4);
            for (uint32_t e = 0; e < count; ++e) {
                const uint8_t* p = c.data() + at + 0x10 + size_t(e) * 0x10;
                if (p + 0x10 > c.data() + c.size()) return false;
                ctrs.push_back({rd64(p), rd32(p + 12)});
            }
        }
        ctrs.push_back({rel_off, rd32(upd_ctr)});
        return !relocs.empty() && !ctrs.empty();
    }

    bool read(uint64_t pos_in_sec, uint8_t* dst, size_t n,
              CachedReader& base_reader, uint64_t base_nca_off, uint64_t base_sec_base,
              const uint8_t base_key[16], const uint8_t base_ctr[8], bool base_enc,
              CachedReader& upd_reader, uint64_t upd_nca_off, uint64_t upd_sec_base,
              const uint8_t upd_key[16], const uint8_t upd_ctr[8], bool upd_enc,
              std::vector<uint8_t>& tmp) const {
        while (n > 0) {
            auto it = std::upper_bound(relocs.begin(), relocs.end(), pos_in_sec,
                                       [](uint64_t p, const Reloc& r) { return p < r.virt; });
            if (it == relocs.begin()) return false;
            --it;
            const uint64_t end = (it + 1 != relocs.end()) ? (it + 1)->virt : patched_size;
            if (end <= pos_in_sec) return false;
            const size_t take = static_cast<size_t>(std::min<uint64_t>(n, end - pos_in_sec));
            uint64_t src = it->phys + (pos_in_sec - it->virt);
            if (!it->in_patch) {
                read_ctr_cached(base_reader, base_nca_off, base_sec_base + src, base_key, base_ctr, dst, take, tmp, base_enc);
            } else {
                size_t left = take;
                uint8_t* p = dst;
                while (left > 0) {
                    auto ci = std::upper_bound(ctrs.begin(), ctrs.end(), src,
                                               [](uint64_t v, const SubCtr& k) { return v < k.at; });
                    if (ci == ctrs.begin()) return false;
                    --ci;
                    const uint64_t stop = (ci + 1 != ctrs.end()) ? (ci + 1)->at : (src + left);
                    const size_t part = static_cast<size_t>(std::min<uint64_t>(left, stop - src));
                    uint8_t ule[8];
                    std::memcpy(ule + 4, upd_ctr + 4, 4);
                    ule[0] = uint8_t(ci->val);
                    ule[1] = uint8_t(ci->val >> 8);
                    ule[2] = uint8_t(ci->val >> 16);
                    ule[3] = uint8_t(ci->val >> 24);
                    read_ctr_cached(upd_reader, upd_nca_off, upd_sec_base + src, upd_key, ule, p, part, tmp, upd_enc);
                    src += part;
                    p += part;
                    left -= part;
                }
            }
            pos_in_sec += take;
            dst += take;
            n -= take;
        }
        return true;
    }
};

// The NCA compression layer (a RomFS section's header at 0x178: the table's offset and size, then a bucket-tree header,
// "BKTR"): the section's level of data (after its hash levels, a BKTR update's once patched) holds the RomFS as blocks,
// each stored as it is, as zeros or LZ4-compressed, listed in a bucket table at the end of that level. The RomFS is the
// blocks' bytes in order, larger than the level. Without it, the level's own bytes are the RomFS.
struct CompressionLayer {
    using LevelReader = std::function<bool(uint64_t pos, uint8_t* dst, size_t n)>;
    struct Block { uint64_t virt, phys; uint8_t type; uint32_t size; };
    uint64_t virtual_size{};
    std::vector<Block> blocks;

    static bool present(const uint8_t* fsh) {
        return rd64(fsh + 0x180) != 0 && std::memcmp(fsh + 0x188, "BKTR", 4) == 0;
    }

    bool load(const LevelReader& read_level, const uint8_t* fsh, std::string& error) {
        const uint64_t at = rd64(fsh + 0x178), size = rd64(fsh + 0x180);
        if (size < 0x4000 + 0x10 || size > (64u << 20)) {
            error = tr("Tabela de compressão da RomFS inválida", "Invalid RomFS compression table", "Tabla de compresión de RomFS no válida");
            return false;
        }
        std::vector<uint8_t> t(static_cast<size_t>(size));
        if (!read_level(at, t.data(), t.size())) {
            error = tr("Falha ao ler a tabela de compressão da RomFS", "Failed to read RomFS compression table", "Error al leer la tabla de compresión de RomFS");
            return false;
        }
        const uint32_t sets = rd32(t.data() + 4);
        virtual_size = rd64(t.data() + 8);
        blocks.clear();
        for (uint32_t s = 0; s < sets; ++s) {
            const size_t set = size_t(0x4000) * (s + 1);
            if (set + 0x10 > t.size()) {
                error = tr("Tabela de compressão da RomFS truncada", "Truncated RomFS compression table", "Tabla de compresión de RomFS truncada");
                return false;
            }
            const uint32_t count = rd32(t.data() + set + 4);
            for (uint32_t k = 0; k < count; ++k) {
                const uint8_t* e = t.data() + set + 0x10 + size_t(k) * 0x18;
                if (e + 0x18 > t.data() + t.size()) {
                    error = tr("Tabela de compressão da RomFS truncada", "Truncated RomFS compression table", "Tabla de compresión de RomFS truncada");
                    return false;
                }
                blocks.push_back({rd64(e), rd64(e + 8), e[16], rd32(e + 20)});
            }
        }
        if (blocks.empty()) {
            error = tr("Tabela de compressão da RomFS vazia", "Empty RomFS compression table", "Tabla de compresión de RomFS vacía");
            return false;
        }
        for (size_t k = 0; k < blocks.size(); ++k) {
            const uint64_t end = k + 1 < blocks.size() ? blocks[k + 1].virt : virtual_size;
            const uint8_t type = blocks[k].type;
            if ((k == 0 ? blocks[k].virt != 0 : blocks[k].virt <= blocks[k - 1].virt) || end <= blocks[k].virt ||
                (type != 0 && type != 1 && type != 3) || (type == 3 && (end - blocks[k].virt > (1u << 20) || !blocks[k].size))) {
                error = tr("Bloco de compressão da RomFS inválido ou de tipo não suportado",
                           "Invalid or unsupported RomFS compression block",
                           "Bloque de compresión de RomFS no válido o no compatible");
                return false;
            }
        }
        return true;
    }

    // The RomFS, [0, virtual_size), into out; `advanced` is told each part's size once written.
    // Buffers reads (4 MiB read-ahead window) and coalesces writes into `buf` (4 MiB) so games
    // with hundreds of thousands of 16–64 KiB LZ4 blocks extract at full SD speed instead of ~4 MB/s.
    bool write(const LevelReader& read_level, uint64_t level_size, PartedFile& out, std::vector<uint8_t>& buf,
               const std::function<void(uint64_t)>& advanced, std::string& error) const {
        const size_t out_cap = std::max<size_t>(buf.size(), 4u << 20);
        if (buf.size() < out_cap) buf.resize(out_cap);
        size_t out_used = 0;
        const auto flush_out = [&]() -> bool {
            if (out_used == 0) return true;
            if (!out.write(buf.data(), out_used)) {
                error = tr("Falha ao gravar romfs.bin (cartão cheio?)", "Failed to write romfs.bin (SD card full?)", "Error al escribir romfs.bin (¿tarjeta llena?)");
                return false;
            }
            advanced(out_used);
            out_used = 0;
            return true;
        };

        const size_t in_cap = static_cast<size_t>(std::min<uint64_t>(4u << 20, std::max<uint64_t>(level_size, 1u)));
        std::vector<uint8_t> in_buf(in_cap);
        uint64_t in_pos = 0, in_len = 0;
        const auto read_buffered = [&](uint64_t pos, uint8_t* dst, size_t n) -> bool {
            while (n > 0) {
                if (in_len > 0 && pos >= in_pos && pos < in_pos + in_len) {
                    const size_t avail = static_cast<size_t>(std::min<uint64_t>(n, (in_pos + in_len) - pos));
                    std::memcpy(dst, in_buf.data() + (pos - in_pos), avail);
                    pos += avail;
                    dst += avail;
                    n -= avail;
                } else if (n >= in_buf.size()) {
                    return read_level(pos, dst, n);
                } else {
                    size_t fill = static_cast<size_t>(std::min<uint64_t>(in_buf.size(), pos < level_size ? level_size - pos : n));
                    if (fill < n) fill = n;
                    if (!read_level(pos, in_buf.data(), fill)) return false;
                    in_pos = pos;
                    in_len = fill;
                }
            }
            return true;
        };

        std::vector<uint8_t> packed;
        for (size_t k = 0; k < blocks.size(); ++k) {
            const Block& b = blocks[k];
            const uint64_t length = (k + 1 < blocks.size() ? blocks[k + 1].virt : virtual_size) - b.virt;
            if (b.type == 3) {
                packed.resize(b.size);
                if (!read_buffered(b.phys, packed.data(), packed.size())) {
                    error = tr("Falha ao ler bloco comprimido da RomFS", "Failed to read compressed RomFS block", "Error al leer bloque comprimido de RomFS");
                    return false;
                }
                if (out_used + length > out_cap) {
                    if (!flush_out()) return false;
                }
                if (nx2_lz4_decompress_safe(packed.data(), packed.size(), buf.data() + out_used, static_cast<size_t>(length)) != 0) {
                    error = tr("Bloco LZ4 da RomFS corrompido", "Corrupted RomFS LZ4 block", "Bloque LZ4 de RomFS dañado");
                    return false;
                }
                out_used += static_cast<size_t>(length);
                if (out_used == out_cap && !flush_out()) return false;
                continue;
            }
            for (uint64_t done = 0; done < length;) {
                if (out_used == out_cap && !flush_out()) return false;
                const size_t take = static_cast<size_t>(std::min<uint64_t>(out_cap - out_used, length - done));
                if (b.type == 1) std::memset(buf.data() + out_used, 0, take);
                else if (!read_buffered(b.phys + done, buf.data() + out_used, take)) {
                    error = tr("Falha ao ler a RomFS", "Failed to read RomFS", "Error al leer RomFS");
                    return false;
                }
                out_used += take;
                done += take;
            }
        }
        return flush_out();
    }

#ifdef NX2_PC_TOOL
    // Random-access reader over the virtual uncompressed RomFS stream [0, virtual_size).
    // Uses a 4 MiB read-ahead window and caches the last decompressed LZ4 block so sequential
    // file extraction of large shared archives runs at full host disk speed.
    struct RangeCache {
        std::vector<uint8_t> in_buf;
        uint64_t in_pos{};
        size_t in_len{};
        size_t last_blk{static_cast<size_t>(-1)};
        std::vector<uint8_t> last_dec;
    };

    bool read_range(const LevelReader& read_level, uint64_t level_size, uint64_t pos, uint8_t* dst, size_t len,
                    RangeCache& rc, std::string& error) const {
        if (pos > virtual_size || len > virtual_size - pos) {
            error = "RomFS read out of virtual range";
            return false;
        }
        if (rc.in_buf.empty()) {
            rc.in_buf.resize(static_cast<size_t>(std::min<uint64_t>(4u << 20, std::max<uint64_t>(level_size, 1u))));
        }
        auto read_buf = [&](uint64_t p, uint8_t* out, size_t n) -> bool {
            while (n > 0) {
                if (rc.in_len > 0 && p >= rc.in_pos && p < rc.in_pos + rc.in_len) {
                    const size_t avail = static_cast<size_t>(std::min<uint64_t>(n, (rc.in_pos + rc.in_len) - p));
                    std::memcpy(out, rc.in_buf.data() + (p - rc.in_pos), avail);
                    p += avail; out += avail; n -= avail;
                } else if (n >= rc.in_buf.size()) {
                    return read_level(p, out, n);
                } else {
                    size_t fill = static_cast<size_t>(std::min<uint64_t>(rc.in_buf.size(), p < level_size ? level_size - p : n));
                    if (fill < n) fill = n;
                    if (!read_level(p, rc.in_buf.data(), fill)) return false;
                    rc.in_pos = p;
                    rc.in_len = fill;
                }
            }
            return true;
        };

        std::vector<uint8_t> packed;
        while (len > 0) {
            auto it = std::upper_bound(blocks.begin(), blocks.end(), pos,
                                       [](uint64_t v, const Block& b) { return v < b.virt; });
            if (it == blocks.begin()) { error = "RomFS block lookup failed"; return false; }
            const size_t k = static_cast<size_t>(std::distance(blocks.begin(), it) - 1);
            const Block& b = blocks[k];
            const uint64_t blk_end = (k + 1 < blocks.size()) ? blocks[k + 1].virt : virtual_size;
            const uint64_t blk_len = blk_end - b.virt;
            const uint64_t in_blk = pos - b.virt;
            const size_t take = static_cast<size_t>(std::min<uint64_t>(len, blk_len - in_blk));
            if (b.type == 1) {
                std::memset(dst, 0, take);
            } else if (b.type == 0) {
                if (!read_buf(b.phys + in_blk, dst, take)) {
                    error = "Failed to read uncompressed RomFS block";
                    return false;
                }
            } else if (b.type == 3) {
                if (rc.last_blk != k) {
                    packed.resize(b.size);
                    if (!read_buf(b.phys, packed.data(), packed.size())) {
                        error = "Failed to read compressed RomFS block";
                        return false;
                    }
                    rc.last_dec.resize(static_cast<size_t>(blk_len));
                    if (nx2_lz4_decompress_safe(packed.data(), packed.size(), rc.last_dec.data(), rc.last_dec.size()) != 0) {
                        error = "Corrupted RomFS LZ4 block";
                        return false;
                    }
                    rc.last_blk = k;
                }
                std::memcpy(dst, rc.last_dec.data() + in_blk, take);
            } else {
                error = "Unsupported RomFS compression block type";
                return false;
            }
            pos += take;
            dst += take;
            len -= take;
        }
        return true;
    }
#endif
};

// A RomFS level (its section's data after the hash levels, `size` bytes) written as romfs.bin, through the compression
// layer when its section has one; in parts when the card can't hold it as one file (label_parts then), or always in parts
// of forced_part bytes when given. done_bytes advances by the level's size in all.
bool write_romfs_level(const CompressionLayer::LevelReader& read_level, uint64_t size, const uint8_t* fsh,
                       const std::filesystem::path& dst, std::vector<uint8_t>& buf, uint64_t& done_bytes, uint64_t total_bytes,
                       uint64_t& last_report_bytes, const Sw1Progress& progress, const std::string& label_whole,
                       const std::string& label_parts, std::string& error, uint64_t forced_part = 0) {
    CompressionLayer layer;
    const bool compressed = CompressionLayer::present(fsh);
    if (compressed && !layer.load(read_level, fsh, error)) return false;
    const uint64_t start = done_bytes, written_total = compressed ? layer.virtual_size : size;
    const uint64_t part_size = forced_part ? forced_part : parted_size_for(dst, written_total);
    const std::string& label = part_size ? label_parts : label_whole;
    if (progress && total_bytes > 0) progress(fmt_progress(label, done_bytes, total_bytes, 0), std::min(1.0, double(done_bytes) / double(total_bytes)));
    PartedFile out;
    if (!out.open(dst, part_size)) {
        error = tr("Falha ao criar romfs.bin", "Failed to create romfs.bin", "Error al crear romfs.bin");
        return false;
    }
    uint64_t written = 0;
    const auto advanced = [&](uint64_t n) {
        written += n;
        done_bytes = start + (written_total ? uint64_t(double(written) / double(written_total) * double(size)) : 0);
        if (progress && total_bytes > 0 && (done_bytes - last_report_bytes >= (4u << 20) || written >= written_total)) {
            last_report_bytes = done_bytes;
            progress(fmt_progress(label, done_bytes, total_bytes, 0), std::min(1.0, double(done_bytes) / double(total_bytes)));
        }
    };
    bool ok = true;
    if (compressed) ok = layer.write(read_level, size, out, buf, advanced, error);
    else
        for (uint64_t pos = 0; ok && pos < size;) {
            const size_t take = static_cast<size_t>(std::min<uint64_t>(buf.size(), size - pos));
            if (!read_level(pos, buf.data(), take)) { error = tr("Falha ao ler a RomFS", "Failed to read RomFS", "Error al leer RomFS"); ok = false; break; }
            if (!out.write(buf.data(), take)) { error = tr("Falha ao gravar romfs.bin (cartão cheio?)", "Failed to write romfs.bin (SD card full?)", "Error al escribir romfs.bin (¿tarjeta llena?)"); ok = false; break; }
            pos += take;
            advanced(take);
        }
    if (!out.close() && ok) { error = tr("Falha ao fechar romfs.bin", "Failed to close romfs.bin", "Error al cerrar romfs.bin"); ok = false; }
    return ok;
}

bool parse_container_entries(const Input& input, std::vector<Entry>& entries, std::string& error) {
    entries.clear();
    if (input.size() < 0x200) { error = tr("Arquivo muito pequeno", "File is too small", "Archivo demasiado pequeño"); return false; }
    auto probe = input.read(0, 0x200);
    if (std::memcmp(probe.data(), "PFS0", 4) == 0) {
        if (!read_pfs0(input, 0, input.size(), entries)) { error = tr("Tabela PFS0 inválida", "Invalid PFS0 table", "Tabla PFS0 no válida"); return false; }
        return true;
    }
    if (std::memcmp(probe.data() + 0x100, "HEAD", 4) == 0) {
        const uint64_t hfs_off = rd64(probe.data() + 0x130);
        const uint64_t hfs_sz = rd64(probe.data() + 0x138);
        std::vector<Entry> parts;
        if (hfs_off >= input.size() || hfs_sz == 0 || hfs_sz > input.size() - hfs_off ||
            !read_hfs0(input, hfs_off, input.size() - hfs_off, parts)) {
            error = tr("Cabeçalho XCI inválido", "Invalid XCI header", "Cabecera XCI no válida");
            return false;
        }
        for (const auto& p : parts) {
            if (lower_ascii(p.name) == "secure") {
                if (read_hfs0(input, p.offset, p.size, entries)) return true;
                break;
            }
        }
        error = tr("Partição secure não encontrada no XCI", "Secure partition not found in XCI", "Partición secure no encontrada en el XCI");
        return false;
    }
    error = tr("Formato não suportado (esperado NSP, NSZ ou XCI)",
               "Unsupported format (expected NSP, NSZ, or XCI)",
               "Formato no compatible (se esperaba NSP, NSZ o XCI)");
    return false;
}

void collect_tickets(const Input& input, const std::vector<Entry>& entries,
                     std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>>& tickets) {
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        if (low.size() > 4 && low.substr(low.size() - 4) == ".tik" && e.size >= 0x2C0 && e.size <= 0x4000) {
            auto tik = input.read(e.offset, 0x2C0);
            std::array<uint8_t, 16> rid{}, tkey{};
            std::memcpy(tkey.data(), tik.data() + 0x180, 16);
            std::memcpy(rid.data(), tik.data() + 0x2A0, 16);
            tickets[rid] = tkey;
        }
    }
}

#if defined(__SWITCH2__) || defined(NX2_PC_TOOL)
bool decompress_ncz_ranges(CachedReader& reader, const Entry& ncz_entry,
                           uint64_t r0_off, uint64_t r0_sz, std::vector<uint8_t>* r0_vec, PartedFile* r0_file,
                           uint64_t r1_off, uint64_t r1_sz, PartedFile* r1_file,
                           uint64_t& done_bytes, uint64_t total_bytes, uint64_t& last_report_bytes,
                           const Sw1Progress& progress, const std::string& label, std::string& error) {
    if (ncz_entry.size < 0x4010) { error = tr("Arquivo NCZ truncado", "Truncated NCZ file", "Archivo NCZ truncado"); return false; }
    uint8_t sect_hdr[0x10]{};
    reader.read(ncz_entry.offset + 0x4000, sect_hdr, sizeof(sect_hdr));
    if (std::memcmp(sect_hdr, "NCZSECTN", 8) != 0) { error = tr("Cabeçalho NCZSECTN inválido", "Invalid NCZSECTN header", "Cabecera NCZSECTN no válida"); return false; }
    const uint64_t sect_count = rd64(sect_hdr + 8);
    if (sect_count == 0 || sect_count > 1024) { error = tr("Contagem de seções NCZ inválida", "Invalid NCZ section count", "Número de secciones NCZ no válido"); return false; }
    uint64_t zpos = 0x4010 + sect_count * 0x40;
    bool has_nczblock = false;
    uint64_t ncz_block_size = 0, ncz_decomp_size = 0;
    std::vector<uint32_t> ncz_block_sizes;
    if (zpos + 0x18 <= ncz_entry.size) {
        uint8_t bhdr[0x18]{};
        reader.read(ncz_entry.offset + zpos, bhdr, sizeof(bhdr));
        if (std::memcmp(bhdr, "NCZBLOCK", 8) == 0) {
            const uint8_t bexp = bhdr[0x0B];
            const uint32_t nblocks = rd32(bhdr + 0x0C);
            ncz_decomp_size = rd64(bhdr + 0x10);
            if (bexp < 14 || bexp > 26 || nblocks == 0 || zpos + 0x18 + uint64_t(nblocks) * 4 > ncz_entry.size) {
                error = tr("Cabeçalho NCZBLOCK inválido", "Invalid NCZBLOCK header", "Cabecera NCZBLOCK no válida");
                return false;
            }
            ncz_block_size = 1ull << bexp;
            ncz_block_sizes.resize(nblocks);
            std::vector<uint8_t> raw_bs(size_t(nblocks) * 4);
            reader.read(ncz_entry.offset + zpos + 0x18, raw_bs.data(), raw_bs.size());
            for (uint32_t b = 0; b < nblocks; ++b) ncz_block_sizes[b] = rd32(raw_bs.data() + size_t(b) * 4);
            zpos += 0x18 + uint64_t(nblocks) * 4;
            has_nczblock = true;
        }
    }
    if (zpos >= ncz_entry.size) { error = tr("Fluxo Zstd ausente no NCZ", "Missing Zstd stream in NCZ", "Flujo Zstd ausente en el NCZ"); return false; }
    if (r0_vec && r0_sz > 0) r0_vec->assign(static_cast<size_t>(r0_sz), 0);
    const uint64_t need_end = std::max(r0_sz > 0 ? r0_off + r0_sz : uint64_t(0),
                                       r1_sz > 0 ? r1_off + r1_sz : uint64_t(0));
    uint64_t virt = 0x4000;
    bool ok = true;
    auto emit = [&](const uint8_t* ptr, size_t len) {
        if (len == 0 || !ok) return;
        const uint64_t seg_start = virt, seg_end = virt + len;
        if (r0_sz > 0 && seg_end > r0_off && seg_start < r0_off + r0_sz) {
            const uint64_t s0 = std::max(seg_start, r0_off), s1 = std::min(seg_end, r0_off + r0_sz);
            const size_t wn = static_cast<size_t>(s1 - s0);
            if (r0_vec) std::memcpy(r0_vec->data() + (s0 - r0_off), ptr + (s0 - seg_start), wn);
            if (r0_file && !r0_file->write(ptr + (s0 - seg_start), wn)) {
                error = tr("Falha ao gravar arquivo descomprimido do NSZ (cartão cheio?)",
                           "Failed to write decompressed NSZ file (SD card full?)",
                           "Error al escribir el archivo descomprimido del NSZ (¿tarjeta llena?)");
                ok = false;
                return;
            }
            done_bytes += wn;
        }
        if (r1_sz > 0 && seg_end > r1_off && seg_start < r1_off + r1_sz) {
            const uint64_t s0 = std::max(seg_start, r1_off), s1 = std::min(seg_end, r1_off + r1_sz);
            const size_t wn = static_cast<size_t>(s1 - s0);
            if (r1_file && !r1_file->write(ptr + (s0 - seg_start), wn)) {
                error = tr("Falha ao gravar arquivo descomprimido do NSZ (cartão cheio?)",
                           "Failed to write decompressed NSZ file (SD card full?)",
                           "Error al escribir el archivo descomprimido del NSZ (¿tarjeta llena?)");
                ok = false;
                return;
            }
            done_bytes += wn;
        }
        virt = seg_end;
        if (progress && total_bytes > 0 && (done_bytes - last_report_bytes >= (4u << 20) || done_bytes >= total_bytes)) {
            last_report_bytes = done_bytes;
            progress(fmt_progress(label, done_bytes, total_bytes, 0), std::min(1.0, double(done_bytes) / double(total_bytes)));
        }
    };
    if (has_nczblock) {
        std::vector<uint8_t> bin, bout(static_cast<size_t>(ncz_block_size));
        for (size_t b = 0; b < ncz_block_sizes.size() && virt < need_end && ok; ++b) {
            const uint64_t rem = ncz_decomp_size > uint64_t(b) * ncz_block_size ? ncz_decomp_size - uint64_t(b) * ncz_block_size : 0;
            const size_t expected_out = static_cast<size_t>(std::min<uint64_t>(ncz_block_size, rem));
            const size_t in_sz = ncz_block_sizes[b];
            if (expected_out == 0 || in_sz == 0 || zpos + in_sz > ncz_entry.size) {
                error = tr("Bloco NCZBLOCK truncado", "Truncated NCZBLOCK block", "Bloque NCZBLOCK truncado");
                ok = false;
                break;
            }
            const bool ov0 = (r0_sz > 0 && virt + expected_out > r0_off && virt < r0_off + r0_sz);
            const bool ov1 = (r1_sz > 0 && virt + expected_out > r1_off && virt < r1_off + r1_sz);
            if (!ov0 && !ov1) { zpos += in_sz; virt += expected_out; continue; }
            if (bin.size() < in_sz) bin.resize(in_sz);
            reader.read(ncz_entry.offset + zpos, bin.data(), in_sz);
            zpos += in_sz;
            const bool is_zstd = (in_sz >= 4 && rd32(bin.data()) == 0xFD2FB528u);
            if (in_sz == expected_out && !is_zstd) {
                emit(bin.data(), expected_out);
            } else {
                const size_t rc = ZSTD_decompress(bout.data(), expected_out, bin.data(), in_sz);
                if (ZSTD_isError(rc) || rc != expected_out) {
                    error = std::string(tr("Erro Zstd no bloco NSZ #", "Zstd error in NSZ block #", "Error Zstd en el bloque NSZ #")) + std::to_string(b);
                    ok = false;
                    break;
                }
                emit(bout.data(), expected_out);
            }
        }
    } else {
        ZSTD_DStream* zds = ZSTD_createDStream();
        ZSTD_initDStream(zds);
        std::vector<uint8_t> zin_buf(1u << 20), zout_buf(2u << 20);
        while (zpos < ncz_entry.size && virt < need_end && ok) {
            const size_t take = static_cast<size_t>(std::min<uint64_t>(zin_buf.size(), ncz_entry.size - zpos));
            reader.read(ncz_entry.offset + zpos, zin_buf.data(), take);
            zpos += take;
            ZSTD_inBuffer zin{zin_buf.data(), take, 0};
            while (zin.pos < zin.size && virt < need_end && ok) {
                ZSTD_outBuffer zout{zout_buf.data(), zout_buf.size(), 0};
                const size_t rc = ZSTD_decompressStream(zds, &zout, &zin);
                if (ZSTD_isError(rc)) {
                    error = std::string(tr("Erro Zstd no NSZ (código ", "Zstd error in NSZ (code ", "Error Zstd en el NSZ (código ")) + std::to_string(static_cast<unsigned>(0 - rc)) + ")";
                    ok = false;
                    break;
                }
                if (zout.pos > 0) emit(zout_buf.data(), zout.pos);
                if (rc == 0 && zin.pos < zin.size) ZSTD_initDStream(zds);
            }
        }
        ZSTD_freeDStream(zds);
    }
    return ok;
}

bool unpack_exefs_buffer(const std::vector<uint8_t>& exefs_buf, const std::filesystem::path& stage,
                         Sw1ExtractInfo& info, std::string& error) {
    if (exefs_buf.size() < 0x10 || std::memcmp(exefs_buf.data(), "PFS0", 4) != 0) {
        error = tr("ExeFS PFS0 inválido no NSZ", "Invalid ExeFS PFS0 in NSZ", "ExeFS PFS0 no válido en el NSZ");
        return false;
    }
    const uint32_t fcount = rd32(exefs_buf.data() + 4), str_sz = rd32(exefs_buf.data() + 8);
    const size_t tsz = size_t(fcount) * 0x18 + str_sz;
    if (fcount == 0 || fcount > 256 || 0x10 + tsz > exefs_buf.size()) {
        error = tr("Tabela ExeFS inválida no NSZ", "Invalid ExeFS table in NSZ", "Tabla ExeFS no válida en el NSZ");
        return false;
    }
    const uint8_t* strs = exefs_buf.data() + 0x10 + size_t(fcount) * 0x18;
    const size_t pdata = 0x10 + tsz;
    std::vector<std::string> present_mods;
    for (uint32_t i = 0; i < fcount; ++i) {
        const uint8_t* fe = exefs_buf.data() + 0x10 + i * 0x18;
        const uint64_t off = rd64(fe), sz = rd64(fe + 8);
        const uint32_t noff = rd32(fe + 16);
        if (noff >= str_sz || pdata + off + sz > exefs_buf.size()) continue;
        size_t nlen = 0;
        while (noff + nlen < str_sz && strs[noff + nlen] != 0) ++nlen;
        const std::string name(reinterpret_cast<const char*>(strs + noff), nlen);
        present_mods.push_back(name);
        std::ofstream modf(stage / "exefs" / std::filesystem::u8path(name), std::ios::binary);
        if (!modf) {
            error = std::string(tr("Falha ao gravar exefs/", "Failed to write exefs/", "Error al escribir exefs/")) + name;
            return false;
        }
        modf.write(reinterpret_cast<const char*>(exefs_buf.data() + pdata + off), static_cast<std::streamsize>(sz));
        if (name == "main.npdm") parse_npdm_bytes(exefs_buf.data() + pdata + off, static_cast<size_t>(sz), info);
    }
    static const char* const kStdMods[] = {
        "rtld","main","subsdk0","subsdk1","subsdk2","subsdk3","subsdk4","subsdk5","subsdk6","subsdk7","subsdk8","subsdk9","sdk"
    };
    for (const char* mod : kStdMods) {
        if (std::find(present_mods.begin(), present_mods.end(), mod) == present_mods.end()) {
            std::ofstream stub(stage / "exefs" / (std::string(mod) + ".stub"), std::ios::binary);
        }
    }
    return true;
}
#endif

} // namespace

PartedFile::~PartedFile() {
    if (fp_) std::fclose(fp_);
}

bool PartedFile::open(const std::filesystem::path& path, uint64_t part_size, bool unbuffered) {
    std::error_code ec;
    if (fp_) return false;
    path_ = path;
    part_size_ = part_size;
    unbuffered_ = unbuffered;
    parts_ = 0;
    in_part_ = 0;
    failed_ = false;
    std::filesystem::remove_all(path, ec);  // (a file or an earlier folder of parts)
    if (part_size && !std::filesystem::create_directory(path, ec)) return false;
    return next_part();
}

bool PartedFile::next_part() {
    if (fp_) {
        const bool closed = std::fclose(fp_) == 0;
        fp_ = nullptr;
        if (!closed) { failed_ = true; return false; }
    }
    if (part_size_ && parts_ >= kMaxParts) { failed_ = true; return false; }
    std::filesystem::path p = path_;
    if (part_size_) {
        char name[12];
        std::snprintf(name, sizeof name, "%02u", parts_);
        p /= name;
    }
#ifdef _WIN32
    fp_ = _wfopen(p.c_str(), L"wb");
#else
    fp_ = std::fopen(p.c_str(), "wb");
#endif
    if (!fp_) { failed_ = true; return false; }
    if (unbuffered_) std::setvbuf(fp_, nullptr, _IONBF, 0);
    ++parts_;
    in_part_ = 0;
    return true;
}

bool PartedFile::write(const void* data, size_t size) {
    const auto* src = static_cast<const uint8_t*>(data);
    while (size && !failed_) {
        if (part_size_ && in_part_ == part_size_ && !next_part()) return false;
        const size_t take = part_size_ ? size_t(std::min<uint64_t>(size, part_size_ - in_part_)) : size;
        if (!fp_ || std::fwrite(src, 1, take, fp_) != take) { failed_ = true; return false; }
        src += take;
        size -= take;
        in_part_ += take;
    }
    return !failed_;
}

bool PartedFile::close() {
    bool ok = !failed_;
    if (fp_) {
        ok = std::fclose(fp_) == 0 && ok;
        fp_ = nullptr;
    }
    return ok;
}

uint64_t parted_size_for(const std::filesystem::path& path, uint64_t size) {
    return can_create_large_file(path, size) ? 0 : PartedFile::kFat32PartSize;
}

bool extract_sw1_for_layered(const Input& input, const KeySet& keys, const std::filesystem::path& out_dir,
                             Sw1ExtractInfo& info, const Sw1Progress& progress, std::string& error,
                             const Input* update_input, bool force_reextract) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!force_reextract && read_extracted_sw1_info(out_dir, info)) {
        if (progress) progress(tr("Jogo já extraído; pronto para iniciar", "Game already extracted; ready to launch", "Juego ya extraído; listo para iniciar"), 1.0);
        return true;
    }
    if (!keys.has_header_key) {
        error = tr("Coloque prod.keys em /switch/prod.keys",
                   "Place prod.keys in /switch/prod.keys",
                   "Coloca prod.keys en /switch/prod.keys");
        return false;
    }

    // Parse outer container (PFS0 or XCI)
    std::vector<Entry> entries;
    if (!parse_container_entries(input, entries, error)) return false;
    std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> tickets;
    collect_tickets(input, entries, tickets);

    // Locate base Program NCA/NCZ (+ optional embedded BKTR update in XCI) + Control NCA metadata
    Sw1Metadata ctrl_meta;
    Entry prog_entry{}, emb_upd_entry{};
    uint8_t prog_hdr[0xC00]{}, emb_upd_hdr[0xC00]{};
    bool has_prog = false, prog_is_ncz = false, has_emb_upd = false, emb_upd_is_ncz = false;
    auto hdr_is_bktr = [](const uint8_t h[0xC00]) {
        for (int i = 0; i < 4; ++i) {
            if (!rd32(h + 0x244 + i * 0x10)) continue;
            if (BktrPatch::is_bktr(h + 0x400 + i * 0x200)) return true;
        }
        return false;
    };
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        const bool is_nca = low.size() > 4 && low.substr(low.size() - 4) == ".nca";
        const bool is_ncz = low.size() > 4 && low.substr(low.size() - 4) == ".ncz";
        if ((!is_nca && !is_ncz) || e.size < 0xC00) continue;
        auto hdr = input.read(e.offset, 0xC00);
        aes128_xts_decrypt(keys.header_key.data(), 0, hdr.data(), hdr.size());
        if (std::memcmp(hdr.data() + 0x200, "NCA3", 4) != 0 && std::memcmp(hdr.data() + 0x200, "NCA2", 4) != 0) continue;
        const uint8_t ctype = hdr[0x205];
        if (ctype == 0) {
            if (hdr_is_bktr(hdr.data())) {
                if (!has_emb_upd || e.size > emb_upd_entry.size) {
                    emb_upd_entry = e;
                    std::memcpy(emb_upd_hdr, hdr.data(), 0xC00);
                    has_emb_upd = true;
                    emb_upd_is_ncz = is_ncz;
                }
            }
#ifdef NX2_PC_TOOL
            else if (!g_target_program_nca.empty()) {
                if (e.name == g_target_program_nca) {
                    prog_entry = e;
                    std::memcpy(prog_hdr, hdr.data(), 0xC00);
                    has_prog = true;
                    prog_is_ncz = is_ncz;
                }
            }
#endif
            else if (!has_prog || e.size > prog_entry.size) {
                prog_entry = e;
                std::memcpy(prog_hdr, hdr.data(), 0xC00);
                has_prog = true;
                prog_is_ncz = is_ncz;
            }
        } else if (is_nca && ctype == 2) {
            uint8_t ckey[16]{};
            if (derive_nca_body_key(hdr.data(), keys, tickets, ckey)) {
                Sw1Metadata cm;
                if (extract_control_romfs(input, e.offset, hdr.data(), ckey, cm)) {
                    const uint64_t ctid = rd64(hdr.data() + 0x210);
                    if (ctrl_meta.title.empty() || (ctid & 0x800)) ctrl_meta = std::move(cm);
                }
            }
        }
    }
    if (!has_prog) {
        error = tr("NCA/NCZ de programa não encontrado (verifique se é o jogo base e se prod.keys está completo)",
                   "Program NCA/NCZ not found (verify it is the base game and prod.keys is complete)",
                   "NCA/NCZ de programa no encontrado (comprueba que es el juego base y que prod.keys está completo)");
        return false;
    }

    uint8_t body_key[16]{};
    if (!derive_nca_body_key(prog_hdr, keys, tickets, body_key)) {
        error = tr("Chave do NCA ausente em prod.keys (titlekek/key_area_key_application)",
                   "NCA key missing from prod.keys (titlekek/key_area_key_application)",
                   "Falta la clave del NCA en prod.keys (titlekek/key_area_key_application)");
        return false;
    }

    // Inspect base sections (ExeFS = fs_type 1, RomFS = fs_type 0)
    int exefs_sec = -1, romfs_sec = -1;
    uint64_t exefs_off = 0, exefs_size = 0, romfs_sec_base = 0, romfs_sec_size = 0, romfs_off = 0, romfs_size = 0;
    bool exefs_enc = true, romfs_enc = true;
    for (int i = 0; i < 4; ++i) {
        const uint32_t mstart = rd32(prog_hdr + 0x240 + i * 0x10);
        const uint32_t mend = rd32(prog_hdr + 0x244 + i * 0x10);
        if (mend <= mstart) continue;
        const uint8_t* fsh = prog_hdr + 0x400 + i * 0x200;
        const uint64_t sec_base = uint64_t(mstart) * 0x200;
        const uint64_t sec_len = uint64_t(mend - mstart) * 0x200;
        if (fsh[2] == 1 && exefs_sec < 0) {
            exefs_sec = i;
            exefs_off = sec_base + rd64(fsh + 0x40);
            exefs_size = rd64(fsh + 0x48);
            exefs_enc = (fsh[4] != 1);
        } else if (fsh[2] == 0 && romfs_sec < 0 && std::memcmp(fsh + 0x08, "IVFC", 4) == 0) {
            romfs_sec = i;
            romfs_sec_base = sec_base;
            romfs_sec_size = sec_len;
            romfs_off = sec_base + rd64(fsh + 0x90);
            romfs_size = rd64(fsh + 0x98);
            romfs_enc = (fsh[4] != 1);
        }
    }
    if (exefs_sec < 0 || exefs_size < 0x10) {
        error = tr("Seção ExeFS não encontrada no NCA do jogo",
                   "ExeFS section not found in game NCA",
                   "Sección ExeFS no encontrada en el NCA del juego");
        return false;
    }

    // Optional Switch 1 Update (external NSP/NSZ single or split, or embedded BKTR inside XCI)
    bool has_upd = false, upd_is_bktr = false, upd_is_ncz = false, upd_from_base = false;
    Entry upd_entry{};
    uint8_t upd_hdr[0xC00]{}, upd_key[16]{};
    int upd_exefs_sec = -1, upd_romfs_sec = -1;
    uint64_t upd_exefs_off = 0, upd_exefs_size = 0, upd_romfs_sec_base = 0, upd_romfs_sec_size = 0, upd_romfs_rel_off = 0, upd_romfs_size = 0;
    bool upd_exefs_enc = true, upd_romfs_enc = true;
    const uint64_t base_tid = rd64(prog_hdr + 0x210) & ~0xFFFull;
#ifdef NX2_PC_TOOL
    const uint64_t selected_raw_tid = rd64(prog_hdr + 0x210);
    const uint32_t selected_cidx = rd32(prog_hdr + 0x218);
#endif
    if (update_input) {
        std::vector<Entry> uentries;
        std::string uerr;
        if (!parse_container_entries(*update_input, uentries, uerr)) {
            error = std::string(tr("Update inválido: ", "Invalid update: ", "Actualización no válida: ")) + uerr;
            return false;
        }
        std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> utickets;
        collect_tickets(*update_input, uentries, utickets);
        for (const auto& e : uentries) {
            const std::string low = lower_ascii(e.name);
            const bool is_nca = low.size() > 4 && low.substr(low.size() - 4) == ".nca";
            const bool is_ncz = low.size() > 4 && low.substr(low.size() - 4) == ".ncz";
            if ((!is_nca && !is_ncz) || e.size < 0xC00) continue;
            auto hdr = update_input->read(e.offset, 0xC00);
            aes128_xts_decrypt(keys.header_key.data(), 0, hdr.data(), hdr.size());
            if (std::memcmp(hdr.data() + 0x200, "NCA3", 4) != 0 && std::memcmp(hdr.data() + 0x200, "NCA2", 4) != 0) continue;
            const uint64_t tid = rd64(hdr.data() + 0x210);
            if ((tid & ~0xFFFull) != base_tid) continue;
            const uint8_t ctype = hdr[0x205];
            if (ctype == 0) {
#ifdef NX2_PC_TOOL
                if (!g_target_program_nca.empty()) {
                    const uint32_t ucidx = rd32(hdr.data() + 0x218);
                    const bool tid_match = (tid & ~0x800ull) == (selected_raw_tid & ~0x800ull);
                    const bool cidx_match = (selected_cidx == ucidx);
                    if (!tid_match || !cidx_match) continue;
                }
#endif
                if (!has_upd || e.size > upd_entry.size) {
                    upd_entry = e;
                    std::memcpy(upd_hdr, hdr.data(), 0xC00);
                    has_upd = true;
                    upd_is_ncz = is_ncz;
                }
            } else if (is_nca && ctype == 2) {
                uint8_t ckey[16]{};
                if (derive_nca_body_key(hdr.data(), keys, utickets, ckey)) {
                    Sw1Metadata umeta;
                    if (extract_control_romfs(*update_input, e.offset, hdr.data(), ckey, umeta)) {
                        if (!umeta.display_version.empty()) ctrl_meta.display_version = umeta.display_version;
                        if (umeta.save_size > ctrl_meta.save_size) ctrl_meta.save_size = umeta.save_size;
                        if (umeta.journal_size > ctrl_meta.journal_size) ctrl_meta.journal_size = umeta.journal_size;
                        if (!umeta.icon.empty()) ctrl_meta.icon = std::move(umeta.icon);
                    }
                }
            }
        }
        if (has_upd && !derive_nca_body_key(upd_hdr, keys, utickets, upd_key)) {
            error = tr("Chave do update ausente em prod.keys (titlekek/key_area_key_application)",
                       "Update key missing from prod.keys (titlekek/key_area_key_application)",
                       "Falta la clave de la actualización en prod.keys (titlekek/key_area_key_application)");
            return false;
        }
    } else if (has_emb_upd && ((rd64(emb_upd_hdr + 0x210) & ~0xFFFull) == base_tid)) {
        upd_entry = emb_upd_entry;
        std::memcpy(upd_hdr, emb_upd_hdr, 0xC00);
        has_upd = true;
        upd_is_ncz = emb_upd_is_ncz;
        upd_from_base = true;
        if (!derive_nca_body_key(upd_hdr, keys, tickets, upd_key)) {
            error = tr("Chave do update embutido ausente em prod.keys",
                       "Embedded update key missing from prod.keys",
                       "Falta la clave de la actualización integrada en prod.keys");
            return false;
        }
    }
    if (has_upd) {
        for (int i = 0; i < 4; ++i) {
            const uint32_t mstart = rd32(upd_hdr + 0x240 + i * 0x10);
            const uint32_t mend = rd32(upd_hdr + 0x244 + i * 0x10);
            if (mend <= mstart) continue;
            const uint8_t* fsh = upd_hdr + 0x400 + i * 0x200;
            const uint64_t sec_base = uint64_t(mstart) * 0x200;
            const uint64_t sec_len = uint64_t(mend - mstart) * 0x200;
            if (fsh[2] == 1 && upd_exefs_sec < 0) {
                upd_exefs_sec = i;
                upd_exefs_off = sec_base + rd64(fsh + 0x40);
                upd_exefs_size = rd64(fsh + 0x48);
                upd_exefs_enc = (fsh[4] != 1);
            } else if (fsh[2] == 0 && upd_romfs_sec < 0 && std::memcmp(fsh + 0x08, "IVFC", 4) == 0) {
                upd_romfs_sec = i;
                upd_romfs_sec_base = sec_base;
                upd_romfs_sec_size = sec_len;
                upd_romfs_rel_off = rd64(fsh + 0x90);
                upd_romfs_size = rd64(fsh + 0x98);
                upd_romfs_enc = (fsh[4] != 1);
                upd_is_bktr = BktrPatch::is_bktr(fsh);
            }
        }
        if (upd_exefs_sec < 0) {
            error = tr("Seção ExeFS não encontrada no update",
                       "ExeFS section not found in update",
                       "Sección ExeFS no encontrada en la actualización");
            return false;
        }
    }

    // Extract directly into out_dir (writing info.txt last as the completion marker)
    // to avoid Horizon OS fsFsRenameDirectory I/O errors on large extracted folders.
    fs::remove(out_dir / "info.txt", ec);
    fs::remove_all(out_dir / "exefs", ec);
    fs::remove_all(out_dir / "romfs.bin", ec);
    fs::remove_all(out_dir / "romfs", ec);
    fs::create_directories(out_dir / "exefs", ec);
    const fs::path& stage = out_dir;

    try {
        info = {};
        info.title_id = rd64(prog_hdr + 0x210) & ~0xFFFull;
        info.kind = ((info.title_id >> 56) == 0x04) ? 2 : 1;
        info.aspace = -1;
        info.save_size = ctrl_meta.save_size;
        info.journal_size = ctrl_meta.journal_size;
        info.title = ctrl_meta.title;
        info.publisher = ctrl_meta.publisher;
        info.version = ctrl_meta.display_version;
#ifdef NX2_PC_TOOL
        if (!g_target_program_nca.empty()) {
            if (g_override_title_id != 0) info.title_id = g_override_title_id;
            if (!g_override_title.empty()) info.title = g_override_title;
            if (!g_override_publisher.empty()) info.publisher = g_override_publisher;
            if (!g_override_version.empty() && (!has_upd || info.version.empty())) info.version = g_override_version;
            if (!g_override_icon.empty()) ctrl_meta.icon = g_override_icon;
        }
#endif
        if (!ctrl_meta.icon.empty()) {
            std::ofstream ic(stage / "icon.jpg", std::ios::binary);
            if (ic) ic.write(reinterpret_cast<const char*>(ctrl_meta.icon.data()), static_cast<std::streamsize>(ctrl_meta.icon.size()));
        }

        const uint64_t eff_exefs_size = has_upd ? upd_exefs_size : exefs_size;
        const uint64_t eff_romfs_size = (has_upd && upd_romfs_sec >= 0) ? upd_romfs_size : romfs_size;
        const uint64_t total_bytes = eff_exefs_size + eff_romfs_size;
        uint64_t done_bytes = 0, last_report_bytes = 0;
        uint32_t files_done = 0;
        CachedReader reader(input);
        std::unique_ptr<CachedReader> upd_reader_ptr;
        if (has_upd && !upd_from_base && update_input) upd_reader_ptr = std::make_unique<CachedReader>(*update_input);
        CachedReader& upd_raw_r = (has_upd && !upd_from_base && upd_reader_ptr) ? *upd_reader_ptr : reader;
        std::vector<uint8_t> buf(4u << 20);
        std::vector<uint8_t> tmp((4u << 20) + 32);

        if (prog_is_ncz && !has_upd) {
#if defined(__SWITCH2__) || defined(NX2_PC_TOOL)
            if (exefs_size > (256u << 20)) { error = tr("ExeFS muito grande para NCZ", "ExeFS too large for NCZ", "ExeFS demasiado grande para NCZ"); fs::remove_all(stage, ec); return false; }
            if (romfs_sec >= 0 && CompressionLayer::present(prog_hdr + 0x400 + romfs_sec * 0x200)) {
                error = tr("RomFS com compressão de NCA em NSZ ainda não é suportada: use o NSP do jogo",
                           "NCA-compressed RomFS inside NSZ is not supported yet: use the game's NSP",
                           "RomFS con compresión NCA en NSZ aún no es compatible: usa el NSP del juego");
                fs::remove_all(stage, ec);
                return false;
            }
            const fs::path romfs_bin = stage / "romfs.bin";
            PartedFile romfs_file;
            PartedFile* romfs_out = nullptr;
            if (romfs_sec >= 0 && romfs_size >= 0x50) {
                if (!romfs_file.open(romfs_bin, parted_size_for(romfs_bin, romfs_size))) {
                    error = tr("Falha ao criar romfs.bin", "Failed to create romfs.bin", "Error al crear romfs.bin"); fs::remove_all(stage, ec); return false;
                }
                romfs_out = &romfs_file;
            }
            std::vector<uint8_t> exefs_buf;
            const std::string nsz_label = tr("Descomprimindo NSZ", "Decompressing NSZ", "Descomprimiendo NSZ");
            if (progress) progress(fmt_progress(nsz_label, 0, total_bytes, 0), 0.0);
            const bool ok_ncz = decompress_ncz_ranges(reader, prog_entry, exefs_off, exefs_size, &exefs_buf, nullptr,
                                                      romfs_sec >= 0 ? romfs_off : 0, romfs_sec >= 0 ? romfs_size : 0, romfs_out,
                                                      done_bytes, total_bytes, last_report_bytes, progress, nsz_label, error);
            if (romfs_out && !romfs_out->close()) { error = tr("Falha ao fechar romfs.bin", "Failed to close romfs.bin", "Error al cerrar romfs.bin"); fs::remove_all(stage, ec); return false; }
            if (!ok_ncz || !unpack_exefs_buffer(exefs_buf, stage, info, error)) {
                fs::remove_all(stage, ec);
                return false;
            }
#else
            (void)romfs_sec_size;
            (void)upd_romfs_sec_size;
            error = tr("Extração de NSZ disponível apenas no console Switch 2",
                       "NSZ extraction is only available on the Switch 2 console",
                       "La extracción de NSZ solo está disponible en la consola Switch 2");
            fs::remove_all(stage, ec);
            return false;
#endif
        } else {
        // Prepare temporary plaintext RomFS section files when either base or update is NCZ
        fs::create_directories(stage, ec);
        const fs::path base_tmp_path = stage / "base_sec.tmp";
        const fs::path upd_tmp_path = stage / "upd_sec.tmp";
        fs::remove_all(base_tmp_path, ec);
        fs::remove_all(upd_tmp_path, ec);
        std::unique_ptr<Input> base_tmp_in, upd_tmp_in;
        std::unique_ptr<CachedReader> base_tmp_r, upd_tmp_r;
        bool use_base_tmp = false, use_upd_tmp = false;
        std::vector<uint8_t> upd_ncz_exefs;

        if (has_upd && (prog_is_ncz || upd_is_ncz)) {
#if defined(__SWITCH2__) || defined(NX2_PC_TOOL)
            if (prog_is_ncz && romfs_sec >= 0 && upd_is_bktr) {
                PartedFile bf;
                if (!bf.open(base_tmp_path, parted_size_for(base_tmp_path, romfs_sec_size))) {
                    error = std::string(tr("Falha ao criar base_sec.tmp (", "Failed to create base_sec.tmp (", "Error al crear base_sec.tmp (")) + std::strerror(errno) + ")"; fs::remove_all(stage, ec); return false;
                }
                uint64_t bdone = 0, blast = 0;
                const std::string b_label = tr("Descomprimindo Base (NSZ)", "Decompressing Base (NSZ)", "Descomprimiendo base (NSZ)");
                if (progress) progress(fmt_progress(b_label, 0, romfs_sec_size, 0), 0.0);
                const bool bok = decompress_ncz_ranges(reader, prog_entry, romfs_sec_base, romfs_sec_size, nullptr, &bf,
                                                       0, 0, nullptr, bdone, romfs_sec_size, blast, progress, b_label, error);
                if (!bf.close() || !bok) { fs::remove_all(stage, ec); return false; }
                base_tmp_in = std::make_unique<Input>(base_tmp_path);
                base_tmp_r = std::make_unique<CachedReader>(*base_tmp_in);
                use_base_tmp = true;
            }
            if (upd_is_ncz) {
                if (upd_exefs_size > (256u << 20)) { error = tr("ExeFS do update NSZ muito grande", "Update NSZ ExeFS is too large", "El ExeFS del NSZ de actualización es demasiado grande"); fs::remove_all(stage, ec); return false; }
                PartedFile uf_file;
                PartedFile* uf = nullptr;
                if (upd_romfs_sec >= 0 && upd_romfs_sec_size > 0) {
                    if (!uf_file.open(upd_tmp_path, parted_size_for(upd_tmp_path, upd_romfs_sec_size))) {
                        error = std::string(tr("Falha ao criar upd_sec.tmp (", "Failed to create upd_sec.tmp (", "Error al crear upd_sec.tmp (")) + std::strerror(errno) + ")"; fs::remove_all(stage, ec); return false;
                    }
                    uf = &uf_file;
                }
                uint64_t udone = 0, ulast = 0;
                const uint64_t utot = upd_exefs_size + (uf ? upd_romfs_sec_size : 0);
                const std::string u_label = tr("Descomprimindo Update (NSZ)", "Decompressing Update (NSZ)", "Descomprimiendo actualización (NSZ)");
                if (progress) progress(fmt_progress(u_label, 0, utot, 0), 0.0);
                const bool uok = decompress_ncz_ranges(upd_raw_r, upd_entry, upd_exefs_off, upd_exefs_size, &upd_ncz_exefs, nullptr,
                                                       uf ? upd_romfs_sec_base : 0, uf ? upd_romfs_sec_size : 0, uf,
                                                       udone, utot, ulast, progress, u_label, error);
                if (uf && !uf->close()) { fs::remove_all(stage, ec); return false; }
                if (!uok) { fs::remove_all(stage, ec); return false; }
                if (uf) {
                    upd_tmp_in = std::make_unique<Input>(upd_tmp_path);
                    upd_tmp_r = std::make_unique<CachedReader>(*upd_tmp_in);
                    use_upd_tmp = true;
                }
            }
#else
            (void)romfs_sec_size;
            (void)upd_romfs_sec_size;
            error = tr("Extração de NSZ disponível apenas no console Switch 2",
                       "NSZ extraction is only available on the Switch 2 console",
                       "La extracción de NSZ solo está disponible en la consola Switch 2");
            fs::remove_all(stage, ec);
            return false;
#endif
        }

        // 1) Extract ExeFS (PFS0) — from update when paired, otherwise from base
        if (has_upd && upd_is_ncz) {
#if defined(__SWITCH2__) || defined(NX2_PC_TOOL)
            if (progress) progress(fmt_progress(tr("Extraindo ExeFS (Update)", "Extracting ExeFS (Update)", "Extrayendo ExeFS (actualización)"), 0, total_bytes, 0), 0.0);
            if (!unpack_exefs_buffer(upd_ncz_exefs, stage, info, error)) { fs::remove_all(stage, ec); return false; }
            done_bytes += upd_exefs_size;
#endif
        } else {
        CachedReader& exefs_r = has_upd ? upd_raw_r : reader;
        const uint64_t exefs_nca_off = has_upd ? upd_entry.offset : prog_entry.offset;
        const uint64_t cur_exefs_off = has_upd ? upd_exefs_off : exefs_off;
        const uint8_t* cur_exefs_key = has_upd ? upd_key : body_key;
        const uint8_t* exefs_ctr = has_upd ? (upd_hdr + 0x400 + upd_exefs_sec * 0x200 + 0x140)
                                           : (prog_hdr + 0x400 + exefs_sec * 0x200 + 0x140);
        const bool cur_exefs_enc = has_upd ? upd_exefs_enc : exefs_enc;
        if (progress) progress(fmt_progress(has_upd ? tr("Extraindo ExeFS (Update)", "Extracting ExeFS (Update)", "Extrayendo ExeFS (actualización)")
                                                    : tr("Extraindo ExeFS", "Extracting ExeFS", "Extrayendo ExeFS"), 0, total_bytes, 0), 0.0);
        uint8_t phead[0x10]{};
        read_ctr_cached(exefs_r, exefs_nca_off, cur_exefs_off, cur_exefs_key, exefs_ctr, phead, sizeof(phead), tmp, cur_exefs_enc);
        if (std::memcmp(phead, "PFS0", 4) != 0) { error = tr("ExeFS PFS0 inválido", "Invalid ExeFS PFS0", "ExeFS PFS0 no válido"); fs::remove_all(stage, ec); return false; }
        const uint32_t fcount = rd32(phead + 4), str_sz = rd32(phead + 8);
        if (fcount == 0 || fcount > 256 || str_sz > 0x10000) { error = tr("Tabela ExeFS inválida", "Invalid ExeFS table", "Tabla ExeFS no válida"); fs::remove_all(stage, ec); return false; }
        const size_t tsz = size_t(fcount) * 0x18 + str_sz;
        std::vector<uint8_t> tbl(tsz);
        read_ctr_cached(exefs_r, exefs_nca_off, cur_exefs_off + 0x10, cur_exefs_key, exefs_ctr, tbl.data(), tsz, tmp, cur_exefs_enc);
        const uint8_t* strs = tbl.data() + size_t(fcount) * 0x18;
        const uint64_t pdata = cur_exefs_off + 0x10 + tsz;

        std::vector<std::string> present_mods;
        for (uint32_t i = 0; i < fcount; ++i) {
            const uint8_t* fe = tbl.data() + i * 0x18;
            const uint64_t off = rd64(fe), sz = rd64(fe + 8);
            const uint32_t noff = rd32(fe + 16);
            if (noff >= str_sz) continue;
            size_t nlen = 0;
            while (noff + nlen < str_sz && strs[noff + nlen] != 0) ++nlen;
            const std::string name(reinterpret_cast<const char*>(strs + noff), nlen);
            present_mods.push_back(name);
            const fs::path dst = stage / "exefs" / fs::u8path(name);
            if (!stream_ctr_to_file(exefs_r, exefs_nca_off, pdata + off, sz, cur_exefs_key, exefs_ctr, dst,
                                    buf, tmp, done_bytes, total_bytes, files_done, false, last_report_bytes,
                                    progress, std::string(tr("Extraindo ExeFS (", "Extracting ExeFS (", "Extrayendo ExeFS (")) + name + ")", error, cur_exefs_enc)) {
                fs::remove_all(stage, ec);
                return false;
            }
            if (name == "main.npdm" && sz >= 0x80 && sz <= (1u << 20)) {
                std::vector<uint8_t> npdm(static_cast<size_t>(sz));
                read_ctr_cached(exefs_r, exefs_nca_off, pdata + off, cur_exefs_key, exefs_ctr, npdm.data(), npdm.size(), tmp, cur_exefs_enc);
                parse_npdm_bytes(npdm.data(), npdm.size(), info);
            }
        }
        // Write 0-byte .stub for absent standard modules so donor modules never leak
        static const char* const kStdMods[] = {
            "rtld","main","subsdk0","subsdk1","subsdk2","subsdk3","subsdk4","subsdk5","subsdk6","subsdk7","subsdk8","subsdk9","sdk"
        };
        for (const char* mod : kStdMods) {
            if (std::find(present_mods.begin(), present_mods.end(), mod) == present_mods.end()) {
                std::ofstream stub(stage / "exefs" / (std::string(mod) + ".stub"), std::ios::binary);
            }
        }
        } // end ExeFS

        // 2) Extract RomFS — with BKTR patch when update is paired, otherwise base RomFS
        if (has_upd && upd_romfs_sec >= 0 && upd_romfs_size >= 0x50 && upd_is_bktr) {
            if (romfs_sec < 0) { error = tr("Update BKTR exige RomFS do jogo base", "BKTR update requires base game RomFS", "La actualización BKTR requiere el RomFS del juego base"); fs::remove_all(stage, ec); return false; }
            const fs::path romfs_bin = stage / "romfs.bin";
            CachedReader& br = use_base_tmp ? *base_tmp_r : reader;
            const uint64_t b_nca = use_base_tmp ? 0 : prog_entry.offset;
            const uint64_t b_sec = use_base_tmp ? 0 : romfs_sec_base;
            const bool b_enc = use_base_tmp ? false : romfs_enc;
            CachedReader& ur = use_upd_tmp ? *upd_tmp_r : upd_raw_r;
            const uint64_t u_nca = use_upd_tmp ? 0 : upd_entry.offset;
            const uint64_t u_sec = use_upd_tmp ? 0 : upd_romfs_sec_base;
            const bool u_enc = use_upd_tmp ? false : upd_romfs_enc;
            const uint8_t* base_rctr = prog_hdr + 0x400 + romfs_sec * 0x200 + 0x140;
            const uint8_t* upd_fsh = upd_hdr + 0x400 + upd_romfs_sec * 0x200;
            const uint8_t* upd_rctr = upd_fsh + 0x140;
            BktrPatch bktr;
            if (!bktr.load(ur, u_nca, u_sec, upd_key, upd_rctr, upd_fsh, u_enc, tmp, upd_romfs_sec_base)) {
                error = tr("Tabela BKTR do update inválida", "Invalid update BKTR table", "Tabla BKTR de la actualización no válida");
                fs::remove_all(stage, ec);
                return false;
            }
            info.romfs_is_dir = false;
            const auto read_level = [&](uint64_t pos, uint8_t* dst, size_t n) {
                return bktr.read(upd_romfs_rel_off + pos, dst, n, br, b_nca, b_sec, body_key, base_rctr, b_enc,
                                 ur, u_nca, u_sec, upd_key, upd_rctr, u_enc, tmp);
            };
            if (!write_romfs_level(read_level, upd_romfs_size, upd_fsh, romfs_bin, buf, done_bytes, total_bytes, last_report_bytes,
                                   progress,
                                   tr("Aplicando Update (RomFS)", "Applying Update (RomFS)", "Aplicando actualización (RomFS)"),
                                   tr("Aplicando Update (RomFS em partes, FAT32)", "Applying Update (split RomFS, FAT32)", "Aplicando actualización (RomFS dividido, FAT32)"),
                                   error)) {
                fs::remove_all(stage, ec);
                return false;
            }
        } else if (has_upd && upd_romfs_sec >= 0 && upd_romfs_size >= 0x50 && !upd_is_bktr) {
            CachedReader& ur = use_upd_tmp ? *upd_tmp_r : upd_raw_r;
            const uint64_t u_nca = use_upd_tmp ? 0 : upd_entry.offset;
            const uint64_t u_sec = use_upd_tmp ? 0 : upd_romfs_sec_base;
            const bool u_enc = use_upd_tmp ? false : upd_romfs_enc;
            const uint8_t* upd_fsh = upd_hdr + 0x400 + upd_romfs_sec * 0x200;
            const uint8_t* upd_rctr = upd_fsh + 0x140;
            const fs::path romfs_bin = stage / "romfs.bin";
            info.romfs_is_dir = false;
            const auto read_level = [&](uint64_t pos, uint8_t* dst, size_t n) {
                read_ctr_cached(ur, u_nca, u_sec + upd_romfs_rel_off + pos, upd_key, upd_rctr, dst, n, tmp, u_enc);
                return true;
            };
            if (!write_romfs_level(read_level, upd_romfs_size, upd_fsh, romfs_bin, buf, done_bytes, total_bytes, last_report_bytes,
                                   progress,
                                   tr("Extraindo RomFS (Update)", "Extracting RomFS (Update)", "Extrayendo RomFS (actualización)"),
                                   tr("Extraindo RomFS (Update, em partes, FAT32)", "Extracting RomFS (Update, split, FAT32)", "Extrayendo RomFS (actualización, dividido, FAT32)"),
                                   error)) {
                fs::remove_all(stage, ec);
                return false;
            }
        } else if (romfs_sec >= 0 && romfs_size >= 0x50) {
            const uint8_t* romfs_fsh = prog_hdr + 0x400 + romfs_sec * 0x200;
            const uint8_t* romfs_ctr = romfs_fsh + 0x140;
            const fs::path romfs_bin = stage / "romfs.bin";
            const uint64_t part_size = parted_size_for(romfs_bin, romfs_size);
            bool loose = false;
            // (a compressed RomFS's tables and files are read only through its layer: always romfs.bin)
            if (part_size && !CompressionLayer::present(romfs_fsh)) {
                // FAT32: loose romfs/ files (any kaiHEN) when each of them fits on the card; else romfs.bin in parts
                // (kaiHEN 20261201+), as one file of 4 GiB or more can't be stored loose either.
                uint8_t rhead[0x50]{};
                read_ctr_cached(reader, prog_entry.offset, romfs_off, body_key, romfs_ctr, rhead, sizeof(rhead), tmp, romfs_enc);
                if (rd64(rhead) != 0x50) { error = tr("Cabeçalho RomFS inválido", "Invalid RomFS header", "Cabecera RomFS no válida"); fs::remove_all(stage, ec); return false; }
                const uint64_t d_off = rd64(rhead + 0x18), d_sz = rd64(rhead + 0x20);
                const uint64_t f_off = rd64(rhead + 0x38), f_sz = rd64(rhead + 0x40);
                const uint64_t data_off = rd64(rhead + 0x48);
                if (d_sz > (32u << 20) || f_sz > (64u << 20)) { error = tr("Tabelas RomFS muito grandes", "RomFS tables are too large", "Tablas RomFS demasiado grandes"); fs::remove_all(stage, ec); return false; }
                std::vector<uint8_t> dirs(static_cast<size_t>(d_sz)), files(static_cast<size_t>(f_sz));
                read_ctr_cached(reader, prog_entry.offset, romfs_off + d_off, body_key, romfs_ctr, dirs.data(), dirs.size(), tmp, romfs_enc);
                read_ctr_cached(reader, prog_entry.offset, romfs_off + f_off, body_key, romfs_ctr, files.data(), files.size(), tmp, romfs_enc);
                uint64_t largest = 0;
                for (size_t at = 0; at + 0x20 <= files.size();) {  // (file entries: 0x20 bytes, then the name padded to 4)
                    largest = std::max(largest, rd64(files.data() + at + 0x10));
                    at += 0x20 + ((size_t(rd32(files.data() + at + 0x1C)) + 3) & ~size_t(3));
                }
                loose = largest < 0xFFFFF000ull;
                if (loose) {
                    info.romfs_is_dir = true;
                    if (progress) progress(fmt_progress(tr("Extraindo RomFS (FAT32)", "Extracting RomFS (FAT32)", "Extrayendo RomFS (FAT32)"), done_bytes, total_bytes, 0), double(done_bytes) / double(total_bytes));
                    if (!extract_loose_romfs_dir(reader, prog_entry.offset, romfs_off, data_off, dirs, files, 0,
                                                 stage / "romfs", body_key, romfs_ctr, buf, tmp, done_bytes, total_bytes,
                                                 files_done, last_report_bytes, progress, error, romfs_enc)) {
                        fs::remove_all(stage, ec);
                        return false;
                    }
                }
            }
            if (!loose) {
                info.romfs_is_dir = false;
                const auto read_level = [&](uint64_t pos, uint8_t* dst, size_t n) {
                    read_ctr_cached(reader, prog_entry.offset, romfs_off + pos, body_key, romfs_ctr, dst, n, tmp, romfs_enc);
                    return true;
                };
                if (!write_romfs_level(read_level, romfs_size, romfs_fsh, romfs_bin, buf, done_bytes, total_bytes, last_report_bytes,
                                       progress,
                                       tr("Extraindo RomFS", "Extracting RomFS", "Extrayendo RomFS"),
                                       tr("Extraindo RomFS (em partes, FAT32)", "Extracting RomFS (split, FAT32)", "Extrayendo RomFS (dividido, FAT32)"),
                                       error)) {
                    fs::remove_all(stage, ec);
                    return false;
                }
            }
        }
        base_tmp_r.reset(); base_tmp_in.reset();
        upd_tmp_r.reset(); upd_tmp_in.reset();
        fs::remove_all(base_tmp_path, ec);
        fs::remove_all(upd_tmp_path, ec);
        } // end !(prog_is_ncz && !has_upd)

        if (!write_info_txt(stage / "info.txt", info)) {
            error = tr("Não foi possível gravar info.txt", "Could not write info.txt", "No se pudo escribir info.txt");
            fs::remove_all(stage, ec);
            return false;
        }
        if (progress) progress(tr("Extração concluída", "Extraction complete", "Extracción completada"), 1.0);
        return true;
    } catch (...) {
        fs::remove_all(stage, ec);
        throw;
    }
}

namespace {

// The data NCA (content type Data 4 or PublicData 5) of a DLC of the game app_id (its id: the game's + 0x1000 + its index),
// the biggest when several; with the container's entries and tickets. false with `error` when none (NCZ, another game's).
bool find_aoc_data(const Input& input, const KeySet& keys, uint64_t app_id, std::vector<Entry>& entries,
                   std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>>& tickets, Entry& data_entry, uint8_t hdr[0xC00],
                   std::string& error) {
    if (!keys.has_header_key) {
        error = tr("Coloque prod.keys em /switch/prod.keys",
                   "Place prod.keys in /switch/prod.keys",
                   "Coloca prod.keys en /switch/prod.keys");
        return false;
    }
    if (!parse_container_entries(input, entries, error)) return false;
    collect_tickets(input, entries, tickets);
    bool found = false, other_game = false, compressed = false;
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        const bool is_nca = low.size() > 4 && low.substr(low.size() - 4) == ".nca";
        const bool is_ncz = low.size() > 4 && low.substr(low.size() - 4) == ".ncz";
        if ((!is_nca && !is_ncz) || e.size < 0xC00) continue;
        auto h = input.read(e.offset, 0xC00);
        aes128_xts_decrypt(keys.header_key.data(), 0, h.data(), h.size());
        if (std::memcmp(h.data() + 0x200, "NCA3", 4) != 0 && std::memcmp(h.data() + 0x200, "NCA2", 4) != 0) continue;
        if (h[0x205] != 4 && h[0x205] != 5) continue;
        const uint64_t tid = rd64(h.data() + 0x210);
        if ((tid & 0xFFF) == 0 || aoc_application_of(tid) != app_id) {
            other_game = true;
            continue;
        }
        if (is_ncz) {
            compressed = true;
            continue;
        }
        if (!found || e.size > data_entry.size) data_entry = e, std::memcpy(hdr, h.data(), 0xC00), found = true;
    }
    if (!found) {
        error = compressed ? tr("DLC compactado (NSZ/NCZ) ainda não é suportado: use o NSP do DLC",
                                "Compressed DLC (NSZ/NCZ) is not supported yet: use the DLC's NSP",
                                "Los DLC comprimidos (NSZ/NCZ) aún no son compatibles: usa el NSP del DLC")
                : other_game ? tr("Este DLC é de outro jogo",
                                  "This DLC belongs to another game",
                                  "Este DLC pertenece a otro juego")
                : tr("NCA de dados do DLC não encontrado (verifique se é um DLC e se prod.keys está completo)",
                     "DLC data NCA not found (verify it is a DLC and prod.keys is complete)",
                     "NCA de datos del DLC no encontrado (comprueba que es un DLC y que prod.keys está completo)");
        return false;
    }
    return true;
}

// The version in the content meta (.cnmt in the PFS0 of the meta NCA, content type 1) of the title tid; 0 when not read.
uint32_t aoc_meta_version(const Input& input, const KeySet& keys, const std::vector<Entry>& entries,
                          const std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>>& tickets, uint64_t tid) {
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        if (low.size() < 4 || low.substr(low.size() - 4) != ".nca" || e.size < 0xC00) continue;
        auto h = input.read(e.offset, 0xC00);
        aes128_xts_decrypt(keys.header_key.data(), 0, h.data(), h.size());
        if ((std::memcmp(h.data() + 0x200, "NCA3", 4) != 0 && std::memcmp(h.data() + 0x200, "NCA2", 4) != 0) || h[0x205] != 1 ||
            rd64(h.data() + 0x210) != tid)
            continue;
        uint8_t key[16]{};
        if (!derive_nca_body_key(h.data(), keys, tickets, key)) continue;
        for (int i = 0; i < 4; ++i) {
            const uint32_t mstart = rd32(h.data() + 0x240 + i * 0x10), mend = rd32(h.data() + 0x244 + i * 0x10);
            const uint8_t* fsh = h.data() + 0x400 + i * 0x200;
            if (mend <= mstart || fsh[2] != 1) continue;
            const uint64_t pfs = uint64_t(mstart) * 0x200 + rd64(fsh + 0x40), limit = rd64(fsh + 0x48);
            const bool enc = fsh[4] != 1;
            CachedReader reader(input);
            std::vector<uint8_t> tmp(0x10000 + 32);
            uint8_t head[0x10]{};
            read_ctr_cached(reader, e.offset, pfs, key, fsh + 0x140, head, sizeof head, tmp, enc);
            const uint32_t count = rd32(head + 4), names = rd32(head + 8);
            if (std::memcmp(head, "PFS0", 4) != 0 || !count || count > 16 || names > 0x1000) continue;
            std::vector<uint8_t> table(size_t(count) * 0x18 + names);
            read_ctr_cached(reader, e.offset, pfs + 0x10, key, fsh + 0x140, table.data(), table.size(), tmp, enc);
            for (uint32_t f = 0; f < count; ++f) {
                const uint8_t* fe = table.data() + f * 0x18;
                const uint32_t at = rd32(fe + 16);
                if (at >= names) continue;
                const std::string name(reinterpret_cast<const char*>(table.data() + count * 0x18 + at),
                                       strnlen(reinterpret_cast<const char*>(table.data() + count * 0x18 + at), names - at));
                const uint64_t off = 0x10 + table.size() + rd64(fe);
                if (name.size() < 5 || name.substr(name.size() - 5) != ".cnmt" || rd64(fe + 8) < 12 || off + 12 > limit) continue;
                uint8_t meta[12]{};
                read_ctr_cached(reader, e.offset, pfs + off, key, fsh + 0x140, meta, sizeof meta, tmp, enc);
                if (rd64(meta) == tid) return rd32(meta + 8);
            }
        }
    }
    return 0;
}

} // namespace

bool read_aoc_identity(const Input& input, const KeySet& keys, uint64_t app_id, AocIdentity& out, std::string& error) {
    out = {};
    std::vector<Entry> entries;
    std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> tickets;
    Entry data_entry{};
    uint8_t hdr[0xC00]{};
    if (!find_aoc_data(input, keys, app_id, entries, tickets, data_entry, hdr, error)) return false;
    const uint64_t tid = rd64(hdr + 0x210);
    out.index = uint32_t(tid & 0xFFF);
    out.nca = data_entry.name;
    out.version = aoc_meta_version(input, keys, entries, tickets, tid);
    return true;
}

bool extract_aoc_for_layered(const Input& input, const KeySet& keys, const std::filesystem::path& aoc_dir, uint64_t app_id,
                             uint32_t& index, const Sw1Progress& progress, std::string& error, uint64_t part_size) {
    namespace fs = std::filesystem;
    std::error_code ec;
    index = 0;
    std::vector<Entry> entries;
    std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> tickets;
    Entry data_entry{};
    uint8_t hdr[0xC00]{};
    if (!find_aoc_data(input, keys, app_id, entries, tickets, data_entry, hdr, error)) return false;
    index = uint32_t(rd64(hdr + 0x210) & 0xFFF);
    uint8_t key[16]{};
    if (!derive_nca_body_key(hdr, keys, tickets, key)) {
        error = tr("Chave do DLC ausente (ticket/title.keys ou key_area_key_application em prod.keys)",
                   "DLC key missing (ticket/title.keys or key_area_key_application in prod.keys)",
                   "Falta la clave del DLC (ticket/title.keys o key_area_key_application en prod.keys)");
        return false;
    }
    int sec = -1;
    uint64_t romfs_off = 0, romfs_size = 0;
    bool enc = true;
    for (int i = 0; i < 4 && sec < 0; ++i) {
        const uint32_t mstart = rd32(hdr + 0x240 + i * 0x10), mend = rd32(hdr + 0x244 + i * 0x10);
        if (mend <= mstart) continue;
        const uint8_t* fsh = hdr + 0x400 + i * 0x200;
        if (fsh[2] != 0 || std::memcmp(fsh + 0x08, "IVFC", 4) != 0) continue;
        if (BktrPatch::is_bktr(fsh)) {
            error = tr("DLC com patch de dados (BKTR) ainda não é suportado",
                       "DLC with data patch (BKTR) is not supported yet",
                       "Los DLC con parche de datos (BKTR) aún no son compatibles");
            return false;
        }
        sec = i;
        romfs_off = uint64_t(mstart) * 0x200 + rd64(fsh + 0x90);
        romfs_size = rd64(fsh + 0x98);
        enc = fsh[4] != 1;
    }
    if (sec < 0 || romfs_size < 0x50) {
        error = tr("RomFS do DLC não encontrada", "DLC RomFS not found", "RomFS del DLC no encontrada");
        return false;
    }
    char name[8];
    std::snprintf(name, sizeof name, "%04x", unsigned(index));
    const fs::path dir = aoc_dir / name;
    const std::string mark = "nca=" + data_entry.name + "\nsize=" + std::to_string(romfs_size) + "\n";
    {
        std::ifstream had(dir / ".ok", std::ios::binary);
        std::string seen((std::istreambuf_iterator<char>(had)), std::istreambuf_iterator<char>());
        if (had && seen == mark) {
            if (progress) progress(tr("DLC já extraído", "DLC already extracted", "DLC ya extraído"), 1.0);
            return true;
        }
    }
    fs::create_directories(aoc_dir, ec);
    try {
        CachedReader reader(input);
        std::vector<uint8_t> buf(4u << 20), tmp((4u << 20) + 32);
        uint64_t done = 0, last = 0;
        const uint8_t* fsh = hdr + 0x400 + sec * 0x200;
        const auto read_level = [&](uint64_t pos, uint8_t* dst, size_t n) {
            read_ctr_cached(reader, data_entry.offset, romfs_off + pos, key, fsh + 0x140, dst, n, tmp, enc);
            return true;
        };
        // (always a folder of parts, whatever the card: one layout for the module to read; through the NCA's compression
        // layer when it has one)
        const std::string dlc_label = tr("Extraindo DLC", "Extracting DLC", "Extrayendo DLC");
        if (!write_romfs_level(read_level, romfs_size, fsh, dir, buf, done, romfs_size, last, progress, dlc_label,
                               dlc_label, error, part_size)) {
            fs::remove_all(dir, ec);
            return false;
        }
        std::ofstream ok(dir / ".ok", std::ios::binary | std::ios::trunc);
        ok << mark;
        ok.close();
        if (!ok) {
            error = tr("Não foi possível gravar o marcador do DLC",
                       "Could not write DLC marker",
                       "No se pudo escribir el marcador del DLC");
            fs::remove_all(dir, ec);
            return false;
        }
    } catch (...) {
        fs::remove_all(dir, ec);
        throw;
    }
    if (progress) progress(tr("DLC extraído", "DLC extracted", "DLC extraído"), 1.0);
    return true;
}

#ifdef __SWITCH2__
namespace {

struct NupAsyncWriter {
    static constexpr size_t kChunkSize = 4u << 20;
    static constexpr size_t kPoolCount = 4;

    PartedFile* out = nullptr;
    Thread thread{};
    bool started = false;
    std::mutex mtx;
    std::condition_variable cv_free;
    std::condition_variable cv_ready;
    std::vector<std::vector<uint8_t>> pool;
    std::deque<size_t> free_q;
    std::deque<std::pair<size_t, size_t>> ready_q;
    bool eof = false;
    bool abort_flag = false;
    bool write_failed = false;
    size_t cur_idx = kPoolCount;
    size_t cur_pos = 0;

    explicit NupAsyncWriter(PartedFile* sink) : out(sink), pool(kPoolCount) {
        for (size_t i = 0; i < kPoolCount; ++i) {
            pool[i].resize(kChunkSize);
            free_q.push_back(i);
        }
        if (R_SUCCEEDED(threadCreate(&thread, &NupAsyncWriter::entry, this, nullptr, 0x20000, 0x2c, -2))) {
            if (R_SUCCEEDED(threadStart(&thread))) started = true;
            else threadClose(&thread);
        }
    }
    ~NupAsyncWriter() { stop_and_join(true); }

    static void entry(void* arg) { static_cast<NupAsyncWriter*>(arg)->run(); }

    void run() {
        for (;;) {
            std::pair<size_t, size_t> item{};
            {
                std::unique_lock<std::mutex> lk(mtx);
                cv_ready.wait(lk, [&] { return !ready_q.empty() || eof || abort_flag; });
                if (abort_flag || (ready_q.empty() && eof)) break;
                item = ready_q.front();
                ready_q.pop_front();
            }
            const bool ok = (item.second == 0) ||
                            out->write(pool[item.first].data(), item.second);
            {
                std::lock_guard<std::mutex> lk(mtx);
                if (!ok) write_failed = true;
                free_q.push_back(item.first);
            }
            cv_free.notify_one();
            if (!ok) break;
        }
    }

    bool acquire_cur() {
        if (cur_idx < kPoolCount) return true;
        if (!started) { cur_idx = 0; cur_pos = 0; return !write_failed; }
        std::unique_lock<std::mutex> lk(mtx);
        cv_free.wait(lk, [&] { return !free_q.empty() || write_failed || abort_flag; });
        if (write_failed || abort_flag) return false;
        cur_idx = free_q.front();
        free_q.pop_front();
        cur_pos = 0;
        return true;
    }

    bool flush_cur() {
        if (cur_idx >= kPoolCount || cur_pos == 0) return !write_failed;
        if (!started) {
            const bool ok = out->write(pool[cur_idx].data(), cur_pos);
            cur_pos = 0;
            if (!ok) write_failed = true;
            return ok;
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (write_failed || abort_flag) return false;
            ready_q.push_back({cur_idx, cur_pos});
        }
        cur_idx = kPoolCount;
        cur_pos = 0;
        cv_ready.notify_one();
        return true;
    }

    bool writable_span(uint8_t*& ptr, size_t& avail) {
        if (!acquire_cur()) return false;
        if (cur_pos >= kChunkSize) {
            if (!flush_cur() || !acquire_cur()) return false;
        }
        ptr = pool[cur_idx].data() + cur_pos;
        avail = kChunkSize - cur_pos;
        return true;
    }

    bool commit(size_t n) {
        cur_pos += n;
        return (cur_pos >= kChunkSize) ? flush_cur() : true;
    }

    bool write(const void* data, size_t len) {
        const auto* src = static_cast<const uint8_t*>(data);
        while (len > 0) {
            uint8_t* dst = nullptr;
            size_t avail = 0;
            if (!writable_span(dst, avail)) return false;
            const size_t take = std::min(len, avail);
            std::memcpy(dst, src, take);
            src += take;
            len -= take;
            if (!commit(take)) return false;
        }
        return true;
    }

    bool finish() {
        if (!flush_cur()) { stop_and_join(true); return false; }
        stop_and_join(false);
        return !write_failed;
    }

    void stop_and_join(bool abort_now) {
        if (!started) return;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (abort_now) abort_flag = true;
            else eof = true;
        }
        cv_ready.notify_all();
        cv_free.notify_all();
        threadWaitForExit(&thread);
        threadClose(&thread);
        started = false;
    }
};

} // namespace
#endif

bool extract_nup_for_layered(const Input& input, const std::filesystem::path& out_dir,
                             Sw1ExtractInfo& info, const Sw1Progress& progress, std::string& error,
                             bool force_reextract) {
#ifndef __SWITCH2__
    (void)input; (void)out_dir; (void)info; (void)progress; (void)force_reextract;
    error = tr("Extração de NUP para LayeredFS disponível apenas no Switch 2",
               "NUP extraction for LayeredFS is only available on Switch 2",
               "La extracción de NUP para LayeredFS solo está disponible en Switch 2");
    return false;
#else
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!force_reextract && read_extracted_sw1_info(out_dir, info)) {
        if (progress) progress(tr("Jogo já extraído; reutilizando", "Game already extracted; reusing", "Juego ya extraído; reutilizando"), 1.0);
        return true;
    }
    auto wr32 = [](uint8_t* p, uint32_t v) {
        p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
    };
    auto wr64 = [&](uint8_t* p, uint64_t v) { wr32(p, uint32_t(v)); wr32(p + 4, uint32_t(v >> 32)); };
    auto rom_hash = [](uint32_t parent, const std::string& name) {
        uint32_t h = parent ^ 123456789u;
        for (char ch : name) { h = (h >> 5) | (h << 27); h ^= uint8_t(ch); }
        return h;
    };
    auto rom_buckets = [](uint32_t n) {
        if (n < 3) return 3u;
        if (n < 19) return n | 1u;
        while (n % 2 == 0 || n % 3 == 0 || n % 5 == 0 || n % 7 == 0 || n % 11 == 0 || n % 13 == 0 || n % 17 == 0) ++n;
        return n;
    };

    const fs::path stage = out_dir;
    try {
        if (progress) progress(tr("Lendo índice do NUP…", "Reading NUP index…", "Leyendo índice del NUP…"), 0.0);
        archive_detail::Archive arch(input);
        auto [pkg, exefs_map] = arch.program();
        auto romfs_map = arch.romfs();

        // Build RomFS layout (Switch RomFS 0x200 header + 16-byte aligned file payloads + 4 hash/entry tables)
        struct RomFile { std::string name; uint64_t size; uint64_t idx; };
        struct RomDir { std::string name; int parent{}; std::vector<int> subs; std::vector<RomFile> files; };
        struct Node {
            std::map<std::string, std::unique_ptr<Node>> dirs;
            std::map<std::string, std::pair<uint64_t, uint64_t>> files;
        };
        Node root;
        for (const auto& [rpath, fidx] : romfs_map) {
            const auto fmeta = arch.file(fidx);
            Node* d = &root;
            size_t at = 0;
            for (;;) {
                const size_t sl = rpath.find('/', at);
                if (sl == std::string::npos) {
                    const std::string nm = rpath.substr(at);
                    if (d->dirs.count(nm)) {
                        error = std::string(tr("Conflito de arquivo/pasta no RomFS do NUP: ",
                                               "File/folder conflict in NUP RomFS: ",
                                               "Conflicto de archivo/carpeta en el RomFS del NUP: ")) + rpath;
                        return false;
                    }
                    d->files[nm] = {fmeta.size, fidx};
                    break;
                }
                const std::string nm = rpath.substr(at, sl - at);
                if (d->files.count(nm)) {
                    error = std::string(tr("Conflito de pasta/arquivo no RomFS do NUP: ",
                                           "Folder/file conflict in NUP RomFS: ",
                                           "Conflicto de carpeta/archivo en el RomFS del NUP: ")) + rpath;
                    return false;
                }
                auto& next = d->dirs[nm];
                if (!next) next = std::make_unique<Node>();
                d = next.get();
                at = sl + 1;
            }
        }
        std::vector<RomDir> dirs(1);
        std::vector<const Node*> nodes{&root};
        for (size_t k = 0; k < nodes.size(); ++k) {
            for (const auto& [nm, ch] : nodes[k]->dirs) {
                RomDir rd; rd.name = nm; rd.parent = int(k);
                dirs.push_back(std::move(rd));
                dirs[k].subs.push_back(int(dirs.size()) - 1);
                nodes.push_back(ch.get());
            }
            for (const auto& [nm, entry] : nodes[k]->files) {
                dirs[k].files.push_back({nm, entry.first, entry.second});
            }
        }
        auto pad4 = [](uint64_t n) { return (n + 3) & ~uint64_t{3}; };
        std::vector<uint32_t> dir_at(dirs.size());
        uint32_t dat = 0;
        for (size_t k = 0; k < dirs.size(); ++k) { dir_at[k] = dat; dat += uint32_t(0x18 + pad4(dirs[k].name.size())); }
        const uint32_t dirs_size = dat;
        std::vector<std::vector<uint32_t>> file_at(dirs.size());
        std::vector<std::vector<uint64_t>> file_off(dirs.size());
        struct Piece { uint64_t idx; uint64_t offset; uint64_t size; };
        std::vector<Piece> order;
        uint32_t fat = 0;
        uint64_t data_pos = 0;
        size_t nfiles = 0;
        for (size_t k = 0; k < dirs.size(); ++k) {
            for (const auto& rf : dirs[k].files) {
                data_pos = (data_pos + 15) & ~uint64_t{15};
                file_at[k].push_back(fat);
                file_off[k].push_back(data_pos);
                order.push_back({rf.idx, data_pos, rf.size});
                fat += uint32_t(0x20 + pad4(rf.name.size()));
                data_pos += rf.size;
                ++nfiles;
            }
        }
        const uint32_t files_size = fat;
        constexpr uint32_t kNone = 0xFFFFFFFFu;
        std::vector<uint32_t> dir_hash(rom_buckets(uint32_t(dirs.size())), kNone);
        std::vector<uint32_t> file_hash(rom_buckets(uint32_t(nfiles)), kNone);
        std::vector<uint8_t> dir_table(dirs_size, 0), file_table(files_size, 0);
        for (size_t k = 0; k < dirs.size(); ++k) {
            const auto& d = dirs[k];
            uint32_t sibling = kNone;
            if (k) {
                const auto& sibs = dirs[size_t(d.parent)].subs;
                auto it = std::find(sibs.begin(), sibs.end(), int(k));
                if (it + 1 != sibs.end()) sibling = dir_at[size_t(*(it + 1))];
            }
            const uint32_t parent_at = dir_at[size_t(d.parent)];
            const uint32_t h = rom_hash(parent_at, d.name) % uint32_t(dir_hash.size());
            uint8_t* e = dir_table.data() + dir_at[k];
            wr32(e, parent_at);
            wr32(e + 4, sibling);
            wr32(e + 8, d.subs.empty() ? kNone : dir_at[size_t(d.subs[0])]);
            wr32(e + 12, d.files.empty() ? kNone : file_at[k][0]);
            wr32(e + 16, dir_hash[h]);
            wr32(e + 20, uint32_t(d.name.size()));
            if (!d.name.empty()) std::memcpy(e + 0x18, d.name.data(), d.name.size());
            dir_hash[h] = dir_at[k];
            for (size_t j = 0; j < d.files.size(); ++j) {
                const auto& rf = d.files[j];
                const uint32_t fh = rom_hash(dir_at[k], rf.name) % uint32_t(file_hash.size());
                uint8_t* fe = file_table.data() + file_at[k][j];
                wr32(fe, dir_at[k]);
                wr32(fe + 4, j + 1 < d.files.size() ? file_at[k][j + 1] : kNone);
                wr64(fe + 8, file_off[k][j]);
                wr64(fe + 16, rf.size);
                wr32(fe + 24, file_hash[fh]);
                wr32(fe + 28, uint32_t(rf.name.size()));
                if (!rf.name.empty()) std::memcpy(fe + 0x20, rf.name.data(), rf.name.size());
                file_hash[fh] = file_at[k][j];
            }
        }
        const uint64_t tables_at = (0x200 + data_pos + 15) & ~uint64_t{15};
        std::vector<uint8_t> tparts[4];
        tparts[0].resize(dir_hash.size() * 4);
        for (size_t k = 0; k < dir_hash.size(); ++k) wr32(tparts[0].data() + 4 * k, dir_hash[k]);
        tparts[1] = std::move(dir_table);
        tparts[2].resize(file_hash.size() * 4);
        for (size_t k = 0; k < file_hash.size(); ++k) wr32(tparts[2].data() + 4 * k, file_hash[k]);
        tparts[3] = std::move(file_table);
        std::vector<uint8_t> rhead(0x200, 0);
        wr64(rhead.data(), 0x50);
        uint64_t where = tables_at;
        for (int k = 0; k < 4; ++k) {
            wr64(rhead.data() + 8 + 16 * k, where);
            wr64(rhead.data() + 16 + 16 * k, tparts[k].size());
            where += tparts[k].size();
        }
        wr64(rhead.data() + 0x48, 0x200);
        const uint64_t romfs_total_size = where;

        uint64_t total_bytes = romfs_total_size;
        for (const auto& [nm, fidx] : exefs_map) total_bytes += arch.file(fidx).size;
        uint64_t done_bytes = 0, last_report = 0;

        fs::remove_all(stage / "exefs", ec);
        fs::remove_all(stage / "romfs.bin", ec);
        fs::remove_all(stage / "romfs", ec);
        fs::remove(stage / "info.txt", ec);
        fs::create_directories(stage / "exefs", ec);
        if (ec) { error = tr("Não foi possível criar pasta exefs/", "Could not create exefs/ folder", "No se pudo crear la carpeta exefs/"); return false; }

        CachedReader reader(input);
        std::vector<uint8_t> in_buf(4u << 20), out_buf(2u << 20);
        std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> zctx(ZSTD_createDCtx(), ZSTD_freeDCtx);
        if (!zctx) { error = tr("Falha ao alocar decodificador Zstd", "Failed to allocate Zstd decoder", "Error al asignar el decodificador Zstd"); return false; }

        const auto t_start = std::chrono::steady_clock::now();
        auto report_progress = [&](const char* label) {
            if (!progress || total_bytes == 0) return;
            if (done_bytes < total_bytes && done_bytes - last_report < (16u << 20)) return;
            last_report = done_bytes;
            std::string msg = fmt_progress(label, done_bytes, total_bytes, 0);
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
            if (secs >= 0.5 && done_bytes > 0) {
                const double mbps = (double(done_bytes) / double(1u << 20)) / secs;
                char spd[32];
                std::snprintf(spd, sizeof(spd), " · %.1f MB/s", mbps);
                msg += spd;
            }
            progress(msg, std::min(1.0, double(done_bytes) / double(total_bytes)));
        };

        auto stream_nup_file = [&](const archive_detail::File& f, std::FILE* out, const char* label) -> bool {
            if (f.size == 0) return true;
            if (f.codec == 0) {
                if (f.stored != f.size) { error = tr("Tamanho inconsistente de arquivo no NUP", "Inconsistent file size in NUP", "Tamaño de archivo inconsistente en el NUP"); return false; }
                uint64_t pos = 0;
                while (pos < f.size) {
                    const size_t n = size_t(std::min<uint64_t>(in_buf.size(), f.size - pos));
                    reader.read(f.at + pos, in_buf.data(), n);
                    if (std::fwrite(in_buf.data(), 1, n, out) != n) {
                        error = tr("Falha ao gravar arquivo extraído do NUP (cartão cheio?)",
                                   "Failed to write file extracted from NUP (SD card full?)",
                                   "Error al escribir el archivo extraído del NUP (¿tarjeta llena?)");
                        return false;
                    }
                    pos += n;
                    done_bytes += n;
                    report_progress(label);
                }
                return true;
            }
            if (f.codec == 1) {
                ZSTD_DCtx_reset(zctx.get(), ZSTD_reset_session_only);
                ZSTD_DCtx_setParameter(zctx.get(), ZSTD_d_windowLogMax, 26);
                uint64_t pos = 0, produced = 0;
                size_t rc = 1;
                while (pos < f.stored) {
                    const size_t n = size_t(std::min<uint64_t>(in_buf.size(), f.stored - pos));
                    reader.read(f.at + pos, in_buf.data(), n);
                    pos += n;
                    ZSTD_inBuffer zin{in_buf.data(), n, 0};
                    while (zin.pos < zin.size) {
                        ZSTD_outBuffer zout{out_buf.data(), out_buf.size(), 0};
                        const size_t before = zin.pos;
                        rc = ZSTD_decompressStream(zctx.get(), &zout, &zin);
                        if (ZSTD_isError(rc)) {
                            error = std::string(tr("Erro Zstd no NUP: ", "Zstd error in NUP: ", "Error Zstd en el NUP: ")) + ZSTD_getErrorName(rc);
                            return false;
                        }
                        if (zout.pos > 0) {
                            if (std::fwrite(out_buf.data(), 1, zout.pos, out) != zout.pos) {
                                error = tr("Falha ao gravar arquivo descomprimido do NUP (cartão cheio?)",
                                           "Failed to write decompressed NUP file (SD card full?)",
                                           "Error al escribir el archivo descomprimido del NUP (¿tarjeta llena?)");
                                return false;
                            }
                            produced += zout.pos;
                            done_bytes += zout.pos;
                            report_progress(label);
                        }
                        if (!zout.pos && before == zin.pos) { error = tr("Fluxo Zstd truncado no NUP", "Truncated Zstd stream in NUP", "Flujo Zstd truncado en el NUP"); return false; }
                    }
                }
                if (rc != 0 || produced != f.size) { error = tr("Arquivo Zstd incompleto no NUP", "Incomplete Zstd file in NUP", "Archivo Zstd incompleto en el NUP"); return false; }
                return true;
            }
            if (f.codec == 2) {
                uint8_t hdr[16];
                reader.read(f.at, hdr, sizeof hdr);
                uint32_t shift = 0, num_blocks = 0;
                if (nx2_lz4b_parse_header(hdr, f.stored, f.size, &shift, &num_blocks) != 0) {
                    error = tr("Cabeçalho LZ4B inválido no NUP", "Invalid LZ4B header in NUP", "Cabecera LZ4B no válida en el NUP");
                    return false;
                }
                const uint64_t bsize = uint64_t{1} << shift;
                const uint64_t table_end = 16ull + (uint64_t(num_blocks) + 1ull) * 8ull;
                std::vector<uint8_t> raw_offs(257 * 8);
                uint64_t got = 0;
                for (uint32_t base = 0; base < num_blocks; base += 256u) {
                    const uint32_t batch = std::min<uint32_t>(256u, num_blocks - base);
                    reader.read(f.at + 16ull + uint64_t(base) * 8ull, raw_offs.data(), (uint64_t(batch) + 1ull) * 8ull);
                    for (uint32_t j = 0; j < batch; ++j) {
                        const uint64_t boff = rd64(raw_offs.data() + size_t(j) * 8u);
                        const uint64_t bend = rd64(raw_offs.data() + size_t(j + 1u) * 8u);
                        const uint64_t rlen = std::min<uint64_t>(bsize, f.size - got);
                        if (boff < table_end || bend < boff || bend > f.stored) { error = tr("Tabela LZ4B inválida no NUP", "Invalid LZ4B table in NUP", "Tabla LZ4B no válida en el NUP"); return false; }
                        const uint64_t blen = bend - boff;
                        if (blen == 0 || blen > rlen) { error = tr("Bloco LZ4B inválido no NUP", "Invalid LZ4B block in NUP", "Bloque LZ4B no válido en el NUP"); return false; }
                        if (blen == rlen) {
                            reader.read(f.at + boff, out_buf.data(), size_t(rlen));
                        } else {
                            reader.read(f.at + boff, in_buf.data(), size_t(blen));
                            if (nx2_lz4_decompress_safe(in_buf.data(), size_t(blen), out_buf.data(), size_t(rlen)) != 0) {
                                error = tr("Bloco LZ4B corrompido no NUP", "Corrupted LZ4B block in NUP", "Bloque LZ4B dañado en el NUP");
                                return false;
                            }
                        }
                        if (std::fwrite(out_buf.data(), 1, size_t(rlen), out) != size_t(rlen)) {
                            error = tr("Falha ao gravar arquivo LZ4B do NUP (cartão cheio?)",
                                       "Failed to write LZ4B file from NUP (SD card full?)",
                                       "Error al escribir el archivo LZ4B del NUP (¿tarjeta llena?)");
                            return false;
                        }
                        got += rlen;
                        done_bytes += rlen;
                        report_progress(label);
                    }
                }
                return got == f.size;
            }
            error = tr("Codec não suportado no NUP", "Unsupported codec in NUP", "Códec no compatible en el NUP");
            return false;
        };

        if (progress) progress(tr("Extraindo ExeFS do NUP…", "Extracting ExeFS from NUP…", "Extrayendo ExeFS del NUP…"), 0.01);
        for (const auto& [nm, fidx] : exefs_map) {
            const auto fmeta = arch.file(fidx);
            const fs::path dst = stage / "exefs" / nm;
            std::FILE* fp = std::fopen(dst.string().c_str(), "wb");
            if (!fp) { error = std::string(tr("Não foi possível criar exefs/", "Could not create exefs/", "No se pudo crear exefs/")) + nm; return false; }
            const bool ok = stream_nup_file(fmeta, fp, tr("Extraindo ExeFS", "Extracting ExeFS", "Extrayendo ExeFS"));
            if (std::fclose(fp) != 0 || !ok) return false;
        }
        static const char* const kStubMods[] = {
            "rtld", "main", "subsdk0", "subsdk1", "subsdk2", "subsdk3",
            "subsdk4", "subsdk5", "subsdk6", "subsdk7", "subsdk8", "subsdk9", "sdk"
        };
        for (const char* m : kStubMods) {
            if (!fs::exists(stage / "exefs" / m, ec)) {
                std::FILE* sf = std::fopen((stage / "exefs" / (std::string(m) + ".stub")).string().c_str(), "wb");
                if (sf) std::fclose(sf);
            }
        }

        info = Sw1ExtractInfo{};
        info.title_id = pkg.title;
        info.kind = ((pkg.title >> 56) == 0x04) ? 2 : 1;
        {
            std::ifstream nf(stage / "exefs" / "main.npdm", std::ios::binary);
            if (nf) {
                std::vector<uint8_t> npdm((std::istreambuf_iterator<char>(nf)), std::istreambuf_iterator<char>());
                parse_npdm_bytes(npdm.data(), npdm.size(), info);
            }
        }

        if (!order.empty()) {
            // Release exefs scratch buffer before allocating async RomFS ring pool
            std::vector<uint8_t>().swap(out_buf);

            // (a FAT32 card holds no file of 4 GiB or more: there, romfs.bin is a folder of parts, 00, 01, ..., which
            // kaiHEN 20261201+ LayeredFS reads as one image)
            const fs::path rpath = stage / "romfs.bin";
            const uint64_t part_size = parted_size_for(rpath, romfs_total_size);
            const char* romfs_label = part_size
                ? tr("Extraindo RomFS (em partes, FAT32)", "Extracting RomFS (split, FAT32)", "Extrayendo RomFS (dividido, FAT32)")
                : tr("Extraindo RomFS", "Extracting RomFS", "Extrayendo RomFS");
            PartedFile rf;
            if (!rf.open(rpath, part_size, true)) { error = tr("Não foi possível criar romfs.bin", "Could not create romfs.bin", "No se pudo crear romfs.bin"); return false; }

            bool ok = false;
            try {
                NupAsyncWriter writer(&rf);
                auto stream_romfs_file = [&](const archive_detail::File& f) -> bool {
                    if (f.size == 0) return true;
                    if (f.codec == 0) {
                        if (f.stored != f.size) { error = tr("Tamanho inconsistente de arquivo no NUP", "Inconsistent file size in NUP", "Tamaño de archivo inconsistente en el NUP"); return false; }
                        uint64_t pos = 0;
                        while (pos < f.size) {
                            uint8_t* dst = nullptr;
                            size_t avail = 0;
                            if (!writer.writable_span(dst, avail)) {
                                error = tr("Falha ao gravar romfs.bin (cartão cheio?)", "Failed to write romfs.bin (SD card full?)", "Error al escribir romfs.bin (¿tarjeta llena?)");
                                return false;
                            }
                            const size_t n = size_t(std::min<uint64_t>(avail, f.size - pos));
                            reader.read(f.at + pos, dst, n);
                            if (!writer.commit(n)) {
                                error = tr("Falha ao gravar romfs.bin (cartão cheio?)", "Failed to write romfs.bin (SD card full?)", "Error al escribir romfs.bin (¿tarjeta llena?)");
                                return false;
                            }
                            pos += n;
                            done_bytes += n;
                            report_progress(romfs_label);
                        }
                        return true;
                    }
                    if (f.codec == 1) {
                        ZSTD_DCtx_reset(zctx.get(), ZSTD_reset_session_only);
                        ZSTD_DCtx_setParameter(zctx.get(), ZSTD_d_windowLogMax, 26);
                        uint64_t pos = 0, produced = 0;
                        size_t rc = 1;
                        while (pos < f.stored) {
                            const size_t n = size_t(std::min<uint64_t>(in_buf.size(), f.stored - pos));
                            reader.read(f.at + pos, in_buf.data(), n);
                            pos += n;
                            ZSTD_inBuffer zin{in_buf.data(), n, 0};
                            while (zin.pos < zin.size) {
                                uint8_t* dst = nullptr;
                                size_t avail = 0;
                                if (!writer.writable_span(dst, avail)) {
                                    error = tr("Falha ao gravar romfs.bin descomprimido (cartão cheio?)",
                                               "Failed to write decompressed romfs.bin (SD card full?)",
                                               "Error al escribir romfs.bin descomprimido (¿tarjeta llena?)");
                                    return false;
                                }
                                ZSTD_outBuffer zout{dst, avail, 0};
                                const size_t before = zin.pos;
                                rc = ZSTD_decompressStream(zctx.get(), &zout, &zin);
                                if (ZSTD_isError(rc)) {
                                    error = std::string(tr("Erro Zstd no NUP: ", "Zstd error in NUP: ", "Error Zstd en el NUP: ")) + ZSTD_getErrorName(rc);
                                    return false;
                                }
                                if (zout.pos > 0) {
                                    if (!writer.commit(zout.pos)) {
                                        error = tr("Falha ao gravar romfs.bin descomprimido (cartão cheio?)",
                                                   "Failed to write decompressed romfs.bin (SD card full?)",
                                                   "Error al escribir romfs.bin descomprimido (¿tarjeta llena?)");
                                        return false;
                                    }
                                    produced += zout.pos;
                                    done_bytes += zout.pos;
                                    report_progress(romfs_label);
                                }
                                if (!zout.pos && before == zin.pos) { error = tr("Fluxo Zstd truncado no NUP", "Truncated Zstd stream in NUP", "Flujo Zstd truncado en el NUP"); return false; }
                            }
                        }
                        if (rc != 0 || produced != f.size) { error = tr("Arquivo Zstd incompleto no NUP", "Incomplete Zstd file in NUP", "Archivo Zstd incompleto en el NUP"); return false; }
                        return true;
                    }
                    if (f.codec == 2) {
                        uint8_t hdr[16];
                        reader.read(f.at, hdr, sizeof hdr);
                        uint32_t shift = 0, num_blocks = 0;
                        if (nx2_lz4b_parse_header(hdr, f.stored, f.size, &shift, &num_blocks) != 0) {
                            error = tr("Cabeçalho LZ4B inválido no NUP", "Invalid LZ4B header in NUP", "Cabecera LZ4B no válida en el NUP");
                            return false;
                        }
                        const uint64_t bsize = uint64_t{1} << shift;
                        const uint64_t table_end = 16ull + (uint64_t(num_blocks) + 1ull) * 8ull;
                        std::vector<uint8_t> raw_offs(257 * 8), lz_plain(NX2_LZ4B_MAX_BLOCK);
                        uint64_t got = 0;
                        for (uint32_t base = 0; base < num_blocks; base += 256u) {
                            const uint32_t batch = std::min<uint32_t>(256u, num_blocks - base);
                            reader.read(f.at + 16ull + uint64_t(base) * 8ull, raw_offs.data(), (uint64_t(batch) + 1ull) * 8ull);
                            for (uint32_t j = 0; j < batch; ++j) {
                                const uint64_t boff = rd64(raw_offs.data() + size_t(j) * 8u);
                                const uint64_t bend = rd64(raw_offs.data() + size_t(j + 1u) * 8u);
                                const uint64_t rlen = std::min<uint64_t>(bsize, f.size - got);
                                if (boff < table_end || bend < boff || bend > f.stored) { error = tr("Tabela LZ4B inválida no NUP", "Invalid LZ4B table in NUP", "Tabla LZ4B no válida en el NUP"); return false; }
                                const uint64_t blen = bend - boff;
                                if (blen == 0 || blen > rlen) { error = tr("Bloco LZ4B inválido no NUP", "Invalid LZ4B block in NUP", "Bloque LZ4B no válido en el NUP"); return false; }
                                uint8_t* dst = nullptr;
                                size_t avail = 0;
                                const bool direct = writer.writable_span(dst, avail) && avail >= size_t(rlen);
                                uint8_t* target = direct ? dst : lz_plain.data();
                                if (blen == rlen) {
                                    reader.read(f.at + boff, target, size_t(rlen));
                                } else {
                                    reader.read(f.at + boff, in_buf.data(), size_t(blen));
                                    if (nx2_lz4_decompress_safe(in_buf.data(), size_t(blen), target, size_t(rlen)) != 0) {
                                        error = tr("Bloco LZ4B corrompido no NUP", "Corrupted LZ4B block in NUP", "Bloque LZ4B dañado en el NUP");
                                        return false;
                                    }
                                }
                                if (direct) {
                                    if (!writer.commit(size_t(rlen))) { error = tr("Falha ao gravar romfs.bin LZ4B (cartão cheio?)", "Failed to write LZ4B romfs.bin (SD card full?)", "Error al escribir romfs.bin LZ4B (¿tarjeta llena?)"); return false; }
                                } else {
                                    if (!writer.write(lz_plain.data(), size_t(rlen))) { error = tr("Falha ao gravar romfs.bin LZ4B (cartão cheio?)", "Failed to write LZ4B romfs.bin (SD card full?)", "Error al escribir romfs.bin LZ4B (¿tarjeta llena?)"); return false; }
                                }
                                got += rlen;
                                done_bytes += rlen;
                                report_progress(romfs_label);
                            }
                        }
                        return got == f.size;
                    }
                    error = tr("Codec não suportado no NUP", "Unsupported codec in NUP", "Códec no compatible en el NUP");
                    return false;
                };

                ok = writer.write(rhead.data(), rhead.size());
                uint64_t cur = 0;
                static const uint8_t kZeros[64]{};
                for (const auto& pc : order) {
                    if (!ok) break;
                    uint64_t gap = pc.offset - cur;
                    while (gap > 0 && ok) {
                        const size_t w = size_t(std::min<uint64_t>(gap, sizeof(kZeros)));
                        ok = writer.write(kZeros, w);
                        gap -= w;
                    }
                    if (ok) ok = stream_romfs_file(arch.file(pc.idx));
                    cur = pc.offset + pc.size;
                }
                if (ok) {
                    uint64_t pad = tables_at - 0x200 - data_pos;
                    while (pad > 0 && ok) {
                        const size_t w = size_t(std::min<uint64_t>(pad, sizeof(kZeros)));
                        ok = writer.write(kZeros, w);
                        pad -= w;
                    }
                    for (int k = 0; k < 4 && ok; ++k) {
                        if (!tparts[k].empty()) ok = writer.write(tparts[k].data(), tparts[k].size());
                    }
                }
                if (ok) ok = writer.finish();
            } catch (...) {
                rf.close();
                fs::remove_all(rpath, ec);
                throw;
            }
            if (!rf.close() || !ok) {
                if (error.empty()) error = tr("Falha ao gravar romfs.bin (sem espaço no cartão?)",
                                              "Failed to write romfs.bin (out of space on SD card?)",
                                              "Error al escribir romfs.bin (¿sin espacio en la tarjeta?)");
                fs::remove_all(rpath, ec);
                return false;
            }
        }

        if (!write_info_txt(stage / "info.txt", info)) {
            error = tr("Não foi possível gravar info.txt", "Could not write info.txt", "No se pudo escribir info.txt");
            return false;
        }
        if (progress) progress(tr("Extração concluída", "Extraction complete", "Extracción completada"), 1.0);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
#endif
}

bool read_extracted_sw1_info(const std::filesystem::path& game_dir, Sw1ExtractInfo& info) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(game_dir / "info.txt", ec) || !fs::is_directory(game_dir / "exefs", ec)) return false;
    if (!load_info_txt(game_dir / "info.txt", info)) return false;
    if (info.npdm_flags == 0) {
        std::ifstream nf(game_dir / "exefs" / "main.npdm", std::ios::binary);
        if (nf) {
            std::vector<uint8_t> npdm((std::istreambuf_iterator<char>(nf)), std::istreambuf_iterator<char>());
            parse_npdm_bytes(npdm.data(), npdm.size(), info);
        }
    }
    return true;
}

std::string format_sw1_donor_reqs(const Sw1ExtractInfo& info, UiLang lang) {
    auto t = [lang](const char* pt, const char* en, const char* es) {
        return tr_for(lang, pt, en, es);
    };
    std::string out = t("Requer: ", "Requires: ", "Requiere: ");
    if (info.kind == 2) {
        out += t("Switch 2 (Nativo)", "Switch 2 (Native)", "Switch 2 (Nativo)");
    } else if (info.kind == 4) {
        out += t("SW1 32-bit", "32-bit SW1", "SW1 32-bit");
    } else if (info.aspace == 1) {
        out += t("64-bit antigo (36-bit / 2017)", "64-bit Old (36-bit / 2017)", "64-bit antiguo (36-bit / 2017)");
    } else {
        out += "64-bit";
    }
    if (info.sys_res_mb > 0) {
        out += " · SysRes " + std::to_string(info.sys_res_mb) + " MB" + (info.kind == 2 ? "" : " (SW1 2021+)");
    } else if (info.kind == 1 && info.aspace != 1) {
        out += t(" · SysRes 0 MB (ex: Sword)", " · SysRes 0 MB", " · SysRes 0 MB (ej: Sword)");
    }
    if (!info.special_svcs.empty()) {
        out += std::string(t(" · Especial: ", " · Special: ", " · Especial: ")) + info.special_svcs;
    }
    if (info.save_size > 0) {
        const unsigned mb = static_cast<unsigned>((info.save_size + (1u << 20) - 1) >> 20);
        out += std::string(t(" · Save ", " · Save ", " · Guardado ")) + std::to_string(mb) + " MB";
    }
    return out;
}

#ifdef NX2_PC_TOOL
void set_host_large_file_support(bool allow_large_files) {
    g_host_large_file_support = allow_large_files;
}

void set_host_target_program_nca(const std::string& nca_name, uint64_t override_title_id,
                                 const std::string& override_title, const std::string& override_publisher,
                                 const std::string& override_version, const std::vector<uint8_t>& override_icon) {
    g_target_program_nca = nca_name;
    g_override_title_id = override_title_id;
    g_override_title = override_title;
    g_override_publisher = override_publisher;
    g_override_version = override_version;
    g_override_icon = override_icon;
}

void clear_host_target_program_nca() {
    g_target_program_nca.clear();
    g_override_title_id = 0;
    g_override_title.clear();
    g_override_publisher.clear();
    g_override_version.clear();
    g_override_icon.clear();
}

bool list_sw1_programs(const Input& input, const KeySet& keys, std::vector<Sw1ProgramEntry>& out, std::string& error) {
    out.clear();
    if (!keys.has_header_key) {
        error = "Coloque prod.keys em /switch/prod.keys";
        return false;
    }
    std::vector<Entry> entries;
    if (!parse_container_entries(input, entries, error)) return false;
    std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> tickets;
    collect_tickets(input, entries, tickets);

    // Optional .cnmt.xml parsing: preserves official program ordering and Program->Control pairing
    std::vector<std::string> cnmt_prog_order;
    std::map<std::string, std::string> cnmt_prog_to_ctrl;
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        if (low.size() > 9 && low.substr(low.size() - 9) == ".cnmt.xml" && e.size > 0 && e.size <= (1u << 20)) {
            auto raw = input.read(e.offset, static_cast<size_t>(e.size));
            std::string xml(reinterpret_cast<const char*>(raw.data()), raw.size());
            std::string last_prog_id;
            size_t pos = 0;
            while ((pos = xml.find("<Content>", pos)) != std::string::npos) {
                const size_t end = xml.find("</Content>", pos);
                if (end == std::string::npos) break;
                const std::string blk = xml.substr(pos, end - pos);
                auto tag = [&](const char* open_t, const char* close_t) -> std::string {
                    const size_t a = blk.find(open_t);
                    if (a == std::string::npos) return {};
                    const size_t s = a + std::strlen(open_t);
                    const size_t b = blk.find(close_t, s);
                    return b == std::string::npos ? std::string{} : lower_ascii(trim(blk.substr(s, b - s)));
                };
                const std::string ctype = tag("<Type>", "</Type>");
                const std::string cid = tag("<Id>", "</Id>");
                if (ctype == "program" && !cid.empty()) {
                    cnmt_prog_order.push_back(cid);
                    last_prog_id = cid;
                } else if (ctype == "control" && !cid.empty() && !last_prog_id.empty() && !cnmt_prog_to_ctrl.count(last_prog_id)) {
                    cnmt_prog_to_ctrl[last_prog_id] = cid;
                }
                pos = end + 10;
            }
            break;
        }
    }

    struct CtrlInfo {
        std::string id_stem;
        uint64_t tid{};
        uint32_t content_index{};
        Sw1Metadata meta;
    };
    std::vector<CtrlInfo> ctrls;

    auto hdr_is_bktr = [](const uint8_t h[0xC00]) {
        for (int i = 0; i < 4; ++i) {
            if (!rd32(h + 0x244 + i * 0x10)) continue;
            if (BktrPatch::is_bktr(h + 0x400 + i * 0x200)) return true;
        }
        return false;
    };
    auto id_stem_of = [](const std::string& fname) {
        std::string low = lower_ascii(fname);
        if (low.size() > 4 && (low.substr(low.size() - 4) == ".nca" || low.substr(low.size() - 4) == ".ncz")) {
            low.resize(low.size() - 4);
        }
        return low;
    };

    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        const bool is_nca = low.size() > 4 && low.substr(low.size() - 4) == ".nca";
        const bool is_ncz = low.size() > 4 && low.substr(low.size() - 4) == ".ncz";
        if ((!is_nca && !is_ncz) || e.size < 0xC00) continue;
        auto hdr = input.read(e.offset, 0xC00);
        aes128_xts_decrypt(keys.header_key.data(), 0, hdr.data(), hdr.size());
        if (std::memcmp(hdr.data() + 0x200, "NCA3", 4) != 0 && std::memcmp(hdr.data() + 0x200, "NCA2", 4) != 0) continue;
        const uint8_t ctype = hdr[0x205];
        const uint64_t tid = rd64(hdr.data() + 0x210);
        const uint32_t cidx = rd32(hdr.data() + 0x218);
        if (ctype == 0 && !hdr_is_bktr(hdr.data())) {
            Sw1ProgramEntry pe;
            pe.nca_name = e.name;
            pe.raw_title_id = tid;
            pe.title_id = tid;
            pe.content_index = cidx;
            pe.size = e.size;
            pe.is_ncz = is_ncz;
            out.push_back(std::move(pe));
        } else if (is_nca && ctype == 2) {
            uint8_t ckey[16]{};
            if (derive_nca_body_key(hdr.data(), keys, tickets, ckey)) {
                Sw1Metadata cm;
                if (extract_control_romfs(input, e.offset, hdr.data(), ckey, cm)) {
                    ctrls.push_back({id_stem_of(e.name), tid, cidx, std::move(cm)});
                }
            }
        }
    }

    // Order programs: prefer .cnmt.xml order when available, else (raw_title_id, content_index, nca_name)
    auto cnmt_rank = [&](const std::string& nca_name) -> size_t {
        const std::string st = id_stem_of(nca_name);
        for (size_t i = 0; i < cnmt_prog_order.size(); ++i) {
            if (cnmt_prog_order[i] == st) return i;
        }
        return cnmt_prog_order.size();
    };
    std::stable_sort(out.begin(), out.end(), [&](const Sw1ProgramEntry& a, const Sw1ProgramEntry& b) {
        const size_t ra = cnmt_rank(a.nca_name), rb = cnmt_rank(b.nca_name);
        if (ra != rb) return ra < rb;
        if (a.raw_title_id != b.raw_title_id) return a.raw_title_id < b.raw_title_id;
        if (a.content_index != b.content_index) return a.content_index < b.content_index;
        return a.nca_name < b.nca_name;
    });

    // Attach matching Control NCA metadata and ensure each program gets a distinct 16-hex title_id
    std::map<uint64_t, uint32_t> seen_tids;
    std::map<std::string, int> title_counts;
    for (size_t idx = 0; idx < out.size(); ++idx) {
        auto& pe = out[idx];
        const CtrlInfo* match = nullptr;
        const std::string st = id_stem_of(pe.nca_name);
        if (auto it = cnmt_prog_to_ctrl.find(st); it != cnmt_prog_to_ctrl.end()) {
            for (const auto& c : ctrls) {
                if (c.id_stem == it->second) { match = &c; break; }
            }
        }
        if (!match) {
            for (const auto& c : ctrls) {
                if (c.tid == pe.raw_title_id && c.content_index == pe.content_index) { match = &c; break; }
            }
        }
        if (!match) {
            for (const auto& c : ctrls) {
                if (c.tid == pe.raw_title_id) { match = &c; break; }
            }
        }
        if (!match && idx < ctrls.size()) match = &ctrls[idx];
        if (!match && !ctrls.empty()) match = &ctrls[0];

        if (match) {
            pe.title = flat_line(match->meta.title);
            pe.publisher = flat_line(match->meta.publisher);
            pe.version = flat_line(match->meta.display_version);
            pe.icon = match->meta.icon;
        }
        // Guarantee distinct title_id across all programs in the collection
        uint64_t candidate = pe.raw_title_id;
        if (seen_tids.count(candidate)) {
            const uint64_t base = pe.raw_title_id & ~0xFFFull;
            uint32_t slot = static_cast<uint32_t>(idx) & 0xFFFu;
            while (seen_tids.count(base | slot)) slot = (slot + 1u) & 0xFFFu;
            candidate = base | slot;
        }
        seen_tids[candidate] = 1;
        pe.title_id = candidate;
        if (!pe.title.empty()) title_counts[pe.title]++;
    }

    // Disambiguate identical titles across multiple sub-programs
    if (out.size() > 1) {
        for (size_t idx = 0; idx < out.size(); ++idx) {
            auto& pe = out[idx];
            if (pe.title.empty()) {
                pe.title = "Program #" + std::to_string(idx);
            } else if (title_counts[pe.title] > 1) {
                pe.title += " [Program " + std::to_string(idx) + "]";
            }
        }
    }
    return true;
}

namespace {

struct RomfsFileMeta {
    std::string rel_path; // forward-slash relative path without leading '/'
    uint64_t data_offset{};
    uint64_t size{};
};

bool is_safe_romfs_component(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    for (char c : name) {
        if (c == '/' || c == '\\' || c == ':' || c == '\0') return false;
    }
    return true;
}

void walk_romfs_tables(const std::vector<uint8_t>& dirs, const std::vector<uint8_t>& files,
                       uint32_t dir_off, const std::string& prefix, uint64_t data_off,
                       std::vector<RomfsFileMeta>& out, int depth = 0) {
    if (depth > 64 || dir_off == 0xFFFFFFFFu || size_t(dir_off) + 0x18 > dirs.size()) return;
    const uint32_t child_dir = rd32(dirs.data() + dir_off + 8);
    const uint32_t child_file = rd32(dirs.data() + dir_off + 12);
    const uint32_t nlen = rd32(dirs.data() + dir_off + 20);
    if (size_t(dir_off) + 0x18 + nlen > dirs.size()) return;
    std::string cur = prefix;
    if (nlen > 0) {
        const std::string dname(reinterpret_cast<const char*>(dirs.data() + dir_off + 0x18), nlen);
        if (!is_safe_romfs_component(dname)) return;
        cur = cur.empty() ? dname : (cur + "/" + dname);
    }
    uint32_t fo = child_file;
    size_t guard = 0;
    while (fo != 0xFFFFFFFFu && size_t(fo) + 0x20 <= files.size() && guard++ < 500000) {
        const uint32_t next_file = rd32(files.data() + fo + 4);
        const uint64_t foff = rd64(files.data() + fo + 8);
        const uint64_t fsz = rd64(files.data() + fo + 16);
        const uint32_t fnlen = rd32(files.data() + fo + 28);
        if (size_t(fo) + 0x20 + fnlen <= files.size() && fnlen > 0) {
            const std::string fname(reinterpret_cast<const char*>(files.data() + fo + 0x20), fnlen);
            if (is_safe_romfs_component(fname)) {
                out.push_back({cur.empty() ? fname : (cur + "/" + fname), data_off + foff, fsz});
            }
        }
        fo = next_file;
    }
    uint32_t cd = child_dir;
    guard = 0;
    while (cd != 0xFFFFFFFFu && size_t(cd) + 0x18 <= dirs.size() && guard++ < 100000) {
        walk_romfs_tables(dirs, files, cd, cur, data_off, out, depth + 1);
        cd = rd32(dirs.data() + cd + 4);
    }
}

bool list_romfs_from_reader(const std::function<bool(uint64_t, uint8_t*, size_t)>& rd,
                            std::vector<RomfsFileMeta>& out) {
    out.clear();
    uint8_t rhead[0x50]{};
    if (!rd(0, rhead, sizeof(rhead))) return false;
    if (rd64(rhead) != 0x50) return false;
    const uint64_t d_off = rd64(rhead + 0x18), d_sz = rd64(rhead + 0x20);
    const uint64_t f_off = rd64(rhead + 0x38), f_sz = rd64(rhead + 0x40);
    const uint64_t data_off = rd64(rhead + 0x48);
    if (d_sz < 0x18 || d_sz > (32u << 20) || f_sz > (64u << 20)) return false;
    std::vector<uint8_t> dirs(static_cast<size_t>(d_sz)), files(static_cast<size_t>(f_sz));
    if (!rd(d_off, dirs.data(), dirs.size())) return false;
    if (!files.empty() && !rd(f_off, files.data(), files.size())) return false;
    walk_romfs_tables(dirs, files, 0, "", data_off, out);
    return true;
}

std::vector<uint64_t> parse_npdm_content_owners(const std::vector<uint8_t>& npdm) {
    std::vector<uint64_t> owners;
    if (npdm.size() < 0x80 || std::memcmp(npdm.data(), "META", 4) != 0) return owners;
    const uint32_t aci_off = rd32(npdm.data() + 0x70);
    const uint32_t aci_sz = rd32(npdm.data() + 0x74);
    if (aci_sz < 0x38 || uint64_t(aci_off) + aci_sz > npdm.size()) return owners;
    const uint8_t* aci = npdm.data() + aci_off;
    if (std::memcmp(aci, "ACI0", 4) != 0) return owners;
    const uint32_t fah_off = rd32(aci + 0x20);
    const uint32_t fah_sz = rd32(aci + 0x24);
    if (fah_sz < 28 || uint64_t(fah_off) + fah_sz > aci_sz) return owners;
    const uint8_t* fah = aci + fah_off;
    const uint32_t co_off = rd32(fah + 12);
    const uint32_t co_sz = rd32(fah + 16);
    if (co_sz < 4 || uint64_t(co_off) + co_sz > fah_sz) return owners;
    const uint32_t cnt = rd32(fah + co_off);
    if (cnt > 64 || 4ull + uint64_t(cnt) * 8ull > co_sz) return owners;
    for (uint32_t i = 0; i < cnt; ++i) {
        owners.push_back(rd64(fah + co_off + 4 + i * 8));
    }
    return owners;
}

std::vector<uint8_t> load_main_scan_blob(const std::filesystem::path& main_path) {
    std::ifstream f(main_path, std::ios::binary);
    if (!f) return {};
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (raw.size() >= 0x100 && std::memcmp(raw.data(), "NSO0", 4) == 0) {
        const uint32_t flags = rd32(raw.data() + 0x0C);
        const uint32_t ro_off = rd32(raw.data() + 0x20), ro_sz = rd32(raw.data() + 0x28), ro_csz = rd32(raw.data() + 0x64);
        const uint32_t da_off = rd32(raw.data() + 0x30), da_sz = rd32(raw.data() + 0x38), da_csz = rd32(raw.data() + 0x68);
        std::vector<uint8_t> blob;
        auto append_seg = [&](uint32_t off, uint32_t csz, uint32_t usz, bool comp) {
            if (usz == 0 || usz > (128u << 20)) return;
            const uint32_t src_sz = comp ? csz : usz;
            if (uint64_t(off) + src_sz > raw.size()) return;
            const size_t base = blob.size();
            blob.resize(base + usz);
            if (comp) {
                if (nx2_lz4_decompress_safe(raw.data() + off, src_sz, blob.data() + base, usz) != 0) {
                    blob.resize(base);
                }
            } else {
                std::memcpy(blob.data() + base, raw.data() + off, usz);
            }
        };
        append_seg(ro_off, ro_csz, ro_sz, (flags & 2u) != 0);
        append_seg(da_off, da_csz, da_sz, (flags & 4u) != 0);
        if (!blob.empty()) return blob;
    }
    return raw;
}

bool blob_contains_ascii(const std::vector<uint8_t>& blob, const std::string& needle) {
    if (needle.empty() || blob.size() < needle.size()) return false;
    const auto it = std::search(blob.begin(), blob.end(), needle.begin(), needle.end());
    return it != blob.end();
}

bool blob_contains_delimited_path(const std::vector<uint8_t>& blob, const std::string& rel) {
    if (rel.size() < 5 || blob.size() < rel.size()) return false;
    auto it = blob.begin();
    while (it != blob.end()) {
        it = std::search(it, blob.end(), rel.begin(), rel.end());
        if (it == blob.end()) return false;
        const bool ok_before = (it == blob.begin()) || (*(it - 1) == 0) || (*(it - 1) == '/') || (*(it - 1) == ':');
        const auto after = it + static_cast<std::ptrdiff_t>(rel.size());
        const bool ok_after = (after == blob.end()) || (*after == 0) || (*after == ' ') || (*after == '\r') || (*after == '\n');
        if (ok_before && ok_after) return true;
        ++it;
    }
    return false;
}

std::set<std::string> extract_external_mount_refs(const std::vector<uint8_t>& blob) {
    static const std::set<std::string> kIgnoredSchemes = {
        "rom", "save", "host", "host0", "file", "http", "https", "ftp", "sdmc"
    };
    std::set<std::string> refs;
    auto is_mount_ch = [](uint8_t c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    };
    auto is_path_ch = [](uint8_t c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-' || c == '.' || c == '/' || c == ' ';
    };
    for (size_t i = 1; i + 2 < blob.size(); ++i) {
        if (blob[i] != ':' || blob[i + 1] != '/') continue;
        // Skip "://" URLs
        if (i + 2 < blob.size() && blob[i + 2] == '/') continue;
        size_t ms = i;
        while (ms > 0 && is_mount_ch(blob[ms - 1]) && (i - ms) < 32) --ms;
        if (ms == i) continue;
        const std::string scheme = lower_ascii(std::string(reinterpret_cast<const char*>(blob.data() + ms), i - ms));
        if (kIgnoredSchemes.count(scheme)) continue;
        size_t pe = i + 2;
        while (pe < blob.size() && is_path_ch(blob[pe]) && (pe - (i + 2)) < 256) ++pe;
        std::string target(reinterpret_cast<const char*>(blob.data() + i + 2), pe - (i + 2));
        while (!target.empty() && (target.front() == '/' || target.front() == ' ')) target.erase(target.begin());
        while (!target.empty() && (target.back() == '/' || target.back() == ' ')) target.pop_back();
        if (!target.empty()) refs.insert(target);
    }
    return refs;
}

} // namespace

bool extract_sw1_shared_romfs_overlay(const Input& input, const KeySet& keys,
                                      const std::vector<Sw1ProgramEntry>& all_programs,
                                      const std::string& target_nca_name,
                                      const std::filesystem::path& out_dir,
                                      SharedOverlayResult& out,
                                      const Sw1Progress& progress,
                                      std::string& error) {
    namespace fs = std::filesystem;
    out = {};
    if (all_programs.size() <= 1) return true;

    // 1) Read ContentOwnerIds from the extracted sub-program's exefs/main.npdm
    std::vector<uint64_t> owner_ids;
    {
        std::ifstream nf(out_dir / "exefs" / "main.npdm", std::ios::binary);
        if (!nf) return true;
        std::vector<uint8_t> npdm((std::istreambuf_iterator<char>(nf)), std::istreambuf_iterator<char>());
        owner_ids = parse_npdm_content_owners(npdm);
    }
    if (owner_ids.empty()) return true;

    // Find sibling programs matching any ContentOwnerId
    std::vector<const Sw1ProgramEntry*> owner_progs;
    for (uint64_t oid : owner_ids) {
        for (const auto& pe : all_programs) {
            if (pe.nca_name == target_nca_name) continue;
            if (pe.raw_title_id == oid || pe.title_id == oid) {
                if (std::find(owner_progs.begin(), owner_progs.end(), &pe) == owner_progs.end()) {
                    owner_progs.push_back(&pe);
                }
            }
        }
    }
    if (owner_progs.empty()) return true;

    // 2) Scan exefs/main for external mount references (e.g. rom0:/SharedMenu) and MountRom(idx)
    const auto scan_blob = load_main_scan_blob(out_dir / "exefs" / "main");
    const auto mount_refs = extract_external_mount_refs(scan_blob);
    const bool has_mount_rom_idx = blob_contains_ascii(scan_blob, "_ZN2nn2fs8MountRomEPKciPvm");

    // 3) Collect paths already present in the sub-program's RomFS (romfs.bin and/or romfs/)
    std::set<std::string> existing_paths;
    std::error_code ec;
    const fs::path target_romfs_bin = out_dir / "romfs.bin";
    if (fs::exists(target_romfs_bin, ec)) {
        try {
            Input rf_in(target_romfs_bin);
            std::vector<RomfsFileMeta> existing;
            auto rf_rd = [&](uint64_t pos, uint8_t* dst, size_t n) -> bool {
                if (pos > rf_in.size() || n > rf_in.size() - pos) return false;
                auto v = rf_in.read(pos, n);
                if (v.size() != n) return false;
                std::memcpy(dst, v.data(), n);
                return true;
            };
            if (list_romfs_from_reader(rf_rd, existing)) {
                for (const auto& m : existing) existing_paths.insert(m.rel_path);
            }
        } catch (...) {
        }
    }
    const fs::path target_romfs_dir = out_dir / "romfs";
    if (!fs::exists(target_romfs_bin, ec) && fs::is_directory(target_romfs_dir, ec)) {
        for (auto it = fs::recursive_directory_iterator(target_romfs_dir, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_regular_file(ec)) {
                auto rel = fs::relative(it->path(), target_romfs_dir, ec);
                if (!ec) existing_paths.insert(rel.generic_u8string());
            }
        }
    }

    // 4) Parse container entries & tickets once
    std::vector<Entry> entries;
    if (!parse_container_entries(input, entries, error)) return false;
    std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> tickets;
    collect_tickets(input, entries, tickets);
    CachedReader reader(input);
    std::vector<uint8_t> tmp_ctr(65536);

    for (const Sw1ProgramEntry* op : owner_progs) {
        if (op->is_ncz) continue; // streaming NCZ owner lookup skipped safely
        const Entry* owner_ent = nullptr;
        for (const auto& e : entries) {
            if (e.name == op->nca_name) { owner_ent = &e; break; }
        }
        if (!owner_ent || owner_ent->size < 0xC00) continue;

        uint8_t hdr[0xC00]{};
        reader.read(owner_ent->offset, hdr, sizeof(hdr));
        aes128_xts_decrypt(keys.header_key.data(), 0, hdr, sizeof(hdr));
        if (std::memcmp(hdr + 0x200, "NCA3", 4) != 0 && std::memcmp(hdr + 0x200, "NCA2", 4) != 0) continue;
        uint8_t body_key[16]{};
        if (!derive_nca_body_key(hdr, keys, tickets, body_key)) continue;

        int romfs_sec = -1;
        uint64_t romfs_off = 0, romfs_sz = 0;
        bool romfs_enc = true;
        for (int s = 0; s < 4; ++s) {
            const uint32_t s_start = rd32(hdr + 0x240 + s * 0x10);
            const uint32_t s_end = rd32(hdr + 0x244 + s * 0x10);
            if (s_end <= s_start) continue;
            const uint8_t* fsh = hdr + 0x400 + s * 0x200;
            if (fsh[2] == 0) { // RomFS
                const uint64_t sec_off = uint64_t(s_start) * 0x200;
                const uint64_t sec_sz = uint64_t(s_end - s_start) * 0x200;
                const uint64_t lv_off = rd64(fsh + 0x08 + 0x10 + 5 * 0x18);
                const uint64_t lv_sz = rd64(fsh + 0x08 + 0x10 + 5 * 0x18 + 8);
                if (lv_off + lv_sz <= sec_sz && lv_sz >= 0x50) {
                    romfs_sec = s;
                    romfs_off = sec_off + lv_off;
                    romfs_sz = lv_sz;
                    romfs_enc = (fsh[4] != 1);
                    break;
                }
            }
        }
        if (romfs_sec < 0) continue;

        const uint8_t* fsh = hdr + 0x400 + romfs_sec * 0x200;
        const uint8_t* ctr = fsh + 0x140;
        auto read_level = [&](uint64_t pos, uint8_t* dst, size_t n) -> bool {
            if (pos > romfs_sz || n > romfs_sz - pos) return false;
            read_ctr_cached(reader, owner_ent->offset, romfs_off + pos, body_key, ctr, dst, n, tmp_ctr, romfs_enc);
            return true;
        };

        CompressionLayer clayer;
        CompressionLayer::RangeCache rcache;
        const bool is_comp = CompressionLayer::present(fsh);
        if (is_comp) {
            if (!clayer.load(read_level, fsh, error)) return false;
        }
        auto read_virt = [&](uint64_t pos, uint8_t* dst, size_t n) -> bool {
            if (is_comp) return clayer.read_range(read_level, romfs_sz, pos, dst, n, rcache, error);
            return read_level(pos, dst, n);
        };

        std::vector<RomfsFileMeta> owner_files;
        if (!list_romfs_from_reader(read_virt, owner_files)) continue;

        // 5) Select non-conflicting files from owner_files using 3-tier generic matching
        std::vector<RomfsFileMeta> candidates;
        for (const auto& f : owner_files) {
            if (existing_paths.count(f.rel_path)) continue;
            if (!g_host_large_file_support && f.size >= PartedFile::kFat32PartSize) continue;
            candidates.push_back(f);
        }
        if (candidates.empty()) continue;

        std::vector<RomfsFileMeta> selected;
        // Tier 1: explicit <mount>:/<target> references in exefs/main (exact path, stem, or directory prefix)
        if (!mount_refs.empty()) {
            for (const auto& f : candidates) {
                const size_t slash = f.rel_path.rfind('/');
                const std::string dir = (slash == std::string::npos) ? std::string{} : f.rel_path.substr(0, slash);
                const std::string base = (slash == std::string::npos) ? f.rel_path : f.rel_path.substr(slash + 1);
                const size_t dot = base.rfind('.');
                const std::string stem = (dot == std::string::npos) ? base : base.substr(0, dot);
                const std::string stem_path = dir.empty() ? stem : (dir + "/" + stem);
                bool hit = false;
                for (const auto& ref : mount_refs) {
                    if (f.rel_path == ref || stem_path == ref ||
                        (f.rel_path.size() > ref.size() + 1 && f.rel_path.compare(0, ref.size(), ref) == 0 && f.rel_path[ref.size()] == '/')) {
                        hit = true;
                        break;
                    }
                }
                if (hit) selected.push_back(f);
            }
        }
        // Tier 2: full relative paths found delimited inside exefs/main
        if (selected.empty() && !scan_blob.empty()) {
            for (const auto& f : candidates) {
                if (blob_contains_delimited_path(scan_blob, f.rel_path)) {
                    selected.push_back(f);
                }
            }
        }
        // Tier 3: small owner RomFS fallback (<= 512 MiB) when main imports MountRom(name, programIndex, ...)
        if (selected.empty() && has_mount_rom_idx) {
            uint64_t total_cand = 0;
            for (const auto& f : candidates) total_cand += f.size;
            if (total_cand <= (512ull << 20)) {
                selected = candidates;
            }
        }
        if (selected.empty()) continue;

        // 6) Stream selected files into out_dir/romfs/<rel_path>
        uint64_t sel_total = 0;
        for (const auto& f : selected) sel_total += f.size;
        uint64_t sel_done = 0;
        std::vector<uint8_t> copy_buf(4u << 20);
        const fs::path overlay_root = out_dir / "romfs";
        fs::create_directories(overlay_root, ec);

        for (const auto& f : selected) {
            const fs::path dst = overlay_root / fs::u8path(f.rel_path);
            fs::create_directories(dst.parent_path(), ec);
            if (fs::is_regular_file(dst, ec) && fs::file_size(dst, ec) == f.size) {
                sel_done += f.size;
                out.files_extracted++;
                out.bytes_extracted += f.size;
                existing_paths.insert(f.rel_path);
                if (progress && sel_total > 0) {
                    progress("Extracting shared Program 0 overlay (" + f.rel_path + ")", double(sel_done) / double(sel_total));
                }
                continue;
            }
            std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                error = "Failed to create shared overlay file: " + f.rel_path;
                return false;
            }
            uint64_t rem = f.size;
            uint64_t cur = f.data_offset;
            uint64_t last_rep = sel_done;
            while (rem > 0) {
                const size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, copy_buf.size()));
                if (!read_virt(cur, copy_buf.data(), chunk)) {
                    ofs.close();
                    fs::remove(dst, ec);
                    return false;
                }
                ofs.write(reinterpret_cast<const char*>(copy_buf.data()), std::streamsize(chunk));
                if (!ofs) {
                    ofs.close();
                    fs::remove(dst, ec);
                    error = "Failed to write shared overlay file: " + f.rel_path;
                    return false;
                }
                cur += chunk;
                rem -= chunk;
                sel_done += chunk;
                out.bytes_extracted += chunk;
                if (progress && sel_total > 0 && (sel_done - last_rep >= (8u << 20) || rem == 0)) {
                    last_rep = sel_done;
                    progress("Extracting shared Program 0 overlay (" + f.rel_path + ")", double(sel_done) / double(sel_total));
                }
            }
            ofs.close();
            if (!ofs) {
                fs::remove(dst, ec);
                error = "Failed to close shared overlay file: " + f.rel_path;
                return false;
            }
            out.files_extracted++;
            existing_paths.insert(f.rel_path);
        }
        out.owner_programs.push_back(op->nca_name);
    }

    return true;
}

bool read_sw1_program_npdm(const Input& input, const KeySet& keys, std::vector<uint8_t>& out_npdm,
                           bool& out_has_sparse, std::string& error) {
    out_npdm.clear();
    out_has_sparse = false;
    if (!keys.has_header_key) {
        error = tr("Chave header_key ausente em prod.keys",
                   "Missing header_key in prod.keys",
                   "Falta header_key en prod.keys");
        return false;
    }

    std::vector<Entry> entries;
    if (!parse_container_entries(input, entries, error)) return false;

    std::map<std::array<uint8_t, 16>, std::array<uint8_t, 16>> tickets;
    collect_tickets(input, entries, tickets);

    auto hdr_is_bktr = [](const uint8_t h[0xC00]) {
        for (int i = 0; i < 4; ++i) {
            if (!rd32(h + 0x244 + i * 0x10)) continue;
            if (BktrPatch::is_bktr(h + 0x400 + i * 0x200)) return true;
        }
        return false;
    };

    Entry prog_entry{};
    uint8_t prog_hdr[0xC00]{};
    bool has_prog = false, prog_is_ncz = false;
    for (const auto& e : entries) {
        const std::string low = lower_ascii(e.name);
        const bool is_nca = low.size() > 4 && low.substr(low.size() - 4) == ".nca";
        const bool is_ncz = low.size() > 4 && low.substr(low.size() - 4) == ".ncz";
        if ((!is_nca && !is_ncz) || e.size < 0xC00) continue;
        auto hdr = input.read(e.offset, 0xC00);
        aes128_xts_decrypt(keys.header_key.data(), 0, hdr.data(), hdr.size());
        if (std::memcmp(hdr.data() + 0x200, "NCA3", 4) != 0 && std::memcmp(hdr.data() + 0x200, "NCA2", 4) != 0) continue;
        if (hdr[0x205] != 0) continue; // Program NCA only
        if (hdr_is_bktr(hdr.data())) continue;
        if (!has_prog || e.size > prog_entry.size) {
            prog_entry = e;
            std::memcpy(prog_hdr, hdr.data(), 0xC00);
            has_prog = true;
            prog_is_ncz = is_ncz;
        }
    }
    if (!has_prog) {
        error = tr("NCA/NCZ de programa não encontrado",
                   "Program NCA/NCZ not found",
                   "NCA/NCZ de programa no encontrado");
        return false;
    }

    int exefs_sec = -1;
    uint64_t exefs_off = 0, exefs_size = 0;
    bool exefs_enc = true;
    for (int i = 0; i < 4; ++i) {
        const uint32_t mstart = rd32(prog_hdr + 0x240 + i * 0x10);
        const uint32_t mend = rd32(prog_hdr + 0x244 + i * 0x10);
        if (mend <= mstart) continue;
        const uint8_t* fsh = prog_hdr + 0x400 + i * 0x200;
        // Match nx2-flow-sw1 nsp.c sparse check (fs_header[0x148..0x177] non-zero).
        for (int k = 0x148; k < 0x178; ++k) {
            if (fsh[k] != 0) {
                out_has_sparse = true;
                break;
            }
        }
        if (fsh[2] == 1 && exefs_sec < 0) {
            const uint64_t sec_base = uint64_t(mstart) * 0x200;
            exefs_sec = i;
            exefs_off = sec_base + rd64(fsh + 0x40);
            exefs_size = rd64(fsh + 0x48);
            exefs_enc = (fsh[4] != 1);
        }
    }
    if (exefs_sec < 0 || exefs_size < 0x10) {
        error = tr("Seção ExeFS não encontrada no NCA do jogo",
                   "ExeFS section not found in game NCA",
                   "Sección ExeFS no encontrada en el NCA del juego");
        return false;
    }

    auto extract_npdm_from_pfs0 = [&](const std::function<bool(uint64_t, uint8_t*, size_t)>& rd) -> bool {
        uint8_t ph[0x10]{};
        if (!rd(0, ph, sizeof(ph)) || std::memcmp(ph, "PFS0", 4) != 0) {
            error = "Invalid ExeFS PFS0 header";
            return false;
        }
        const uint32_t count = rd32(ph + 4);
        const uint32_t str_size = rd32(ph + 8);
        if (count == 0 || count > 256 || str_size > (1u << 20)) {
            error = "Invalid ExeFS PFS0 table";
            return false;
        }
        const uint64_t table_sz = uint64_t(count) * 0x18;
        const uint64_t data_base = 0x10 + table_sz + str_size;
        if (data_base > exefs_size) {
            error = "Truncated ExeFS PFS0";
            return false;
        }
        std::vector<uint8_t> table(static_cast<size_t>(table_sz + str_size));
        if (!rd(0x10, table.data(), table.size())) {
            error = "Failed reading ExeFS PFS0 table";
            return false;
        }
        const uint8_t* strings = table.data() + table_sz;
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* e = table.data() + size_t(i) * 0x18;
            const uint64_t foff = rd64(e);
            const uint64_t fsz = rd64(e + 8);
            const uint32_t noff = rd32(e + 16);
            if (noff >= str_size) continue;
            size_t len = 0;
            while (noff + len < str_size && strings[noff + len] != 0) ++len;
            const std::string name(reinterpret_cast<const char*>(strings + noff), len);
            if (lower_ascii(name) == "main.npdm" && fsz >= 0x80 && fsz <= (1u << 20) && data_base + foff + fsz <= exefs_size) {
                out_npdm.resize(static_cast<size_t>(fsz));
                if (!rd(data_base + foff, out_npdm.data(), out_npdm.size())) {
                    out_npdm.clear();
                    error = "Failed reading main.npdm";
                    return false;
                }
                return true;
            }
        }
        error = "main.npdm not found in ExeFS";
        return false;
    };

    if (prog_is_ncz) {
        if (exefs_size > (256u << 20)) {
            error = "ExeFS too large for NCZ inspection";
            return false;
        }
        CachedReader reader(input);
        std::vector<uint8_t> exefs_buf;
        uint64_t done = 0, last_rep = 0;
        if (!decompress_ncz_ranges(reader, prog_entry, exefs_off, exefs_size, &exefs_buf, nullptr,
                                   0, 0, nullptr, done, exefs_size, last_rep, nullptr, "", error)) {
            return false;
        }
        return extract_npdm_from_pfs0([&](uint64_t pos, uint8_t* dst, size_t n) -> bool {
            if (pos > exefs_buf.size() || n > exefs_buf.size() - pos) return false;
            std::memcpy(dst, exefs_buf.data() + pos, n);
            return true;
        });
    }

    uint8_t body_key[16]{};
    if (exefs_enc && !derive_nca_body_key(prog_hdr, keys, tickets, body_key)) {
        error = tr("Chave do NCA ausente em prod.keys (titlekek/key_area_key_application)",
                   "NCA key missing from prod.keys (titlekek/key_area_key_application)",
                   "Falta la clave del NCA en prod.keys (titlekek/key_area_key_application)");
        return false;
    }
    const uint8_t* upper_ctr = prog_hdr + 0x400 + exefs_sec * 0x200 + 0x140;
    return extract_npdm_from_pfs0([&](uint64_t pos, uint8_t* dst, size_t n) -> bool {
        if (pos > exefs_size || n > exefs_size - pos) return false;
        if (exefs_enc) {
            read_ctr_range(input, prog_entry.offset, exefs_off + pos, body_key, upper_ctr, dst, n);
        } else {
            input.read(prog_entry.offset + exefs_off + pos, dst, n);
        }
        return true;
    });
}

bool decompress_nsz_to_nsp(const Input& input, const std::filesystem::path& out_path, uint64_t part_size,
                           uint64_t& out_bytes, const Sw1Progress& progress, std::string& error) {
    out_bytes = 0;
    std::vector<Entry> entries;
    if (!read_pfs0(input, 0, input.size(), entries)) {
        error = tr("Apenas arquivos .nsz (PFS0) podem ser descomprimidos para .nsp",
                   "Only PFS0 .nsz containers can be decompressed to .nsp",
                   "Solo los contenedores .nsz (PFS0) pueden descomprimirse a .nsp");
        return false;
    }

    struct NczSec {
        uint64_t offset{};
        uint64_t size{};
        uint64_t crypto_type{};
        uint8_t rk[176]{};
        uint8_t counter[16]{};
    };
    struct OutItem {
        Entry src;
        std::string out_name;
        uint64_t out_size{};
        bool is_ncz{};
        std::vector<NczSec> sections;
        bool has_nczblock{};
        uint64_t ncz_block_size{};
        uint64_t ncz_decomp_size{};
        std::vector<uint32_t> ncz_block_sizes;
        uint64_t zpos{};
    };

    CachedReader reader(input);
    std::vector<OutItem> items;
    items.reserve(entries.size());
    uint64_t total_payload = 0;

    for (const auto& e : entries) {
        OutItem it;
        it.src = e;
        const std::string low = lower_ascii(e.name);
        const bool is_ncz = low.size() > 4 && low.substr(low.size() - 4) == ".ncz";
        if (!is_ncz) {
            it.out_name = e.name;
            it.out_size = e.size;
            it.is_ncz = false;
            total_payload += it.out_size;
            items.push_back(std::move(it));
            continue;
        }

        if (e.size < 0x4010) {
            error = tr("Arquivo NCZ truncado", "Truncated NCZ file", "Archivo NCZ truncado");
            return false;
        }
        uint8_t sect_hdr[0x10]{};
        reader.read(e.offset + 0x4000, sect_hdr, sizeof(sect_hdr));
        if (std::memcmp(sect_hdr, "NCZSECTN", 8) != 0) {
            error = tr("Cabeçalho NCZSECTN inválido", "Invalid NCZSECTN header", "Cabecera NCZSECTN no válida");
            return false;
        }
        const uint64_t sect_count = rd64(sect_hdr + 8);
        if (sect_count == 0 || sect_count > 1024 || 0x4010 + sect_count * 0x40 > e.size) {
            error = tr("Contagem de seções NCZ inválida", "Invalid NCZ section count", "Número de secciones NCZ no válido");
            return false;
        }

        std::vector<uint8_t> raw_secs(static_cast<size_t>(sect_count) * 0x40);
        reader.read(e.offset + 0x4010, raw_secs.data(), raw_secs.size());
        it.sections.resize(static_cast<size_t>(sect_count));
        uint64_t max_end = 0x4000;
        for (size_t i = 0; i < sect_count; ++i) {
            const uint8_t* sp = raw_secs.data() + i * 0x40;
            NczSec& s = it.sections[i];
            s.offset = rd64(sp + 0x00);
            s.size = rd64(sp + 0x08);
            s.crypto_type = rd64(sp + 0x10);
            if (s.offset < 0x4000 || s.size > (UINT64_MAX - s.offset)) {
                error = "Invalid NCZ section bounds";
                return false;
            }
            if (s.crypto_type == 3 || s.crypto_type == 4) {
                key_expand(sp + 0x20, s.rk);
                std::memcpy(s.counter, sp + 0x30, 16);
            } else if (s.crypto_type != 1) {
                error = "Unsupported NCZ crypto type (" + std::to_string(s.crypto_type) + ")";
                return false;
            }
            if (s.offset + s.size > max_end) max_end = s.offset + s.size;
        }
        std::sort(it.sections.begin(), it.sections.end(),
                  [](const NczSec& a, const NczSec& b) { return a.offset < b.offset; });

        uint64_t zpos = 0x4010 + sect_count * 0x40;
        if (zpos + 0x18 <= e.size) {
            uint8_t bhdr[0x18]{};
            reader.read(e.offset + zpos, bhdr, sizeof(bhdr));
            if (std::memcmp(bhdr, "NCZBLOCK", 8) == 0) {
                const uint8_t bexp = bhdr[0x0B];
                const uint32_t nblocks = rd32(bhdr + 0x0C);
                const uint64_t dsz = rd64(bhdr + 0x10);
                if (bexp < 14 || bexp > 26 || nblocks == 0 || zpos + 0x18 + uint64_t(nblocks) * 4 > e.size) {
                    error = tr("Cabeçalho NCZBLOCK inválido", "Invalid NCZBLOCK header", "Cabecera NCZBLOCK no válida");
                    return false;
                }
                it.has_nczblock = true;
                it.ncz_block_size = 1ull << bexp;
                it.ncz_decomp_size = dsz;
                it.ncz_block_sizes.resize(nblocks);
                std::vector<uint8_t> raw_bs(size_t(nblocks) * 4);
                reader.read(e.offset + zpos + 0x18, raw_bs.data(), raw_bs.size());
                for (uint32_t b = 0; b < nblocks; ++b) it.ncz_block_sizes[b] = rd32(raw_bs.data() + size_t(b) * 4);
                zpos += 0x18 + uint64_t(nblocks) * 4;
                if (0x4000 + dsz > max_end) max_end = 0x4000 + dsz;
            }
        }
        if (zpos >= e.size) {
            error = tr("Fluxo Zstd ausente no NCZ", "Missing Zstd stream in NCZ", "Flujo Zstd ausente en el NCZ");
            return false;
        }
        it.zpos = zpos;
        it.is_ncz = true;
        it.out_name = e.name.substr(0, e.name.size() - 4) + ".nca";
        it.out_size = max_end;
        total_payload += it.out_size;
        items.push_back(std::move(it));
    }

    // Build output PFS0 header
    std::string str_table;
    std::vector<uint32_t> name_offs;
    name_offs.reserve(items.size());
    for (const auto& it : items) {
        name_offs.push_back(static_cast<uint32_t>(str_table.size()));
        str_table += it.out_name;
        str_table.push_back('\0');
    }
    while ((0x10 + items.size() * 0x18 + str_table.size()) & 0x1F) str_table.push_back('\0');

    const uint64_t hdr_size = 0x10 + uint64_t(items.size()) * 0x18 + str_table.size();
    const uint64_t total_out_size = hdr_size + total_payload;
    std::vector<uint8_t> pfs_hdr(static_cast<size_t>(hdr_size), 0);
    auto wr32 = [&](size_t off, uint32_t v) {
        pfs_hdr[off + 0] = uint8_t(v & 0xFF);
        pfs_hdr[off + 1] = uint8_t((v >> 8) & 0xFF);
        pfs_hdr[off + 2] = uint8_t((v >> 16) & 0xFF);
        pfs_hdr[off + 3] = uint8_t((v >> 24) & 0xFF);
    };
    auto wr64 = [&](size_t off, uint64_t v) {
        wr32(off, uint32_t(v & 0xFFFFFFFFu));
        wr32(off + 4, uint32_t(v >> 32));
    };
    std::memcpy(pfs_hdr.data(), "PFS0", 4);
    wr32(4, static_cast<uint32_t>(items.size()));
    wr32(8, static_cast<uint32_t>(str_table.size()));
    wr32(12, 0);
    uint64_t rel_off = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        const size_t eoff = 0x10 + i * 0x18;
        wr64(eoff + 0, rel_off);
        wr64(eoff + 8, items[i].out_size);
        wr32(eoff + 16, name_offs[i]);
        wr32(eoff + 20, 0);
        rel_off += items[i].out_size;
    }
    std::memcpy(pfs_hdr.data() + 0x10 + items.size() * 0x18, str_table.data(), str_table.size());

    const uint64_t eff_part = (part_size > 0 && total_out_size >= part_size) ? part_size : 0;
    std::error_code ec;
    if (out_path.has_parent_path()) std::filesystem::create_directories(out_path.parent_path(), ec);
    PartedFile out;
    if (!out.open(out_path, eff_part)) {
        error = "Failed to open output NSP: " + out_path.u8string();
        return false;
    }

    auto cleanup = [&]() {
        out.close();
        std::error_code rec;
        std::filesystem::remove_all(out_path, rec);
    };

    if (!out.write(pfs_hdr.data(), pfs_hdr.size())) {
        cleanup();
        error = "Failed writing output NSP header";
        return false;
    }

    uint64_t done_bytes = hdr_size;
    uint64_t last_rep = 0;
    const std::string label = tr("Descomprimindo NSZ → NSP", "Decompressing NSZ → NSP", "Descomprimiendo NSZ → NSP");
    auto report = [&](bool force_rep) {
        if (!progress || total_out_size == 0) return;
        if (force_rep || done_bytes - last_rep >= (4u << 20) || done_bytes >= total_out_size) {
            last_rep = done_bytes;
            progress(label, std::min(1.0, double(done_bytes) / double(total_out_size)));
        }
    };
    report(true);

    // Arbitrary-offset AES-128-CTR re-encryption for an NCZ section.
    auto encrypt_section_range = [](const NczSec& sec, uint64_t nca_off, uint8_t* buf, size_t len) {
        size_t pos = 0;
        while (pos < len) {
            const uint64_t cur = nca_off + pos;
            const uint64_t aligned = cur & ~15ull;
            const size_t skip = static_cast<size_t>(cur - aligned);
            uint8_t ctr[16];
            std::memcpy(ctr, sec.counter, 8);
            const uint64_t blk = aligned >> 4;
            for (int i = 0; i < 8; ++i) ctr[8 + i] = uint8_t(blk >> (56 - i * 8));
            if (skip != 0) {
                uint8_t ks[16];
                aes128_ecb_encrypt_rk(sec.rk, ctr, ks);
                const size_t take = std::min<size_t>(16 - skip, len - pos);
                for (size_t i = 0; i < take; ++i) buf[pos + i] ^= ks[skip + i];
                pos += take;
            } else {
                // Fast block-aligned CTR loop
                while (pos < len) {
                    uint8_t ks[16];
                    aes128_ecb_encrypt_rk(sec.rk, ctr, ks);
                    const size_t take = std::min<size_t>(16, len - pos);
                    for (size_t i = 0; i < take; ++i) buf[pos + i] ^= ks[i];
                    pos += take;
                    for (int i = 15; i >= 0; --i) {
                        if (++ctr[i] != 0) break;
                    }
                }
            }
        }
    };

    std::vector<uint8_t> copy_buf(2u << 20);
    for (const auto& it : items) {
        if (!it.is_ncz) {
            uint64_t rem = it.src.size;
            uint64_t pos = it.src.offset;
            while (rem > 0) {
                const size_t take = static_cast<size_t>(std::min<uint64_t>(rem, copy_buf.size()));
                reader.read(pos, copy_buf.data(), take);
                if (!out.write(copy_buf.data(), take)) {
                    cleanup();
                    error = "Failed writing NSP entry: " + it.out_name;
                    return false;
                }
                pos += take;
                rem -= take;
                done_bytes += take;
                report(false);
            }
            continue;
        }

        // 1) Copy verbatim 0x4000-byte encrypted NCA header
        std::vector<uint8_t> nca_hdr(0x4000);
        reader.read(it.src.offset, nca_hdr.data(), nca_hdr.size());
        if (!out.write(nca_hdr.data(), nca_hdr.size())) {
            cleanup();
            error = "Failed writing NCA header: " + it.out_name;
            return false;
        }
        done_bytes += 0x4000;

        // 2) Stream Zstd payload, re-encrypting encrypted sections in place
        uint64_t virt = 0x4000;
        size_t sec_hint = 0;
        bool ok = true;
        auto emit_chunk = [&](uint8_t* ptr, size_t len) {
            if (len == 0 || !ok) return;
            if (virt + len > it.out_size) {
                error = "NCZ decompressed stream exceeded declared NCA size";
                ok = false;
                return;
            }
            size_t off = 0;
            while (off < len) {
                const uint64_t cur = virt + off;
                while (sec_hint < it.sections.size() &&
                       it.sections[sec_hint].offset + it.sections[sec_hint].size <= cur) {
                    ++sec_hint;
                }
                if (sec_hint >= it.sections.size()) break;
                const NczSec& s = it.sections[sec_hint];
                if (cur < s.offset) {
                    const size_t skip_gap = static_cast<size_t>(std::min<uint64_t>(s.offset - cur, len - off));
                    off += skip_gap;
                    continue;
                }
                const size_t take = static_cast<size_t>(
                    std::min<uint64_t>(s.offset + s.size - cur, len - off));
                if (s.crypto_type == 3 || s.crypto_type == 4) {
                    encrypt_section_range(s, cur, ptr + off, take);
                }
                off += take;
            }
            if (!out.write(ptr, len)) {
                error = "Failed writing decompressed NCA payload: " + it.out_name;
                ok = false;
                return;
            }
            virt += len;
            done_bytes += len;
            report(false);
        };

        if (it.has_nczblock) {
            uint64_t zpos = it.zpos;
            std::vector<uint8_t> bin, bout(static_cast<size_t>(it.ncz_block_size));
            for (size_t b = 0; b < it.ncz_block_sizes.size() && ok; ++b) {
                const uint64_t rem = it.ncz_decomp_size > uint64_t(b) * it.ncz_block_size
                                         ? it.ncz_decomp_size - uint64_t(b) * it.ncz_block_size
                                         : 0;
                const size_t expected_out = static_cast<size_t>(std::min<uint64_t>(it.ncz_block_size, rem));
                const size_t in_sz = it.ncz_block_sizes[b];
                if (expected_out == 0 || in_sz == 0 || zpos + in_sz > it.src.size) {
                    error = tr("Bloco NCZBLOCK truncado", "Truncated NCZBLOCK block", "Bloque NCZBLOCK truncado");
                    ok = false;
                    break;
                }
                if (bin.size() < in_sz) bin.resize(in_sz);
                reader.read(it.src.offset + zpos, bin.data(), in_sz);
                zpos += in_sz;
                const bool is_zstd = (in_sz >= 4 && rd32(bin.data()) == 0xFD2FB528u);
                if (in_sz == expected_out && !is_zstd) {
                    emit_chunk(bin.data(), expected_out);
                } else {
                    const size_t rc = ZSTD_decompress(bout.data(), expected_out, bin.data(), in_sz);
                    if (ZSTD_isError(rc) || rc != expected_out) {
                        error = "Zstd error in NCZ block #" + std::to_string(b);
                        ok = false;
                        break;
                    }
                    emit_chunk(bout.data(), expected_out);
                }
            }
        } else {
            uint64_t zpos = it.zpos;
            ZSTD_DStream* zds = ZSTD_createDStream();
            ZSTD_initDStream(zds);
            std::vector<uint8_t> zin_buf(1u << 20), zout_buf(2u << 20);
            while (zpos < it.src.size && ok) {
                const size_t take = static_cast<size_t>(std::min<uint64_t>(zin_buf.size(), it.src.size - zpos));
                reader.read(it.src.offset + zpos, zin_buf.data(), take);
                zpos += take;
                ZSTD_inBuffer zin{zin_buf.data(), take, 0};
                while (zin.pos < zin.size && ok) {
                    ZSTD_outBuffer zout{zout_buf.data(), zout_buf.size(), 0};
                    const size_t rc = ZSTD_decompressStream(zds, &zout, &zin);
                    if (ZSTD_isError(rc)) {
                        error = "Zstd stream error in NCZ";
                        ok = false;
                        break;
                    }
                    if (zout.pos > 0) emit_chunk(zout_buf.data(), zout.pos);
                    if (rc == 0 && zin.pos < zin.size) ZSTD_initDStream(zds);
                }
            }
            ZSTD_freeDStream(zds);
        }

        if (!ok) {
            cleanup();
            return false;
        }
        if (virt != it.out_size) {
            cleanup();
            error = "Truncated NCZ decompressed payload (" + std::to_string(virt) + " / " + std::to_string(it.out_size) + ")";
            return false;
        }
    }

    if (!out.close()) {
        cleanup();
        error = "Failed closing output NSP: " + out_path.u8string();
        return false;
    }
    out_bytes = total_out_size;
    report(true);
    return true;
}
#endif

} // namespace nx2link
