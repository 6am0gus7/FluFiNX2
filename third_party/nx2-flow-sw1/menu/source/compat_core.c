// compat_core.h: the modules found and written. The NSO made is the one tools/mknso.py of compat-dump made from a dump of the same
// memory (header 0x100 bytes, its parts as they are, no compression of its own; the build id the SHA-256 of code + read-only
// data + data), so that nx2-flow's loader reads it as it read those.
#include "compat_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZSTD_STATIC_LINKING_ONLY
#include "zstd.h"

const char *const compat_names[COMPAT_MODULES] = {"nnCompatTrampoline", "nnCompatThin", "nnCompat"};

#define SAY(...) snprintf(why, why_room, __VA_ARGS__)

static u32 r32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static u64 r64(const u8 *p) { u64 v; memcpy(&v, p, 8); return v; }

// The module's name, as the SDK puts it at the start of its read-only data: u32 length at +0x10, the name at +0x14.
static int name_of(const Piece *ro) {
    if (ro->size < 0x100 || (ro->perm & 7) != PERM_R) return -1;
    u32 n = r32(ro->at + 0x10);
    if (n == 0 || n >= 0x80) return -1;
    const char *s = (const char *)ro->at + 0x14;
    while (n && s[n - 1] == 0) n--;
    for (int k = 0; k < COMPAT_MODULES; k++)
        if (strlen(compat_names[k]) == n && !memcmp(s, compat_names[k], n)) return k;
    return -1;
}

// One module made whole from its code piece `p[0]` and the pieces right after it (read-only data, data): 0, or why not.
static int make(const Piece *p, u32 left, Module *m, char *why, size_t why_room) {
    // (all three pieces readable and next to each other: code, read-only data, data; nothing else is ever read)
    if (left < 3) return SAY("its pieces are missing"), -1;
    if ((p[0].perm & 7) != (PERM_R | PERM_X) || (p[1].perm & 7) != PERM_R || (p[2].perm & 7) != (PERM_R | PERM_W))
        return SAY("its pieces aren't code, read-only data and data"), -1;
    if (p[1].addr != p[0].addr + p[0].size || p[2].addr != p[1].addr + p[1].size ||
        p[1].at != p[0].at + p[0].size || p[2].at != p[1].at + p[1].size)
        return SAY("its pieces aren't next to each other"), -1;
    const u8 *img = p[0].at;
    const u64 size = p[0].size + p[1].size + p[2].size;
    m->base = img, m->addr = p[0].addr, m->readable = size;
    m->text_size = p[0].size, m->ro_off = p[0].size, m->ro_size = p[1].size, m->data_off = m->ro_off + m->ro_size;
    // (MOD0: where its dynamic table and its zeros are)
    const u64 mod0 = r32(img + 4);
    if (mod0 + 0x1C > size || memcmp(img + mod0, "MOD0", 4)) return SAY("it has no MOD0"), -1;
    const s64 dyn = (s64)mod0 + (int32_t)r32(img + mod0 + 4);
    const s64 bss_s = (s64)mod0 + (int32_t)r32(img + mod0 + 8), bss_e = (s64)mod0 + (int32_t)r32(img + mod0 + 12);
    if (bss_s < (s64)m->data_off || bss_e < bss_s || (u64)bss_e > size) return SAY("its zeros aren't where they should be"), -1;
    m->data_size = (u64)bss_s - m->data_off, m->bss_size = (u64)(bss_e - bss_s);
    if (dyn < 0 || (u64)dyn + 16 > size) return SAY("its dynamic table is outside it"), -1;
    u64 tag[40] = {0}, seen = 0;
    for (u64 k = (u64)dyn; k + 16 <= size; k += 16) {
        const s64 t = (s64)r64(img + k);
        if (t == 0) break;
        if (t > 0 && t < 40 && !(seen >> t & 1)) tag[t] = r64(img + k + 8), seen |= 1ull << t;
    }
    // (5 strings, 6 symbols, 10 the strings' size, 4 the hash table, 7 and 8 the relocations)
    if (!(seen >> 5 & 1) || !(seen >> 6 & 1) || !(seen >> 10 & 1)) return SAY("its dynamic table has no symbols"), -1;
    const u64 symtab = tag[6], strtab = tag[5];
    if (symtab < m->ro_off || strtab < m->ro_off || symtab >= size || strtab + tag[10] > size)
        return SAY("its symbols are outside it"), -1;
    u64 nsym = strtab > symtab ? (strtab - symtab) / 24 : 0;
    if (seen >> 4 & 1 && tag[4] + 8 <= size) nsym = r32(img + tag[4] + 4);
    m->dynsym_off = symtab - m->ro_off, m->dynsym_size = nsym * 24;
    m->dynstr_off = strtab - m->ro_off, m->dynstr_size = tag[10];
    // (whether it was started: a relative relocation's slot holds its address once applied; as loaded it is zero)
    m->relocated = 0;
    if (seen >> 7 & 1 && seen >> 8 & 1 && tag[7] + tag[8] <= size) {
        for (u64 k = tag[7]; k + 24 <= tag[7] + tag[8]; k += 24) {
            const u64 at = r64(img + k);
            if ((u32)r64(img + k + 8) == 0x403 && at + 8 <= size && r64(img + at)) m->relocated++;
        }
    }
    Sha s;
    sha_begin(&s);
    sha_add(&s, img, (size_t)(m->data_off + m->data_size));
    sha_end(&s, m->build_id);
    return 0;
}

int compat_find(const Piece *p, u32 n, Module out[COMPAT_MODULES], char *why, size_t why_room) {
    memset(out, 0, sizeof(Module) * COMPAT_MODULES);
    if (why_room) why[0] = 0;
    int found = 0;
    for (u32 i = 0; i + 1 < n; i++) {
        if ((p[i].perm & 7) != (PERM_R | PERM_X)) continue;
        const int k = name_of(&p[i + 1]);
        if (k < 0 || out[k].name) continue;
        char said[160];
        if (make(&p[i], n - i, &out[k], said, sizeof said)) {
            if (why_room && !why[0]) snprintf(why, why_room, "%s: %s", compat_names[k], said);
            memset(&out[k], 0, sizeof out[k]);
            continue;
        }
        out[k].name = compat_names[k];
        found++;
    }
    return found;
}

static void header(const Module *m, u8 h[0x100]) {
    memset(h, 0, 0x100);
    memcpy(h, "NSO0", 4);
    const u32 seg[3][3] = {{0x100, 0, (u32)m->text_size},
                           {(u32)(0x100 + m->text_size), (u32)m->ro_off, (u32)m->ro_size},
                           {(u32)(0x100 + m->text_size + m->ro_size), (u32)m->data_off, (u32)m->data_size}};
    for (int k = 0; k < 3; k++) memcpy(h + 0x10 + 0x10 * k, seg[k], 12);
    const u32 bss = (u32)m->bss_size;
    memcpy(h + 0x3C, &bss, 4);
    memcpy(h + 0x40, m->build_id, 32);
    const u32 sizes[3] = {(u32)m->text_size, (u32)m->ro_size, (u32)m->data_size};
    memcpy(h + 0x60, sizes, 12);
    const u32 dyn[6] = {0, 0, (u32)m->dynstr_off, (u32)m->dynstr_size, (u32)m->dynsym_off, (u32)m->dynsym_size};
    memcpy(h + 0x88, dyn, 24);
}

// The file read back through Zstandard's decoder: its NSO's size and SHA-256.
static int read_back(const char *path, u64 *size, u8 sum[32]) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    ZSTD_DCtx *d = ZSTD_createDCtx();
    const size_t in_room = ZSTD_DStreamInSize(), out_room = ZSTD_DStreamOutSize();
    u8 *in = malloc(in_room), *out = malloc(out_room);
    Sha s;
    sha_begin(&s);
    int bad = !d || !in || !out;
    size_t last = 1;
    *size = 0;
    while (!bad) {
        const size_t got = fread(in, 1, in_room, f);
        if (!got) break;
        ZSTD_inBuffer ib = {in, got, 0};
        while (ib.pos < ib.size && !bad) {
            ZSTD_outBuffer ob = {out, out_room, 0};
            last = ZSTD_decompressStream(d, &ob, &ib);
            if (ZSTD_isError(last)) bad = 1;
            sha_add(&s, out, ob.pos), *size += ob.pos;
        }
    }
    sha_end(&s, sum);
    fclose(f), free(in), free(out), ZSTD_freeDCtx(d);
    return bad || last != 0 ? -1 : 0;
}

int compat_write(const Module *m, const char *path, int level, void (*progress)(void *, int), void *arg, char *why, size_t why_room) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return SAY("can't make %s", tmp), -1;
    u8 h[0x100];
    header(m, h);
    const u64 body = m->data_off + m->data_size, total = 0x100 + body;
    ZSTD_CCtx *c = ZSTD_createCCtx();
    const size_t out_room = ZSTD_CStreamOutSize();
    u8 *out = malloc(out_room);
    if (!c || !out) {
        fclose(f), free(out), ZSTD_freeCCtx(c), remove(tmp);
        return SAY("out of memory"), -1;
    }
    ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(c, ZSTD_c_contentSizeFlag, 1);
    ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1);
    ZSTD_CCtx_setPledgedSrcSize(c, total);
    Sha s;
    sha_begin(&s);
    int bad = 0;
    // (the header, then the module's own bytes straight from where they are, a megabyte at a time)
    for (u64 at = 0; at < total && !bad;) {
        const u8 *src;
        u64 n;
        if (at < 0x100) src = h + at, n = 0x100 - at;
        else src = m->base + (at - 0x100), n = total - at < (1u << 20) ? total - at : (1u << 20);
        sha_add(&s, src, (size_t)n);
        ZSTD_inBuffer ib = {src, (size_t)n, 0};
        const ZSTD_EndDirective end = at + n == total ? ZSTD_e_end : ZSTD_e_continue;
        size_t left;
        do {
            ZSTD_outBuffer ob = {out, out_room, 0};
            left = ZSTD_compressStream2(c, &ob, &ib, end);
            if (ZSTD_isError(left)) {
                SAY("compression failed: %s", ZSTD_getErrorName(left)), bad = 1;
                break;
            }
            if (ob.pos && fwrite(out, 1, ob.pos, f) != ob.pos) {
                SAY("writing %s failed (is the card full?)", tmp), bad = 1;
                break;
            }
        } while (end == ZSTD_e_end ? left != 0 : ib.pos < ib.size);
        at += n;
        if (progress) progress(arg, (int)(at * 900 / total));
    }
    u8 want[32];
    sha_end(&s, want);
    free(out), ZSTD_freeCCtx(c);
    if (fclose(f)) bad = bad ? bad : (SAY("writing %s failed (is the card full?)", tmp), 1);
    if (bad) return remove(tmp), -1;
    // (read back whole and compared before it takes the place of what was there)
    u64 size;
    u8 got[32];
    if (read_back(tmp, &size, got) || size != total || memcmp(got, want, 32)) {
        remove(tmp);
        return SAY("%s didn't read back as written: the card may be failing", tmp), -1;
    }
    if (progress) progress(arg, 1000);
    remove(path);
    if (rename(tmp, path)) return SAY("can't put %s in place of %s", tmp, path), -1;
    return 0;
}

int compat_look(const char *path, u8 build_id[32], u64 *nso_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return 1;
    u8 in[64 << 10];
    const size_t got = fread(in, 1, sizeof in, f);
    fclose(f);
    const unsigned long long size = ZSTD_getFrameContentSize(in, got);
    if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || size < 0x100) return 2;
    // (its first 0x100 bytes, the NSO's header, out of the frame's start)
    ZSTD_DCtx *d = ZSTD_createDCtx();
    u8 h[0x100];
    ZSTD_inBuffer ib = {in, got, 0};
    ZSTD_outBuffer ob = {h, sizeof h, 0};
    while (d && ob.pos < ob.size && ib.pos < ib.size) {
        const size_t r = ZSTD_decompressStream(d, &ob, &ib);
        if (ZSTD_isError(r)) break;
    }
    ZSTD_freeDCtx(d);
    if (ob.pos < sizeof h || memcmp(h, "NSO0", 4)) return 2;
    memcpy(build_id, h + 0x40, 32);
    *nso_size = size;
    return 0;
}
