// Streaming block-compressed LZ4 ("LZ4B", NUP v1 codec = 2) decoder and bounded LRU cache.
//
// Binary extent layout (all integers little-endian):
//   [0x00..0x03] magic       = "LZ4B"
//   [0x04..0x07] block_shift = log2(block_size), 12..16 (4 KiB .. 64 KiB; default 16 = 64 KiB)
//   [0x08..0x0B] num_blocks  = ceil(uncompressed_size / (1 << block_shift))
//   [0x0C..0x0F] flags       = 0 (reserved, must be 0)
//   [0x10..    ] offsets[num_blocks + 1] : u64 relative to extent start
//                offsets[0] == 16 + (num_blocks + 1) * 8
//                offsets[num_blocks] == extent_size
//   [blocks    ] block i has compressed length blk_len = offsets[i + 1] - offsets[i]
//                expected raw length raw_len = min(block_size, file_size - (i << block_shift))
//                if blk_len == raw_len: stored uncompressed (raw bytes)
//                if 0 < blk_len < raw_len: standard raw LZ4 block
//
// Thread-safety & Horizon OS game-thread constraints:
//   - Zero heap allocations (malloc/free) and zero libounce mutexes at read time.
//   - All cache buffers live inside a single caller-supplied pool (nx2_lz4b_pool_size() bytes).
//   - Lock hierarchy is strictly: load_lock -> cache_lock (never reversed).
//   - Cache hits only touch cache_lock briefly (pin slot, memcpy outside lock, unpin).
//   - Large aligned multi-block reads batch up to NX2_LZ4B_IO_BYTES (256 KiB) of packed data
//     in a single read_fn call and decompress directly into the caller buffer (zero-copy).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "spinlock.h"

#define NX2_LZ4B_MIN_SHIFT 12u
#define NX2_LZ4B_MAX_SHIFT 16u
#define NX2_LZ4B_MAX_BLOCK (1u << NX2_LZ4B_MAX_SHIFT)  // 64 KiB

#define NX2_LZ4B_BLK_SLOTS 64u        // 64 x 64 KiB = 4 MiB decompressed block cache
#define NX2_LZ4B_IO_BYTES  (256u << 10)  // 256 KiB batch packed-read buffer
#define NX2_LZ4B_TBL_SLOTS 16u        // 16 x 4 KiB = 64 KiB block-offset table page cache
#define NX2_LZ4B_TBL_PAGE  4096u      // 512 u64 offsets per page (covers 32 MiB of file data)
#define NX2_LZ4B_HDR_SLOTS 32u        // 32 cached file headers
#define NX2_LZ4B_ERR_IO    0x2EE202u

typedef uint32_t (*Nx2Lz4bReadFn)(void *ctx, uint64_t at, void *dst, uint64_t size);

static inline uint32_t nx2_lz4b_r32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t nx2_lz4b_r64(const uint8_t *p) {
    return (uint64_t)nx2_lz4b_r32(p) | ((uint64_t)nx2_lz4b_r32(p + 4) << 32);
}

static inline void nx2_lz4b_copy8(uint8_t *dst, const uint8_t *src) {
    uint64_t v;
    memcpy(&v, src, 8);
    memcpy(dst, &v, 8);
}

// Fast bounds-checked raw LZ4 block decompressor (strictly safe against malformed input,
// zero unaligned UB, 8-byte word copies on the hot path).
// Returns 0 if exactly dst_size bytes were produced and all src_size bytes consumed, else -1.
static inline int nx2_lz4_decompress_safe(const uint8_t *src, size_t src_size, uint8_t *dst, size_t dst_size) {
    const uint8_t *ip = src;
    const uint8_t *const iend = src + src_size;
    uint8_t *op = dst;
    uint8_t *const oend = dst + dst_size;

    while (ip < iend) {
        const uint8_t token = *ip++;
        size_t lit = (size_t)(token >> 4);
        size_t off = 0;
        size_t mlen = 0;

        // Hot path: short literal + short match well inside input/output bounds.
        if (lit < 15 && (size_t)(iend - ip) >= 18 && (size_t)(oend - op) >= 40) {
            if (lit) {
                nx2_lz4b_copy8(op, ip);
                if (lit > 8) nx2_lz4b_copy8(op + 8, ip + 8);
                ip += lit;
                op += lit;
            }
            if (ip >= iend) break;

            off = (size_t)ip[0] | ((size_t)ip[1] << 8);
            ip += 2;
            mlen = (size_t)(token & 15u);
            if (mlen < 15 && off >= 8 && off <= (size_t)(op - dst)) {
                mlen += 4;
                const uint8_t *mp = op - off;
                nx2_lz4b_copy8(op, mp);
                nx2_lz4b_copy8(op + 8, mp + 8);
                if (mlen > 16) nx2_lz4b_copy8(op + 16, mp + 16);
                op += mlen;
                continue;
            }
            if (!off || off > (size_t)(op - dst)) return -1;
            if (mlen == 15) {
                uint8_t b;
                do {
                    if (ip >= iend) return -1;
                    b = *ip++;
                    mlen += b;
                    if (mlen > dst_size) return -1;
                } while (b == 255);
            }
            mlen += 4;
            if (mlen > (size_t)(oend - op)) return -1;
            goto copy_match;
        }

        // General path: long literal or near end of buffer.
        if (lit == 15) {
            uint8_t b;
            do {
                if (ip >= iend) return -1;
                b = *ip++;
                lit += b;
                if (lit > dst_size) return -1;
            } while (b == 255);
        }
        if (lit > (size_t)(iend - ip) || lit > (size_t)(oend - op)) return -1;
        if (lit) {
            memcpy(op, ip, lit);
            ip += lit;
            op += lit;
        }
        if (ip >= iend) break;
        if ((size_t)(iend - ip) < 2) return -1;

        off = (size_t)ip[0] | ((size_t)ip[1] << 8);
        ip += 2;
        if (!off || off > (size_t)(op - dst)) return -1;

        mlen = (size_t)(token & 15u);
        if (mlen == 15) {
            uint8_t b;
            do {
                if (ip >= iend) return -1;
                b = *ip++;
                mlen += b;
                if (mlen > dst_size) return -1;
            } while (b == 255);
        }
        mlen += 4;
        if (mlen > (size_t)(oend - op)) return -1;

    copy_match:
        {
            const uint8_t *mp = op - off;
            if (off >= 8) {
                while (mlen >= 8) {
                    nx2_lz4b_copy8(op, mp);
                    op += 8;
                    mp += 8;
                    mlen -= 8;
                }
                while (mlen--) *op++ = *mp++;
            } else if (off == 1) {
                memset(op, mp[0], mlen);
                op += mlen;
            } else if ((off == 2 || off == 4) && mlen >= 16) {
                // Overlapping match with period 2 or 4: build an 8-byte pattern and copy 8 bytes at a time.
                for (size_t k = 0; k < off; k++) op[k] = mp[k];
                for (size_t k = off; k < 8; k++) op[k] = op[k - off];
                uint64_t pat;
                memcpy(&pat, op, 8);
                op += 8;
                mlen -= 8;
                while (mlen >= 8) {
                    memcpy(op, &pat, 8);
                    op += 8;
                    mlen -= 8;
                }
                const uint8_t *tail = op - off;
                while (mlen--) *op++ = *tail++;
            } else {
                // Overlapping match (off in 2..7, short or non-power-of-two period): exact byte loop.
                for (size_t k = 0; k < mlen; k++) op[k] = mp[k];
                op += mlen;
            }
        }
    }

    return (ip == iend && op == oend) ? 0 : -1;
}

typedef struct {
    uint64_t extent_at;
    uint64_t extent_size;
    uint64_t file_size;
    uint64_t age;
    uint32_t block_shift;
    uint32_t num_blocks;
    uint32_t valid;
} Nx2Lz4bHdrSlot;

typedef struct {
    uint64_t extent_at;
    uint64_t page_idx;
    uint64_t age;
    uint32_t valid_entries;  // number of u64 entries valid in this 4 KiB page
    uint32_t valid;
    uint8_t *page;           // NX2_LZ4B_TBL_PAGE bytes
} Nx2Lz4bTblSlot;

typedef struct {
    uint64_t extent_at;
    uint64_t age;
    uint32_t block_idx;
    uint32_t raw_len;
    uint32_t pinned;
    uint32_t valid;
    uint8_t *data;           // NX2_LZ4B_MAX_BLOCK bytes
} Nx2Lz4bBlkSlot;

typedef struct {
    Nx2Lz4bReadFn read_fn;
    void *read_ctx;
    uint32_t load_lock;
    uint32_t cache_lock;
    uint64_t hdr_clock;
    uint64_t tbl_clock;
    uint64_t blk_clock;
    uint8_t *io_buf;         // NX2_LZ4B_IO_BYTES (protected by load_lock)
    uint8_t *dec_buf;        // NX2_LZ4B_MAX_BLOCK (protected by load_lock; swapped into blk slots)
    Nx2Lz4bHdrSlot hdrs[NX2_LZ4B_HDR_SLOTS];
    Nx2Lz4bTblSlot tbls[NX2_LZ4B_TBL_SLOTS];
    Nx2Lz4bBlkSlot blks[NX2_LZ4B_BLK_SLOTS];
    int ready;
} Nx2Lz4bCache;

static inline size_t nx2_lz4b_pool_size(void) {
    return (size_t)NX2_LZ4B_BLK_SLOTS * NX2_LZ4B_MAX_BLOCK +
           (size_t)NX2_LZ4B_MAX_BLOCK +
           (size_t)NX2_LZ4B_IO_BYTES +
           (size_t)NX2_LZ4B_TBL_SLOTS * NX2_LZ4B_TBL_PAGE;
}

static inline void nx2_lz4b_init(Nx2Lz4bCache *c, uint8_t *pool, Nx2Lz4bReadFn read_fn, void *read_ctx) {
    memset(c, 0, sizeof(*c));
    c->read_fn = read_fn;
    c->read_ctx = read_ctx;
    uint8_t *p = pool;
    for (uint32_t k = 0; k < NX2_LZ4B_BLK_SLOTS; k++) {
        c->blks[k].data = p;
        p += NX2_LZ4B_MAX_BLOCK;
    }
    c->dec_buf = p;
    p += NX2_LZ4B_MAX_BLOCK;
    c->io_buf = p;
    p += NX2_LZ4B_IO_BYTES;
    for (uint32_t k = 0; k < NX2_LZ4B_TBL_SLOTS; k++) {
        c->tbls[k].page = p;
        p += NX2_LZ4B_TBL_PAGE;
    }
    c->ready = 1;
}

// Validate a 16-byte LZ4B header against the file's TOC sizes.
static inline int nx2_lz4b_parse_header(const uint8_t hdr[16], uint64_t extent_size, uint64_t file_size,
                                        uint32_t *out_shift, uint32_t *out_blocks) {
    if (extent_size < 24 || memcmp(hdr, "LZ4B", 4) != 0) return -1;
    const uint32_t shift = nx2_lz4b_r32(hdr + 4);
    const uint32_t nblocks = nx2_lz4b_r32(hdr + 8);
    const uint32_t flags = nx2_lz4b_r32(hdr + 12);
    if (flags != 0 || shift < NX2_LZ4B_MIN_SHIFT || shift > NX2_LZ4B_MAX_SHIFT) return -1;
    const uint64_t bsize = 1ull << shift;
    const uint64_t expected_blocks = file_size ? ((file_size - 1) >> shift) + 1 : 0;
    if (expected_blocks == 0 || expected_blocks > 0xFFFFFFFFull || (uint64_t)nblocks != expected_blocks) return -1;
    const uint64_t table_bytes = ((uint64_t)nblocks + 1ull) * 8ull;
    if (table_bytes > extent_size - 16ull) return -1;
    (void)bsize;
    *out_shift = shift;
    *out_blocks = nblocks;
    return 0;
}

// Must be called with load_lock held.
static inline uint32_t nx2_lz4b_get_hdr_locked(Nx2Lz4bCache *c, uint64_t extent_at, uint64_t extent_size,
                                               uint64_t file_size, uint32_t *out_shift, uint32_t *out_blocks) {
    int oldest = 0;
    for (uint32_t k = 0; k < NX2_LZ4B_HDR_SLOTS; k++) {
        if (c->hdrs[k].valid && c->hdrs[k].extent_at == extent_at &&
            c->hdrs[k].extent_size == extent_size && c->hdrs[k].file_size == file_size) {
            c->hdrs[k].age = ++c->hdr_clock;
            *out_shift = c->hdrs[k].block_shift;
            *out_blocks = c->hdrs[k].num_blocks;
            return 0;
        }
        if (!c->hdrs[k].valid) oldest = (int)k;
        else if (c->hdrs[oldest].valid && c->hdrs[k].age < c->hdrs[oldest].age) oldest = (int)k;
    }

    uint8_t hdr[16];
    const uint32_t rc = c->read_fn(c->read_ctx, extent_at, hdr, sizeof(hdr));
    if (rc) return rc;

    uint32_t shift = 0, nblocks = 0;
    if (nx2_lz4b_parse_header(hdr, extent_size, file_size, &shift, &nblocks)) return NX2_LZ4B_ERR_IO;

    Nx2Lz4bHdrSlot *s = &c->hdrs[oldest];
    s->extent_at = extent_at;
    s->extent_size = extent_size;
    s->file_size = file_size;
    s->block_shift = shift;
    s->num_blocks = nblocks;
    s->age = ++c->hdr_clock;
    s->valid = 1;
    *out_shift = shift;
    *out_blocks = nblocks;
    return 0;
}

// Fetch offset table entry `entry_idx` (0 .. num_blocks). Must be called with load_lock held.
static inline uint32_t nx2_lz4b_get_offset_locked(Nx2Lz4bCache *c, uint64_t extent_at, uint64_t extent_size,
                                                  uint32_t num_blocks, uint64_t entry_idx, uint64_t *out_off) {
    const uint64_t total_entries = (uint64_t)num_blocks + 1ull;
    if (entry_idx >= total_entries) return NX2_LZ4B_ERR_IO;

    const uint64_t entries_per_page = NX2_LZ4B_TBL_PAGE / 8u;  // 512
    const uint64_t page_idx = entry_idx / entries_per_page;
    const uint32_t in_page = (uint32_t)(entry_idx % entries_per_page);

    int oldest = 0;
    for (uint32_t k = 0; k < NX2_LZ4B_TBL_SLOTS; k++) {
        if (c->tbls[k].valid && c->tbls[k].extent_at == extent_at && c->tbls[k].page_idx == page_idx) {
            if (in_page >= c->tbls[k].valid_entries) return NX2_LZ4B_ERR_IO;
            c->tbls[k].age = ++c->tbl_clock;
            *out_off = nx2_lz4b_r64(c->tbls[k].page + (size_t)in_page * 8u);
            return 0;
        }
        if (!c->tbls[k].valid) oldest = (int)k;
        else if (c->tbls[oldest].valid && c->tbls[k].age < c->tbls[oldest].age) oldest = (int)k;
    }

    const uint64_t first_entry = page_idx * entries_per_page;
    uint64_t count = total_entries - first_entry;
    if (count > entries_per_page) count = entries_per_page;
    const uint64_t read_off = 16ull + first_entry * 8ull;
    const uint64_t read_bytes = count * 8ull;
    if (read_off + read_bytes > extent_size) return NX2_LZ4B_ERR_IO;

    Nx2Lz4bTblSlot *s = &c->tbls[oldest];
    const uint32_t rc = c->read_fn(c->read_ctx, extent_at + read_off, s->page, read_bytes);
    if (rc) return rc;

    s->extent_at = extent_at;
    s->page_idx = page_idx;
    s->valid_entries = (uint32_t)count;
    s->age = ++c->tbl_clock;
    s->valid = 1;
    *out_off = nx2_lz4b_r64(s->page + (size_t)in_page * 8u);
    return 0;
}

// Streaming random-access read from an LZ4B extent (codec == 2).
static inline uint32_t nx2_lz4b_read(Nx2Lz4bCache *c, uint64_t extent_at, uint64_t extent_size, uint64_t file_size,
                                     uint64_t offset, uint8_t *dst, uint64_t size) {
    if (!size) return 0;
    if (!c || !c->ready || offset > file_size || size > file_size - offset) return NX2_LZ4B_ERR_IO;

    // Resolve block geometry once per read call (usually a fast hit in the 32-entry header cache).
    uint32_t shift = 0, num_blocks = 0;
    nx2_spin_lock(&c->load_lock);
    uint32_t rc = nx2_lz4b_get_hdr_locked(c, extent_at, extent_size, file_size, &shift, &num_blocks);
    nx2_spin_unlock(&c->load_lock);
    if (rc) return rc;

    const uint64_t bsize = 1ull << shift;
    const uint64_t bmask = bsize - 1ull;
    const uint64_t table_end = 16ull + ((uint64_t)num_blocks + 1ull) * 8ull;

    while (size > 0) {
        const uint32_t bidx = (uint32_t)(offset >> shift);
        const uint64_t in_blk = offset & bmask;
        const uint64_t blk_start = (uint64_t)bidx << shift;
        const uint64_t raw_len = (file_size - blk_start < bsize) ? (file_size - blk_start) : bsize;
        const uint64_t take = (size < raw_len - in_blk) ? size : (raw_len - in_blk);

        // 1. Fast path: check decompressed block cache under short cache_lock.
        int hit = -1;
        nx2_spin_lock(&c->cache_lock);
        for (uint32_t k = 0; k < NX2_LZ4B_BLK_SLOTS; k++) {
            if (c->blks[k].valid && c->blks[k].extent_at == extent_at && c->blks[k].block_idx == bidx) {
                c->blks[k].pinned++;
                c->blks[k].age = ++c->blk_clock;
                hit = (int)k;
                break;
            }
        }
        nx2_spin_unlock(&c->cache_lock);

        if (hit >= 0) {
            memcpy(dst, c->blks[hit].data + in_blk, (size_t)take);
            nx2_spin_lock(&c->cache_lock);
            c->blks[hit].pinned--;
            nx2_spin_unlock(&c->cache_lock);
            dst += take;
            offset += take;
            size -= take;
            continue;
        }

        // 2. Cache miss: serialize I/O and decompression under load_lock.
        nx2_spin_lock(&c->load_lock);

        // Double-check block cache in case another thread populated this block while we waited.
        hit = -1;
        nx2_spin_lock(&c->cache_lock);
        for (uint32_t k = 0; k < NX2_LZ4B_BLK_SLOTS; k++) {
            if (c->blks[k].valid && c->blks[k].extent_at == extent_at && c->blks[k].block_idx == bidx) {
                c->blks[k].pinned++;
                c->blks[k].age = ++c->blk_clock;
                hit = (int)k;
                break;
            }
        }
        nx2_spin_unlock(&c->cache_lock);

        if (hit >= 0) {
            nx2_spin_unlock(&c->load_lock);
            memcpy(dst, c->blks[hit].data + in_blk, (size_t)take);
            nx2_spin_lock(&c->cache_lock);
            c->blks[hit].pinned--;
            nx2_spin_unlock(&c->cache_lock);
            dst += take;
            offset += take;
            size -= take;
            continue;
        }

        // 2a. Batch direct-to-caller path when reading one or more whole uncached blocks.
        if (in_blk == 0 && take == raw_len) {
            uint64_t off_arr[17];
            uint32_t raw_arr[16];
            uint32_t run = 0;
            rc = nx2_lz4b_get_offset_locked(c, extent_at, extent_size, num_blocks, bidx, &off_arr[0]);
            if (!rc && (off_arr[0] < table_end || off_arr[0] > extent_size)) rc = NX2_LZ4B_ERR_IO;

            uint64_t run_unpacked = 0;
            while (!rc && run < 16u && (uint64_t)bidx + run < num_blocks) {
                const uint64_t b_start = ((uint64_t)bidx + run) << shift;
                const uint64_t b_raw = (file_size - b_start < bsize) ? (file_size - b_start) : bsize;
                if (size - run_unpacked < b_raw) break;

                uint64_t next_off = 0;
                rc = nx2_lz4b_get_offset_locked(c, extent_at, extent_size, num_blocks, (uint64_t)bidx + run + 1ull, &next_off);
                if (rc) break;
                if (next_off < off_arr[run] || next_off > extent_size) {
                    rc = NX2_LZ4B_ERR_IO;
                    break;
                }
                const uint64_t b_packed = next_off - off_arr[run];
                if (b_packed == 0 || b_packed > b_raw) {
                    rc = NX2_LZ4B_ERR_IO;
                    break;
                }
                if (run > 0 && next_off - off_arr[0] > NX2_LZ4B_IO_BYTES) break;
                off_arr[run + 1] = next_off;
                raw_arr[run] = (uint32_t)b_raw;
                run_unpacked += b_raw;
                run++;
            }

            if (!rc && run > 0) {
                const uint64_t total_packed = off_arr[run] - off_arr[0];
                rc = c->read_fn(c->read_ctx, extent_at + off_arr[0], c->io_buf, total_packed);
                if (!rc) {
                    uint8_t *out_p = dst;
                    for (uint32_t j = 0; j < run; j++) {
                        const uint8_t *src_p = c->io_buf + (off_arr[j] - off_arr[0]);
                        const size_t blk_packed = (size_t)(off_arr[j + 1] - off_arr[j]);
                        const size_t blk_raw = raw_arr[j];
                        if (blk_packed == blk_raw) {
                            memcpy(out_p, src_p, blk_raw);
                        } else if (nx2_lz4_decompress_safe(src_p, blk_packed, out_p, blk_raw) != 0) {
                            rc = NX2_LZ4B_ERR_IO;
                            break;
                        }
                        out_p += blk_raw;
                    }
                }
                nx2_spin_unlock(&c->load_lock);
                if (rc) return rc;
                dst += run_unpacked;
                offset += run_unpacked;
                size -= run_unpacked;
                continue;
            }
            nx2_spin_unlock(&c->load_lock);
            return rc ? rc : NX2_LZ4B_ERR_IO;
        }

        // 2b. Single partial-block miss: read and decompress into dec_buf, then swap into LRU cache.
        uint64_t blk_off = 0, blk_end = 0;
        rc = nx2_lz4b_get_offset_locked(c, extent_at, extent_size, num_blocks, (uint64_t)bidx, &blk_off);
        if (!rc) rc = nx2_lz4b_get_offset_locked(c, extent_at, extent_size, num_blocks, (uint64_t)bidx + 1ull, &blk_end);
        if (!rc) {
            if (blk_off < table_end || blk_end < blk_off || blk_end > extent_size) {
                rc = NX2_LZ4B_ERR_IO;
            } else {
                const uint64_t blk_len = blk_end - blk_off;
                if (blk_len == 0 || blk_len > raw_len) {
                    rc = NX2_LZ4B_ERR_IO;
                } else if (blk_len == raw_len) {
                    rc = c->read_fn(c->read_ctx, extent_at + blk_off, c->dec_buf, raw_len);
                } else {
                    rc = c->read_fn(c->read_ctx, extent_at + blk_off, c->io_buf, blk_len);
                    if (!rc && nx2_lz4_decompress_safe(c->io_buf, (size_t)blk_len, c->dec_buf, (size_t)raw_len) != 0) {
                        rc = NX2_LZ4B_ERR_IO;
                    }
                }
            }
        }

        if (rc) {
            nx2_spin_unlock(&c->load_lock);
            return rc;
        }

        // Insert into LRU cache by swapping data pointer with an unpinned victim (O(1), no 64 KiB copy).
        int victim = -1;
        nx2_spin_lock(&c->cache_lock);
        for (uint32_t k = 0; k < NX2_LZ4B_BLK_SLOTS; k++) {
            if (!c->blks[k].valid) {
                victim = (int)k;
                break;
            }
            if (!c->blks[k].pinned && (victim < 0 || c->blks[k].age < c->blks[victim].age)) {
                victim = (int)k;
            }
        }
        if (victim >= 0) {
            uint8_t *old = c->blks[victim].data;
            c->blks[victim].data = c->dec_buf;
            c->dec_buf = old;
            c->blks[victim].extent_at = extent_at;
            c->blks[victim].block_idx = bidx;
            c->blks[victim].raw_len = (uint32_t)raw_len;
            c->blks[victim].age = ++c->blk_clock;
            c->blks[victim].valid = 1;
            c->blks[victim].pinned = 1;
        }
        nx2_spin_unlock(&c->cache_lock);

        if (victim >= 0) {
            nx2_spin_unlock(&c->load_lock);
            memcpy(dst, c->blks[victim].data + in_blk, (size_t)take);
            nx2_spin_lock(&c->cache_lock);
            c->blks[victim].pinned--;
            nx2_spin_unlock(&c->cache_lock);
        } else {
            // All cache slots momentarily pinned by other threads: copy directly from dec_buf.
            memcpy(dst, c->dec_buf + in_blk, (size_t)take);
            nx2_spin_unlock(&c->load_lock);
        }

        dst += take;
        offset += take;
        size -= take;
    }

    return 0;
}

// Convenience helper for whole-file streaming read of a codec == 2 extent without needing a cache
// (used by module_load, main.npdm, or standalone extractors). Reads block-by-block with a 64 KiB scratch buffer.
static inline uint32_t nx2_lz4b_read_whole(Nx2Lz4bReadFn read_fn, void *read_ctx,
                                           uint64_t extent_at, uint64_t extent_size,
                                           uint8_t *dst, uint64_t file_size,
                                           uint8_t *scratch_64k) {
    if (!file_size) return 0;
    uint8_t hdr[16];
    uint32_t rc = read_fn(read_ctx, extent_at, hdr, sizeof(hdr));
    if (rc) return rc;

    uint32_t shift = 0, num_blocks = 0;
    if (nx2_lz4b_parse_header(hdr, extent_size, file_size, &shift, &num_blocks)) return NX2_LZ4B_ERR_IO;

    const uint64_t bsize = 1ull << shift;
    const uint64_t table_end = 16ull + ((uint64_t)num_blocks + 1ull) * 8ull;
    uint8_t raw_offs[257 * 8];
    uint64_t out_pos = 0;

    for (uint32_t base = 0; base < num_blocks; base += 256u) {
        const uint32_t batch = (num_blocks - base < 256u) ? (num_blocks - base) : 256u;
        rc = read_fn(read_ctx, extent_at + 16ull + (uint64_t)base * 8ull, raw_offs, ((uint64_t)batch + 1ull) * 8ull);
        if (rc) return rc;

        for (uint32_t j = 0; j < batch; j++) {
            const uint64_t blk_off = nx2_lz4b_r64(raw_offs + (size_t)j * 8u);
            const uint64_t blk_end = nx2_lz4b_r64(raw_offs + (size_t)(j + 1u) * 8u);
            const uint64_t raw_len = (file_size - out_pos < bsize) ? (file_size - out_pos) : bsize;
            if (blk_off < table_end || blk_end < blk_off || blk_end > extent_size) return NX2_LZ4B_ERR_IO;
            const uint64_t blk_len = blk_end - blk_off;
            if (blk_len == 0 || blk_len > raw_len) return NX2_LZ4B_ERR_IO;
            if (blk_len == raw_len) {
                rc = read_fn(read_ctx, extent_at + blk_off, dst + out_pos, raw_len);
                if (rc) return rc;
            } else {
                rc = read_fn(read_ctx, extent_at + blk_off, scratch_64k, blk_len);
                if (rc) return rc;
                if (nx2_lz4_decompress_safe(scratch_64k, (size_t)blk_len, dst + out_pos, (size_t)raw_len) != 0) {
                    return NX2_LZ4B_ERR_IO;
                }
            }
            out_pos += raw_len;
        }
    }
    return out_pos == file_size ? 0 : NX2_LZ4B_ERR_IO;
}
