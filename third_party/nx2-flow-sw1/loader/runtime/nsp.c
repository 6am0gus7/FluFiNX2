// A Switch game's NSP or game card image (XCI), and its update's NSP beside it, read as the loader reads a NUP file (game.c): nothing is unpacked or written.
//
// game.c's NUP file is a table of contents and, for each file, where its bytes are. Here a table of that same kind is made in
// memory from the NSPs, and each file's place is a place in one of a few "streams": 0 is memory of this file's own (each package's
// facts), and each other stream is a section of an NCA as the game would see it:
//   - decrypted (AES-CTR, with the NCA's key: from the NSP's ticket and prod.keys' titlekek, or from the NCA's key area);
//   - for an update, its patch over the game's RomFS ("BKTR": where each stretch of the patched RomFS is, in the patch or in the
//     game's own NCA, and the counter each stretch of the patch was encrypted with);
//   - and, for a RomFS kept compressed (LZ4 in blocks, with a table that says where each block of the image is), uncompressed.
// A place is (stream << 40) + an offset in it. game.c's nup_read comes here (nx2_nsp_read) for such a file.
// The layouts are the ones nx2-recomp's tools/nsp.py reads on a computer (and nx2-flow's menu, menu/source/extract.cpp).
// The keys are the console's, read from sdmc:/switch/prod.keys (where the menu has them); none is in this project, none is logged.
//
// With an update, the game's package keeps its program and facts and has no files of its own: the update's package has the program
// and the whole of the files as the update leaves them (its RomFS is all of the game's, its patch reading the game's own NCA).
//
// Add-on content (DLC): NSPs beside the game's whose data NCAs are of the game's add-on titles (the game's id + 0x1000, its low
// 12 bits the add-on's index, never 0). Each is a package of kind 2 with only a RomFS, as a NUP file's add-on content is; one NSP
// may hold several. A patch of an add-on (its own update) isn't read: the add-on is given as first released.
//
// A game card's image may hold several games: "<path>#<16-digit title id>" says which, or the one with the largest program is
// taken. One container may hold the game, its update and its add-on content together: they are looked for in it too.
//
// An unpacked game (a folder with exefs/ and romfs.bin, as nx2-flow's Unpack and nx2-layered make for LayeredFS) is read the same
// way, as one package whose streams are its files on the card as they are (nx2_folder_build). Such a folder on a USB drive or on
// a PC ("usb:/<folder>", "net:/<folder>": remote.c) too, its small files (info.txt, control.nacp, exefs/) taken from its folder
// on the card when they are there (the menu copies them to /nx2-flow/usb/<name> or /nx2-flow/pc/<name>).
//
// nx2_nsp_read runs on the game's threads: no C library there but memcpy/memset; reads are one at a time (a lock of its own).
// Everything else runs as the loader opens the game, before the game runs.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

#ifdef NX2_NSP_PC
#include "nsp_pc.h"  // (the computer's test: files, AES and the log, as the console has them)
#else
#include <switch.h>
#include "fs_raw.h"
#include "nupparts.h"
#include "remote.h"
void nx2_log(const char *fmt, ...);
void *nx2_big_alloc(u64 size, int low);
void nx2_big_free(void *p);
#endif
#include "spinlock.h"
#include "lz4b.h"

#define NONE 0xFFFFFFFFu
#define STREAM_SHIFT 40
#define CHUNK (1u << 20)

// ---------------------------------------------------------------- the files
typedef struct {
#ifdef NX2_NSP_PC
    PcFile pc;
#else
    Nx2FsPart parts[NUP_PARTS_MAX];
    u32 nparts;
    int remote;  // (a file of remote.c's: its number + 1)
#endif
    u64 size;
    u32 lock;
} NspFile;
#define AOC_MAX 128
static NspFile files[2 + AOC_MAX];  // (0 the game's, 1 its update's, then the add-on content's NSPs)
static int nfiles_open;

static void *stay(u64 size) {  // (memory kept for as long as the game runs)
    void *p = nx2_big_alloc(size ? size : 16, 1);
    if (p) memset(p, 0, size);
    return p;
}

static int file_open(NspFile *f, const char *path) {
#ifdef NX2_NSP_PC
    if (pc_open(&f->pc, path)) return -1;
    f->size = f->pc.size;
    return 0;
#else
    f->remote = 0;
    if (nx2_remote_named(path)) {  // (a USB drive's or a PC's: an image in parts is one file there too)
        const int k = nx2_remote_open(path, &f->size);
        if (k < 0) return -1;
        f->remote = k + 1, f->nparts = 0;
        return 0;
    }
    static NupPart found[NUP_PARTS_MAX];
    static char inner[FS_MAX_PATH];
    int count = nup_parts_find(path, found, NUP_PARTS_MAX);
    if (count < 1) count = 1, snprintf(found[0].path, sizeof found[0].path, "%s", path);
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    f->nparts = 0, f->size = 0;
    for (int k = 0; k < count; k++) {
        const char *colon = strchr(found[k].path, ':');
        s64 size = 0;
        if (snprintf(inner, sizeof inner, "%s", colon ? colon + 1 : found[k].path) >= (int)sizeof inner || !sd ||
            fsFsOpenFile(sd, inner, FsOpenMode_Read, &f->parts[k].file))
            return -1;
        fsFileGetSize(&f->parts[k].file, &size);
        f->parts[k].size = (u64)size, f->size += (u64)size, f->nparts++;
    }
    return 0;
#endif
}
static void file_close(NspFile *f) {
#ifdef NX2_NSP_PC
    pc_close(&f->pc);
#else
    for (u32 k = 0; k < f->nparts; k++) fsFileClose(&f->parts[k].file);
    f->nparts = 0, f->remote = 0;  // (remote.c keeps its files open for as long as the game runs)
#endif
}
static u32 file_read(NspFile *f, u64 at, void *to, u64 size) {
    if (at > f->size || size > f->size - at) return 0x2EE202u;
#ifdef NX2_NSP_PC
    return pc_read(&f->pc, at, to, size);
#else
    if (f->remote) return nx2_remote_read(f->remote - 1, at, to, size);
    return nx2_fs_read_parts(f->parts, f->nparts, &f->lock, at, to, size);
#endif
}

// ---------------------------------------------------------------- the keys
static struct {
    u8 header[32];
    u8 kaek[32][16], titlekek[32][16];
    u32 have_kaek, have_titlekek;  // (bit k: key k is there)
    int have_header;
} keys;

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int hex_bytes(const char *s, u8 *out, int n) {
    for (int k = 0; k < n; k++) {
        while (*s == ' ' || *s == '\t') s++;
        const int a = hexval(s[0]), b = a < 0 ? -1 : hexval(s[1]);
        if (a < 0 || b < 0) return -1;
        out[k] = (u8)(a << 4 | b), s += 2;
    }
    return 0;
}
static int keys_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        char *name = line, *end = eq;
        while (*name == ' ' || *name == '\t') name++;
        while (end > name && (end[-1] == ' ' || end[-1] == '\t')) end--;
        *end = 0;
        for (char *c = name; *c; c++)
            if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
        const char *v = eq + 1;
        unsigned k = 0;
        if (!strcmp(name, "header_key")) keys.have_header = !hex_bytes(v, keys.header, 32);
        else if (sscanf(name, "key_area_key_application_%2x", &k) == 1 && k < 32 && !hex_bytes(v, keys.kaek[k], 16)) keys.have_kaek |= 1u << k;
        else if (sscanf(name, "titlekek_%2x", &k) == 1 && k < 32 && !hex_bytes(v, keys.titlekek[k], 16)) keys.have_titlekek |= 1u << k;
    }
    fclose(f);
    return keys.have_header ? 0 : -1;
}

// ---------------------------------------------------------------- PFS0 (an NSP, an ExeFS, a meta NCA's section)
typedef struct {
    char name[96];
    u64 at, size;  // (at: from the PFS0's start)
} PfsEntry;
typedef u32 (*ReadFn)(void *ctx, u64 at, void *to, u64 size);
static int pfs0_list(ReadFn rd, void *ctx, PfsEntry *out, int max) {
    u8 head[16];
    if (rd(ctx, 0, head, 16) || memcmp(head, "PFS0", 4)) return -1;
    u32 n, strsize;
    memcpy(&n, head + 4, 4), memcpy(&strsize, head + 8, 4);
    if (n > 4096 || strsize > (1u << 20)) return -1;
    const u64 tsize = (u64)n * 24 + strsize;
    u8 *t = malloc(tsize + 1);
    if (!t || rd(ctx, 16, t, tsize)) return free(t), -1;
    t[tsize] = 0;
    const u64 data = 16 + tsize;
    int count = 0;
    for (u32 k = 0; k < n && count < max; k++) {
        u64 off, size;
        u32 name;
        memcpy(&off, t + k * 24, 8), memcpy(&size, t + k * 24 + 8, 8), memcpy(&name, t + k * 24 + 16, 4);
        if (name >= strsize) continue;
        snprintf(out[count].name, sizeof out[count].name, "%s", (const char *)t + (u64)n * 24 + name);
        out[count].at = data + off, out[count].size = size, count++;
    }
    free(t);
    return count;
}
static u32 rd_file(void *ctx, u64 at, void *to, u64 size) { return file_read((NspFile *)ctx, at, to, size); }
// HFS0: a game card's partitions and what is in them (its entries from `base`, their places from the file's start)
static int hfs0_list(NspFile *f, u64 base, PfsEntry *out, int max) {
    u8 head[16];
    if (file_read(f, base, head, 16) || memcmp(head, "HFS0", 4)) return -1;
    u32 n, strsize;
    memcpy(&n, head + 4, 4), memcpy(&strsize, head + 8, 4);
    if (n > 4096 || strsize > (1u << 20)) return -1;
    const u64 tsize = (u64)n * 0x40 + strsize;
    u8 *t = malloc(tsize + 1);
    if (!t || file_read(f, base + 16, t, tsize)) return free(t), -1;
    t[tsize] = 0;
    int count = 0;
    for (u32 k = 0; k < n && count < max; k++) {
        u64 off, size;
        u32 name;
        memcpy(&off, t + k * 0x40, 8), memcpy(&size, t + k * 0x40 + 8, 8), memcpy(&name, t + k * 0x40 + 16, 4);
        if (name >= strsize) continue;
        snprintf(out[count].name, sizeof out[count].name, "%s", (const char *)t + (u64)n * 0x40 + name);
        out[count].at = base + 16 + tsize + off, out[count].size = size, count++;
    }
    free(t);
    return count;
}
// The files of an NSP, or of a game card's image (XCI): those of its "secure" partition. (Some images have the card's 4 KB key
// area first: everything is that much further on.)
static int container_list(NspFile *f, PfsEntry *out, int max) {
    for (u64 from = 0; from <= 0x1000; from += 0x1000) {
        u8 magic[4];
        u64 root;
        if (file_read(f, from + 0x100, magic, 4) || memcmp(magic, "HEAD", 4) || file_read(f, from + 0x130, &root, 8)) continue;
        PfsEntry parts[8];
        const int n = hfs0_list(f, from + root, parts, 8);
        for (int k = 0; k < n; k++)
            if (!strcmp(parts[k].name, "secure")) return hfs0_list(f, parts[k].at, out, max);
        return -1;
    }
    return pfs0_list(rd_file, f, out, max);
}

// ---------------------------------------------------------------- NCAs and their sections
typedef struct {
    NspFile *file;
    u64 base, size;  // (in its NSP)
    u8 h[0xC00];     // (its header, decrypted)
    u8 type, key_index;
    u64 title;
    u8 key[16];
    int has_key;
} Nca;

typedef struct Sec {
    Nca *nca;
    NspFile *plain;  // (a file of the card read as it is: an unpacked game's romfs.bin or a file of its exefs; no NCA)
    u64 start, end, data_off, data_size;
    u8 ctr[8], crypto, fs, index;
    int sparse;
    // an update's patch: where each stretch of the patched section is, and the counters of the patch's stretches
    int patch;
    struct Sec *under;
    u64 *rv, *rp, psize;
    u8 *rin;
    u32 nreloc;
    u64 *co;
    u32 *cg, ncount;
    // kept compressed: where each block of the image is kept, and how
    int packed;
    u64 *pv, *pp, usize;
    u8 *pk;
    u32 *ps, npack;
} Sec;

static u8 *scratch, *zin, *zout;  // (CHUNK + 32; the largest block kept, and uncompressed)
static u32 zin_size, zout_size;
static const Sec *z_sec;  // (the block in zout: of which section, its number)
static u32 z_k = NONE;
static u32 read_lock;

static int nca_open(Nca *n, NspFile *f, u64 base, u64 size, const u8 (*tickets)[32], int ntickets) {
    memset(n, 0, sizeof *n);
    n->file = f, n->base = base, n->size = size;
    u8 raw[0xC00];
    if (size < 0xC00 || file_read(f, base, raw, 0xC00)) return -1;
    Aes128XtsContext x;
    aes128XtsContextCreate(&x, keys.header, keys.header + 16, false);
    for (int s = 0; s < 6; s++) {
        aes128XtsContextResetSector(&x, (u64)s, true);
        aes128XtsDecrypt(&x, n->h + s * 0x200, raw + s * 0x200, 0x200);
    }
    if (memcmp(n->h + 0x200, "NCA3", 4)) return -2;
    n->type = n->h[0x205];
    memcpy(&n->title, n->h + 0x210, 8);
    const u8 gen = n->h[0x206] > n->h[0x220] ? n->h[0x206] : n->h[0x220];
    n->key_index = gen ? (u8)(gen - 1) : 0;
    const u8 *rights = n->h + 0x230;
    int any = 0;
    for (int k = 0; k < 16; k++) any |= rights[k];
    Aes128Context ecb;
    if (any) {
        for (int t = 0; t < ntickets; t++)
            if (!memcmp(tickets[t], rights, 16) && n->key_index < 32 && (keys.have_titlekek >> n->key_index & 1)) {
                aes128ContextCreate(&ecb, keys.titlekek[n->key_index], false);
                aes128DecryptBlock(&ecb, n->key, tickets[t] + 16);
                n->has_key = 1;
            }
    } else if (n->key_index < 32 && (keys.have_kaek >> n->key_index & 1)) {
        aes128ContextCreate(&ecb, keys.kaek[n->key_index], false);
        aes128DecryptBlock(&ecb, n->key, n->h + 0x320);
        n->has_key = 1;
    }
    return 0;
}

static int sec_open(Sec *s, Nca *n, int i) {
    memset(s, 0, sizeof *s);
    s->nca = n;
    u32 start, end;
    memcpy(&start, n->h + 0x240 + i * 0x10, 4), memcpy(&end, n->h + 0x244 + i * 0x10, 4);
    if (!end) return -1;
    const u8 *fh = n->h + 0x400 + i * 0x200;
    s->start = (u64)start * 0x200, s->end = (u64)end * 0x200, s->fs = fh[2], s->crypto = fh[4], s->index = (u8)i;
    for (int k = 0; k < 8; k++) s->ctr[k] = fh[0x147 - k];  // (stored little-endian; the counter's upper half, big-endian)
    if (fh[3] == 2) memcpy(&s->data_off, fh + 0x40, 8), memcpy(&s->data_size, fh + 0x48, 8);
    else if (fh[3] == 3 && !memcmp(fh + 8, "IVFC", 4)) memcpy(&s->data_off, fh + 8 + 0x10 + 5 * 0x18, 8), memcpy(&s->data_size, fh + 8 + 0x10 + 5 * 0x18 + 8, 8);
    else return -1;
    for (int k = 0x148; k < 0x178; k++) s->sparse |= fh[k];
    s->patch = !memcmp(fh + 0x110, "BKTR", 4) && !memcmp(fh + 0x130, "BKTR", 4);
    u64 psize;
    memcpy(&psize, fh + 0x180, 8);
    s->packed = !memcmp(fh + 0x188, "BKTR", 4) && psize;
    return 0;
}

// n bytes at pos in the section (from its start), decrypted; gen: the counter's generation in place of the section's (patches)
static int sec_raw(const Sec *s, u64 pos, u8 *out, u64 n, int use_gen, u32 gen) {
    while (n) {
        const u64 abs = s->start + pos, a0 = abs & ~15ull, skip = abs - a0;
        u64 take = n < CHUNK - skip ? n : CHUNK - skip;
        const u64 len = (skip + take + 15) & ~15ull;
        if (file_read(s->nca->file, s->nca->base + a0, scratch, len)) return -1;
        if (s->crypto != 1) {
            if (!s->nca->has_key) return -1;
            u8 ctr[16];
            memcpy(ctr, s->ctr, 8);
            if (use_gen) ctr[4] = (u8)(gen >> 24), ctr[5] = (u8)(gen >> 16), ctr[6] = (u8)(gen >> 8), ctr[7] = (u8)gen;
            const u64 block = a0 >> 4;
            for (int k = 0; k < 8; k++) ctr[8 + k] = (u8)(block >> (56 - 8 * k));
            Aes128CtrContext c;
            aes128CtrContextCreate(&c, s->nca->key, ctr);
            aes128CtrCrypt(&c, scratch, scratch, len);
        }
        memcpy(out, scratch + skip, take);
        pos += take, out += take, n -= take;
    }
    return 0;
}
static u32 bisect(const u64 *a, u32 n, u64 v) {  // (the last at or before v; NONE: none)
    u32 lo = 0, hi = n;
    while (lo < hi) {
        const u32 mid = lo + (hi - lo) / 2;
        if (a[mid] <= v) lo = mid + 1;
        else hi = mid;
    }
    return lo ? lo - 1 : NONE;
}
static int sec_patched(const Sec *s, u64 pos, u8 *out, u64 n) {
    while (n) {
        const u32 k = bisect(s->rv, s->nreloc, pos);
        if (k == NONE) return -1;
        const u64 end = k + 1 < s->nreloc ? s->rv[k + 1] : s->psize;
        if (end <= pos) return -1;
        const u64 take = n < end - pos ? n : end - pos;
        u64 src = s->rp[k] + (pos - s->rv[k]);
        if (!s->rin[k]) {
            if (!s->under || sec_raw(s->under, src, out, take, 0, 0)) return -1;
        } else
            for (u64 left = take, o = 0; left;) {
                const u32 c = bisect(s->co, s->ncount, src);
                if (c == NONE) return -1;
                const u64 stop = c + 1 < s->ncount ? s->co[c + 1] : src + left;
                const u64 part = left < stop - src ? left : stop - src;
                if (!part || sec_raw(s, src, out + o, part, 1, s->cg[c])) return -1;
                src += part, o += part, left -= part;
            }
        pos += take, out += take, n -= take;
    }
    return 0;
}
// n bytes at off in the section's data (its PFS0, or its RomFS image as it is kept)
static int sec_data(const Sec *s, u64 off, u8 *out, u64 n) {
    if (s->plain) return file_read(s->plain, off, out, n) ? -1 : 0;
    return s->patch ? sec_patched(s, s->data_off + off, out, n) : sec_raw(s, s->data_off + off, out, n, 0, 0);
}
// n bytes at off in the section's data as the game sees it: uncompressed
static int sec_logical(const Sec *s, u64 off, u8 *out, u64 n) {
    if (!s->packed) return sec_data(s, off, out, n);
    while (n) {
        const u32 k = bisect(s->pv, s->npack, off);
        if (k == NONE) return -1;
        const u64 length = (k + 1 < s->npack ? s->pv[k + 1] : s->usize) - s->pv[k], inside = off - s->pv[k];
        if (inside >= length) return -1;
        const u64 take = n < length - inside ? n : length - inside;
        if (s->pk[k] == 0) {
            if (sec_data(s, s->pp[k] + inside, out, take)) return -1;
        } else if (s->pk[k] == 1) {
            memset(out, 0, take);
        } else if (s->pk[k] == 3) {
            if (z_sec != s || z_k != k) {
                if (s->ps[k] > zin_size || length > zout_size) return -1;
                z_sec = NULL;
                if (sec_data(s, s->pp[k], zin, s->ps[k]) || nx2_lz4_decompress_safe(zin, s->ps[k], zout, (size_t)length)) return -1;
                z_sec = s, z_k = k;
            }
            memcpy(out, zout + inside, take);
        } else
            return -1;
        off += take, out += take, n -= take;
    }
    return 0;
}
static u32 rd_sec_data(void *ctx, u64 at, void *to, u64 size) { return sec_data((const Sec *)ctx, at, to, size) ? 1 : 0; }

// a table of buckets (BKTR): its entries, each `esize` bytes, handed one by one
typedef void (*EntryFn)(void *ctx, u32 k, const u8 *e);
static int buckets(const u8 *t, u64 tsize, u32 esize, u32 *count, EntryFn fn, void *ctx, u64 *total) {
    if (tsize < 0x4000) return -1;
    u32 nb;
    memcpy(&nb, t + 4, 4), memcpy(total, t + 8, 8);
    u32 k = 0;
    for (u32 b = 0; b < nb; b++) {
        const u64 at = 0x4000ull * (b + 1);
        if (at + 0x10 > tsize) return -1;
        u32 ne;
        memcpy(&ne, t + at + 4, 4);
        if (at + 0x10 + (u64)ne * esize > tsize) return -1;
        for (u32 e = 0; e < ne; e++, k++)
            if (fn) fn(ctx, k, t + at + 0x10 + (u64)e * esize);
    }
    *count = k;
    return 0;
}
static void reloc_entry(void *ctx, u32 k, const u8 *e) {
    Sec *s = ctx;
    memcpy(&s->rv[k], e, 8), memcpy(&s->rp[k], e + 8, 8);
    u32 in;
    memcpy(&in, e + 16, 4);
    s->rin[k] = in ? 1 : 0;
}
static void counter_entry(void *ctx, u32 k, const u8 *e) {
    Sec *s = ctx;
    memcpy(&s->co[k], e, 8), memcpy(&s->cg[k], e + 12, 4);
}
static void packed_entry(void *ctx, u32 k, const u8 *e) {
    Sec *s = ctx;
    memcpy(&s->pv[k], e, 8), memcpy(&s->pp[k], e + 8, 8);
    s->pk[k] = e[16];
    memcpy(&s->ps[k], e + 20, 4);
}
// The patch's two tables (where, and the counters) and the compression table, read into memory
static int sec_load(Sec *s) {
    const u8 *fh = s->nca->h + 0x400 + s->index * 0x200;
    u64 total = 0;
    if (s->patch) {
        u64 ro, rs, so, ss;
        memcpy(&ro, fh + 0x100, 8), memcpy(&rs, fh + 0x108, 8), memcpy(&so, fh + 0x120, 8), memcpy(&ss, fh + 0x128, 8);
        if (rs > (64u << 20) || ss > (64u << 20)) return -1;
        u8 *t = malloc(rs > ss ? rs : ss);
        if (!t || sec_raw(s, ro, t, rs, 0, 0) || buckets(t, rs, 0x14, &s->nreloc, NULL, NULL, &total)) return free(t), -1;
        s->rv = stay(8ull * s->nreloc), s->rp = stay(8ull * s->nreloc), s->rin = stay(s->nreloc);
        if (!s->rv || !s->rp || !s->rin) return free(t), -1;
        buckets(t, rs, 0x14, &s->nreloc, reloc_entry, s, &s->psize);
        u32 nc = 0;
        if (sec_raw(s, so, t, ss, 0, 0) || buckets(t, ss, 0x10, &nc, NULL, NULL, &total)) return free(t), -1;
        s->co = stay(8ull * (nc + 1)), s->cg = stay(4ull * (nc + 1));
        if (!s->co || !s->cg) return free(t), -1;
        buckets(t, ss, 0x10, &nc, counter_entry, s, &total);
        // (the tables themselves: the section's own counter; after every stretch of the patch, where they are)
        s->co[nc] = ro, s->cg[nc] = (u32)s->ctr[4] << 24 | (u32)s->ctr[5] << 16 | (u32)s->ctr[6] << 8 | s->ctr[7];
        s->ncount = nc + 1;
        for (u32 k = 1; k < s->ncount; k++)  // (kept in order of place, for the search)
            for (u32 j = k; j && s->co[j - 1] > s->co[j]; j--) {
                const u64 a = s->co[j];
                const u32 g = s->cg[j];
                s->co[j] = s->co[j - 1], s->cg[j] = s->cg[j - 1], s->co[j - 1] = a, s->cg[j - 1] = g;
            }
        free(t);
    }
    if (s->packed) {
        u64 po, ps;
        memcpy(&po, fh + 0x178, 8), memcpy(&ps, fh + 0x180, 8);
        if (ps > (256u << 20)) return -1;
        u8 *t = malloc(ps);
        if (!t || sec_data(s, po, t, ps) || buckets(t, ps, 0x18, &s->npack, NULL, NULL, &total)) return free(t), -1;
        s->pv = stay(8ull * s->npack), s->pp = stay(8ull * s->npack), s->pk = stay(s->npack), s->ps = stay(4ull * s->npack);
        if (!s->pv || !s->pp || !s->pk || !s->ps) return free(t), -1;
        buckets(t, ps, 0x18, &s->npack, packed_entry, s, &s->usize);
        free(t);
        // (entries in order of their place in the image, as the table has them; the largest block kept, and uncompressed)
        for (u32 k = 0; k < s->npack; k++) {
            if (k && s->pv[k] < s->pv[k - 1]) return -1;
            const u64 length = (k + 1 < s->npack ? s->pv[k + 1] : s->usize) - s->pv[k];
            if (s->pk[k] == 3) {
                if (s->ps[k] > zin_size) zin_size = s->ps[k];
                if (length > zout_size) zout_size = (u32)length;
            }
        }
    }
    return 0;
}

// ---------------------------------------------------------------- an NSP opened: its program, control and meta NCAs
typedef struct {
    Nca program, control, meta;
    int has_program, has_control, has_meta;
    Sec exefs, romfs;
    int has_exefs, has_romfs;
    u64 title;
    u32 version;
    int games;  // (how many games were met that were each the largest so far: only for the log)
} Opened;

static int ends_with(const char *s, const char *end) {
    const size_t n = strlen(s), e = strlen(end);
    return n >= e && !strcmp(s + n - e, end);
}
// A container's tickets with a title key that isn't tied to one console: the rights id and the key, as nca_open takes them
static int tickets_read(NspFile *f, const PfsEntry *list, int n, u8 (*out)[32], int max) {
    int count = 0;
    for (int k = 0; k < n && count < max; k++) {
        if (!ends_with(list[k].name, ".tik") || list[k].size < 0x2C0) continue;
        u8 tk[0x2C0];
        u32 sig;
        if (file_read(f, list[k].at, tk, sizeof tk)) continue;
        memcpy(&sig, tk, 4);
        if (sig != 0x10004 || tk[0x281] != 0) continue;  // (an RSA-2048 signature, and a common title key)
        memcpy(out[count], tk + 0x2A0, 16), memcpy(out[count] + 16, tk + 0x180, 16), count++;
    }
    return count;
}
// What a content meta (a meta NCA's .cnmt) says: a title, its version and kind, and which NCAs are its own
enum { META_GAME = 0x80, META_UPDATE = 0x81, META_ADDON = 0x82 };
typedef struct {
    u64 title;
    u32 version;
    u8 kind;
    u32 n;
    struct {
        u8 id[16], type;
        u64 size;
    } own[64];
} Meta;
static int meta_read(Nca *n, Meta *m) {
    Sec s;
    PfsEntry in[4];
    if (!n->has_key || sec_open(&s, n, 0)) return -1;
    const int c = pfs0_list(rd_sec_data, &s, in, 4);
    for (int k = 0; k < c; k++) {
        static u8 b[0x20 + 0x400 + 64 * 0x38];
        if (!ends_with(in[k].name, ".cnmt") || in[k].size < 0x20) continue;
        const u64 size = in[k].size < sizeof b ? in[k].size : sizeof b;
        if (sec_data(&s, in[k].at, b, size)) return -1;
        u16 ext, count;
        memset(m, 0, sizeof *m);
        memcpy(&m->title, b, 8), memcpy(&m->version, b + 8, 4), memcpy(&ext, b + 0xE, 2), memcpy(&count, b + 0x10, 2);
        m->kind = b[0xC];
        for (u32 j = 0; j < count && m->n < 64; j++) {
            const u64 at = 0x20 + (u64)ext + (u64)j * 0x38;
            if (at + 0x38 > size) break;
            memcpy(m->own[m->n].id, b + at + 0x20, 16);
            memcpy(&m->own[m->n].size, b + at + 0x30, 5);
            m->own[m->n].type = b[at + 0x36], m->n++;
        }
        return 0;
    }
    return -1;
}
static int meta_has(const Meta *m, const char *name) {  // (an NCA is named by its id)
    u8 id[16];
    if (strlen(name) < 36 || hex_bytes(name, id, 16)) return 0;
    for (u32 k = 0; k < m->n; k++)
        if (!memcmp(m->own[k].id, id, 16)) return 1;
    return 0;
}
static u64 meta_program(const Meta *m) {  // (its program's size: 0 when it has none)
    u64 most = 0;
    for (u32 k = 0; k < m->n; k++)
        if (m->own[k].type == 1 && m->own[k].size > most) most = m->own[k].size;
    return most;
}
#define LIST_MAX 512
// The title opened from a container, an NSP or a game card's image, that may hold several: `want` (an update's id for an update, a
// game's for a game), or, 0, the game with the largest program. One whose metas can't be read, or that doesn't name its NCAs by
// their ids, is taken as holding one title, as NSPs do.
static int nsp_open(NspFile *f, Opened *o, u64 want) {
    memset(o, 0, sizeof *o);
    static PfsEntry list[LIST_MAX];
    const int n = container_list(f, list, LIST_MAX);
    if (n <= 0) return -1;
    static u8 tickets[64][32];
    const int ntickets = tickets_read(f, list, n, tickets, 64);
    static Meta m, pick;
    u64 largest = 0;
    int picked = 0, metas = 0;
    static Nca nca;
    for (int k = 0; k < n; k++) {
        if (!ends_with(list[k].name, ".nca")) continue;
        const int rc = nca_open(&nca, f, list[k].at, list[k].size, (const u8 (*)[32])tickets, ntickets);
        if (rc == -2) {
            nx2_log("[nsp] %s: its header doesn't read as an NCA3 (prod.keys' header_key isn't this console's?)\n", list[k].name);
            return -1;
        }
        if (rc || nca.type != 1 || meta_read(&nca, &m)) continue;
        metas++;
        const u64 size = meta_program(&m);
        const int ok = want ? m.title == want : m.kind == META_GAME && size > largest;
        if (!ok || (picked && want && m.version < pick.version)) continue;
        pick = m, picked = 1, largest = size, o->meta = nca, o->has_meta = 1, o->title = m.title, o->version = m.version;
        if (m.kind == META_GAME) o->games++;
    }
    if (want && metas && !picked) return -1;
    int by_id = 0;
    for (int k = 0; k < n && picked && !by_id; k++) by_id = meta_has(&pick, list[k].name);
    for (int k = 0; k < n; k++) {
        if (!ends_with(list[k].name, ".nca") || (by_id && !meta_has(&pick, list[k].name))) continue;
        if (nca_open(&nca, f, list[k].at, list[k].size, (const u8 (*)[32])tickets, ntickets)) continue;
        if (nca.type == 0 && (!o->has_program || nca.size > o->program.size)) o->program = nca, o->has_program = 1;
        else if (nca.type == 2 && !o->has_control) o->control = nca, o->has_control = 1;
        else if (nca.type == 1 && !o->has_meta) o->meta = nca, o->has_meta = 1;
    }
    return o->has_program ? 0 : -1;
}
static int nsp_sections(Opened *o) {
    Nca *p = &o->program;
    if (!p->has_key) {
        nx2_log("[nsp] the program's key couldn't be had (keygen %u: prod.keys lacks its titlekek or key_area_key, or the ticket isn't there)\n",
                (u64)p->key_index + 1);
        return -1;
    }
    for (int i = 0; i < 4; i++) {
        Sec s;
        if (sec_open(&s, p, i)) continue;
        if (s.sparse) {
            nx2_log("[nsp] section %u of the program is sparse: not read here\n", (u64)i);
            continue;
        }
        if (s.fs == 1 && !o->has_exefs) {
            PfsEntry in[16];
            const int c = pfs0_list(rd_sec_data, &s, in, 16);
            for (int k = 0; k < c; k++)
                if (!strcmp(in[k].name, "main")) o->exefs = s, o->has_exefs = 1;
        } else if (s.fs == 0 && !o->has_romfs) {
            o->romfs = s, o->has_romfs = 1;
        }
    }
    return o->has_exefs ? 0 : -1;
}

// ---------------------------------------------------------------- the table of contents, made
static struct {
    u8 *pool;
    u64 pool_len, pool_cap;
    struct {
        u32 name_off, name_len, first, count;
    } *dirs;
    u32 ndirs, dirs_cap;
    struct {
        u32 name_off, name_len;
        u64 size, at;
    } *files;
    u32 nfiles, files_cap;
    u32 *children;  // (a folder's number, or NONE ^ a file's: told apart as the table is written)
    u32 nchildren, children_cap;
} t;
// (the table's parts grow in the memory kept for large pieces, not in the allocator's: a game of 187,000 files didn't fit there)
static void *bigger(void *old, u64 was, u64 size) {
    u8 *q = nx2_big_alloc(size, 0);
    if (q && was) memcpy(q, old, was);
    if (q && old) nx2_big_free(old);
    return q;
}
static int grow(void **p, u32 *cap, u32 need, u32 each) {
    if (need <= *cap) return 0;
    u32 c = *cap ? *cap : 256;
    while (c < need) c *= 2;
    void *q = bigger(*p, (u64)*cap * each, (u64)c * each);
    if (!q) return -1;
    *p = q, *cap = c;
    return 0;
}
static u32 name_put(const void *s, u32 n) {
    if (t.pool_len + n > t.pool_cap) {
        u64 c = t.pool_cap ? t.pool_cap : 65536;
        while (c < t.pool_len + n) c *= 2;
        u8 *q = bigger(t.pool, t.pool_len, c);
        if (!q) return NONE;
        t.pool = q, t.pool_cap = c;
    }
    memcpy(t.pool + t.pool_len, s, n);
    t.pool_len += n;
    return (u32)(t.pool_len - n);
}
static u32 dir_new(const void *name, u32 len) {
    if (grow((void **)&t.dirs, &t.dirs_cap, t.ndirs + 1, sizeof *t.dirs)) return NONE;
    const u32 off = name_put(name, len);
    if (off == NONE) return NONE;
    t.dirs[t.ndirs].name_off = off, t.dirs[t.ndirs].name_len = len, t.dirs[t.ndirs].first = t.dirs[t.ndirs].count = 0;
    return t.ndirs++;
}
static int child_add(u32 node) {
    if (grow((void **)&t.children, &t.children_cap, t.nchildren + 1, 4)) return -1;
    t.children[t.nchildren++] = node;
    return 0;
}
static int file_new(const void *name, u32 len, u64 size, u64 at) {
    if (grow((void **)&t.files, &t.files_cap, t.nfiles + 1, sizeof *t.files)) return -1;
    const u32 off = name_put(name, len);
    if (off == NONE) return -1;
    t.files[t.nfiles].name_off = off, t.files[t.nfiles].name_len = len, t.files[t.nfiles].size = size, t.files[t.nfiles].at = at;
    return child_add(NONE ^ t.nfiles++);
}

static Sec *streams[8 + AOC_MAX];
static u32 nstreams = 1;
static u8 *facts;  // (stream 0: each package's facts, one after another)
static u64 facts_len;

static u64 stream_of(Sec *s) {
    if (nstreams >= sizeof streams / sizeof *streams) return 0;
    Sec *kept = stay(sizeof *kept);
    if (!kept) return 0;
    *kept = *s;
    streams[nstreams] = kept;
    return (u64)nstreams++ << STREAM_SHIFT;
}

typedef struct {
    u32 dir;    // (the table's folder)
    u32 entry;  // (the RomFS's folder: its place in its folder table)
} Pending;

static int exefs_folder(const char *dir);
// A package's folders: <root>/exefs with the program's files (an NSP's, or those of a folder of the card: exdir; none for add-on
// content: exefs NONE), <root>/romfs with the RomFS's (none: romfs NONE)
static int package_tree(const char *root_name, Opened *o, const char *exdir, Sec *romfs, u32 *root, u32 *exefs, u32 *romfs_dir) {
    const int program = o || exdir;
    *root = dir_new(root_name, (u32)strlen(root_name));
    *exefs = program ? dir_new("exefs", 5) : NONE;
    *romfs_dir = romfs ? dir_new("romfs", 5) : NONE;
    if (*root == NONE || (program && *exefs == NONE) || (romfs && *romfs_dir == NONE)) return -1;
    t.dirs[*root].first = t.nchildren;
    if ((program && child_add(*exefs)) || (romfs && child_add(*romfs_dir))) return -1;
    t.dirs[*root].count = t.nchildren - t.dirs[*root].first;
    if (exdir) {
        t.dirs[*exefs].first = t.nchildren;
        if (exefs_folder(exdir)) return -1;
        t.dirs[*exefs].count = t.nchildren - t.dirs[*exefs].first;
        goto files;
    }
    if (!o) goto files;
    // the program
    const u64 ex = stream_of(&o->exefs);
    if (!ex) return -1;
    PfsEntry in[16];
    const int c = pfs0_list(rd_sec_data, streams[ex >> STREAM_SHIFT], in, 16);
    t.dirs[*exefs].first = t.nchildren;
    for (int k = 0; k < c; k++)
        if (file_new(in[k].name, (u32)strlen(in[k].name), in[k].size, ex + in[k].at)) return -1;
    t.dirs[*exefs].count = t.nchildren - t.dirs[*exefs].first;
files:
    if (!romfs) return 0;
    // the files: the RomFS's folders, each one's children together, in the order they are met
    const u64 rs = stream_of(romfs);
    if (!rs) return -1;
    const Sec *s = streams[rs >> STREAM_SHIFT];
    u64 h[10];
    if (sec_logical(s, 0, (u8 *)h, 0x50)) return -1;
    const u64 dirs_at = h[3], dirs_size = h[4], files_at = h[7], files_size = h[8], data_at = h[9];
    if (dirs_size > (64u << 20) || files_size > (64u << 20)) return -1;
    u8 *dt = nx2_big_alloc(dirs_size + 1, 0), *ft = nx2_big_alloc(files_size + 1, 0);
    Pending *queue = NULL;
    u32 qcap = 0, qn = 0, qi = 0;
    int bad = !dt || !ft || sec_logical(s, dirs_at, dt, dirs_size) || sec_logical(s, files_at, ft, files_size);
    if (!bad && !grow((void **)&queue, &qcap, 1, sizeof *queue)) queue[qn++] = (Pending){*romfs_dir, 0};
    else bad = 1;
    while (!bad && qi < qn) {
        const Pending p = queue[qi++];
        if ((u64)p.entry + 24 > dirs_size) {
            bad = 1;
            break;
        }
        u32 e[6];
        memcpy(e, dt + p.entry, 24);  // (parent, sibling, child, first file, hash link, name's length)
        t.dirs[p.dir].first = t.nchildren;
        for (u32 c2 = e[2], guard = 0; c2 != NONE && !bad; guard++) {
            u32 ce[6];
            if ((u64)c2 + 24 > dirs_size || guard > 1000000) {
                bad = 1;
                break;
            }
            memcpy(ce, dt + c2, 24);
            if ((u64)c2 + 24 + ce[5] > dirs_size) {
                bad = 1;
                break;
            }
            const u32 d = dir_new(dt + c2 + 24, ce[5]);
            if (d == NONE || child_add(d) || grow((void **)&queue, &qcap, qn + 1, sizeof *queue)) {
                bad = 1;
                break;
            }
            queue[qn++] = (Pending){d, c2};
            c2 = ce[1];
        }
        for (u32 f = e[3], guard = 0; f != NONE && !bad; guard++) {
            if ((u64)f + 32 > files_size || guard > 10000000) {
                bad = 1;
                break;
            }
            u32 sibling, nlen;
            u64 off, size;
            memcpy(&sibling, ft + f + 4, 4), memcpy(&off, ft + f + 8, 8), memcpy(&size, ft + f + 16, 8), memcpy(&nlen, ft + f + 28, 4);
            if ((u64)f + 32 + nlen > files_size || file_new(ft + f + 32, nlen, size, rs + data_at + off)) {
                bad = 1;
                break;
            }
            f = sibling;
        }
        t.dirs[p.dir].count = t.nchildren - t.dirs[p.dir].first;
    }
    nx2_big_free(dt), nx2_big_free(ft), nx2_big_free(queue);
    return bad ? -1 : 0;
}

// a package's facts (as tools/nup.py numbers them from 1): NPDM, NACP, icon, display version, title, publisher, build id, dump name
static int fact_put(u16 kind, const void *v, u32 n) {
    if (!n) return 0;
    u8 *q = realloc(facts, facts_len + 8 + n);
    if (!q) return -1;
    facts = q;
    u8 *e = facts + facts_len;
    e[0] = (u8)kind, e[1] = (u8)(kind >> 8), e[2] = e[3] = 0;
    memcpy(e + 4, &n, 4), memcpy(e + 8, v, n);
    facts_len += 8 + n;
    return 0;
}
static int control_files(Nca *c, u8 **nacp, u32 *nacp_size, u8 **icon, u32 *icon_size) {
    *nacp = *icon = NULL, *nacp_size = *icon_size = 0;
    Sec s;
    int i = 0;
    for (; i < 4; i++)
        if (!sec_open(&s, c, i) && s.fs == 0) break;
    if (i == 4 || !c->has_key || s.data_size > (16u << 20)) return -1;
    u8 *img = malloc(s.data_size);
    if (!img || sec_data(&s, 0, img, s.data_size)) return free(img), -1;
    u64 h[10];
    memcpy(h, img, 0x50);
    const u64 dirs_at = h[3], files_at = h[7], files_size = h[8], data_at = h[9];
    u32 first;
    if (dirs_at + 24 > s.data_size || files_at + files_size > s.data_size) return free(img), -1;
    memcpy(&first, img + dirs_at + 12, 4);
    int pick_icon = 0;
    for (u32 f = first, guard = 0; f != NONE && f + 32 <= files_size && guard < 4096; guard++) {
        const u8 *e = img + files_at + f;
        u32 sibling, nlen;
        u64 off, size;
        memcpy(&sibling, e + 4, 4), memcpy(&off, e + 8, 8), memcpy(&size, e + 16, 8), memcpy(&nlen, e + 28, 4);
        char name[64] = {0};
        memcpy(name, e + 32, nlen < 63 ? nlen : 63);
        if (data_at + off + size <= s.data_size && size < (1u << 24)) {
            const int is_nacp = !strcmp(name, "control.nacp"), is_icon = !strncmp(name, "icon_", 5),
                      english = !strcmp(name, "icon_AmericanEnglish.dat");
            if (is_nacp && !*nacp && (*nacp = malloc(size))) memcpy(*nacp, img + data_at + off, size), *nacp_size = (u32)size;
            if (is_icon && (!*icon || (english && !pick_icon))) {
                free(*icon);
                if ((*icon = malloc(size))) memcpy(*icon, img + data_at + off, size), *icon_size = (u32)size, pick_icon = english;
            }
        }
        f = sibling;
    }
    free(img);
    return 0;
}
static int package_facts(Opened *o, const char *dump_name, u64 *at, u32 *size) {
    *at = facts_len;
    u8 npdm[4096];
    u32 npdm_size = 0;
    PfsEntry in[16];
    const int c = pfs0_list(rd_sec_data, &o->exefs, in, 16);
    u8 build_id[32] = {0};
    for (int k = 0; k < c; k++) {
        if (!strcmp(in[k].name, "main.npdm") && in[k].size <= sizeof npdm && !sec_data(&o->exefs, in[k].at, npdm, in[k].size)) npdm_size = (u32)in[k].size;
        if (!strcmp(in[k].name, "main") && in[k].size >= 0x60) sec_data(&o->exefs, in[k].at + 0x40, build_id, 32);
    }
    u8 *nacp = NULL, *icon = NULL;
    u32 nacp_size = 0, icon_size = 0;
    if (o->has_control) control_files(&o->control, &nacp, &nacp_size, &icon, &icon_size);
    char version[17] = {0}, title[0x201] = {0}, publisher[0x101] = {0};
    if (nacp && nacp_size >= 0x3070) {
        memcpy(version, nacp + 0x3060, 16);
        for (int lang = 0; lang < 16 && !title[0]; lang++)
            memcpy(title, nacp + lang * 0x300, 0x200), memcpy(publisher, nacp + lang * 0x300 + 0x200, 0x100);
    }
    int bad = fact_put(1, npdm, npdm_size) || fact_put(2, nacp, nacp_size) || fact_put(3, icon, icon_size) || fact_put(4, version, (u32)strlen(version)) ||
              fact_put(5, title, (u32)strlen(title)) || fact_put(6, publisher, (u32)strlen(publisher)) || fact_put(7, build_id, 32) ||
              fact_put(8, dump_name, (u32)strlen(dump_name));
    free(nacp), free(icon);
    *size = (u32)(facts_len - *at);
    return bad ? -1 : 0;
}

// ---------------------------------------------------------------- the update: an NSP beside the game's whose meta is the game's id + 0x800
static const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}
static int named_nsp(const char *p) {  // ("Game.nsp", "Game.xci", or a part of one: "Game.nsp.001")
    const char *b = base_name(p);
    for (const char *c = b; *c; c++)
        if (c[0] == '.' && ((((c[1] | 32) == 'n' && (c[2] | 32) == 's' && (c[3] | 32) == 'p')) || ((c[1] | 32) == 'x' && (c[2] | 32) == 'c' && (c[3] | 32) == 'i')) &&
            (c[4] == 0 || c[4] == '.'))
            return 1;
    return 0;
}
// "<path>#<16-digit title id>": which of a container's games is meant. The path alone into out, the id returned (0: not said).
static u64 path_title(const char *path, char *out, size_t room) {
    snprintf(out, room, "%s", path);
    char *mark = strrchr(out, '#'), *end = NULL;
    if (!mark || strlen(mark) != 17) return 0;
    const u64 id = strtoull(mark + 1, &end, 16);
    if (*end) return 0;
    *mark = 0;
    return id;
}
int nx2_nsp_named(const char *path) {
    char p[1024];
    path_title(path, p, sizeof p);
    return named_nsp(p);
}

// The NSPs and game card images of the folder a game's is in (the card's, a USB drive's or a PC's), the game's own among them: a
// container may hold its update and add-on content too. Of a file in parts, only the first.
static int list_folder(const char *dir, void (*each)(const char *name, int is_dir, void *ctx), void *ctx);
#define BESIDE_MAX 256
static struct {
    char dir[768], (*names)[256];
    int n;
} beside;
static void beside_one(const char *name, int dir, void *ctx) {
    (void)ctx;
    if (dir || beside.n == BESIDE_MAX || strlen(name) >= sizeof *beside.names || !named_nsp(name)) return;
    const char *dot = strrchr(name, '.');
    if (dot && strcmp(dot, ".001") && dot[1] >= '0' && dot[1] <= '9') return;
    snprintf(beside.names[beside.n++], sizeof *beside.names, "%s", name);
}
static void beside_listed(const char *game_path) {
    beside.n = 0;
    snprintf(beside.dir, sizeof beside.dir, "%s", game_path);
    char *slash = strrchr(beside.dir, '/');
    if (!beside.names) beside.names = malloc(BESIDE_MAX * sizeof *beside.names);
    if (!slash || !beside.names) return;
    *slash = 0;
    list_folder(beside.dir, beside_one, NULL);
}

static int find_update(u64 title, char *out, size_t room, Opened *upd) {
    u32 best = 0;
    int found = 0;
    const u64 want = (title & ~0xFFFull) | 0x800;
    for (int k = 0; k < beside.n; k++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", beside.dir, beside.names[k]);
        NspFile f;
        memset(&f, 0, sizeof f);
        if (file_open(&f, path)) continue;
        static Opened o;
        const int ok = !nsp_open(&f, &o, want) && o.has_meta && o.title == want;
        file_close(&f);
        if (ok && (!found || o.version > best)) {
            best = o.version, found = 1;
            snprintf(out, room, "%s", path);
            *upd = o;
        }
    }
    return found ? 0 : -1;
}

// ---------------------------------------------------------------- add-on content: data NCAs of the game's add-on titles, in NSPs beside it
typedef struct {
    Nca nca;
    Sec romfs;
    u64 title;
    u32 version;
    char name[264];  // (its NSP's file name, for the log and its facts)
} Aoc;
static Aoc aocs[AOC_MAX];
static u32 naocs;

static void find_addons(u64 title) {
    const u64 base = (title & ~0xFFFull) + 0x1000;
    for (int at = 0; at < beside.n && naocs < AOC_MAX && nfiles_open < 2 + AOC_MAX; at++) {
        const char *name = beside.names[at];
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", beside.dir, name);
        NspFile *f = &files[nfiles_open];
        memset(f, 0, sizeof *f);
        if (file_open(f, path)) continue;
        static PfsEntry list[LIST_MAX];
        const int n = container_list(f, list, LIST_MAX);
        static u8 tickets[64][32];
        const int ntickets = tickets_read(f, list, n, tickets, 64);
        u32 taken = 0;
        static Meta metas[AOC_MAX];  // (for their versions)
        u32 nmetas = 0;
        static Nca nca;
        for (int k = 0; k < n && nmetas < AOC_MAX; k++)
            if (ends_with(list[k].name, ".nca") && !nca_open(&nca, f, list[k].at, list[k].size, (const u8 (*)[32])tickets, ntickets) && nca.type == 1 &&
                (nca.title & ~0xFFFull) == base && !meta_read(&nca, &metas[nmetas]))
                nmetas++;
        for (int k = 0; k < n && naocs < AOC_MAX; k++) {
            if (!ends_with(list[k].name, ".nca")) continue;
            Aoc *a = &aocs[naocs];
            memset(a, 0, sizeof *a);
            // (data, 4, or public data, 5: an add-on's own content, of one of the game's add-on titles)
            if (nca_open(&a->nca, f, list[k].at, list[k].size, (const u8 (*)[32])tickets, ntickets) || (a->nca.type != 4 && a->nca.type != 5) ||
                (a->nca.title & ~0xFFFull) != base || !(a->nca.title & 0xFFF))
                continue;
            int have = 0;  // (the same one in two files: the first)
            for (u32 j = 0; j < naocs; j++) have |= aocs[j].title == a->nca.title;
            if (have) continue;
            if (!a->nca.has_key) {
                nx2_log("[nsp] add-on %x in %s: its key couldn't be had (its ticket isn't in the NSP, or prod.keys lacks keygen %u)\n", a->nca.title,
                        name, (u64)a->nca.key_index + 1);
                continue;
            }
            int i = 0;
            for (; i < 4; i++)
                if (!sec_open(&a->romfs, &a->nca, i) && a->romfs.fs == 0) break;
            if (i == 4 || a->romfs.sparse || a->romfs.patch) {
                nx2_log("[nsp] add-on %x in %s: %s\n", a->nca.title, name, i == 4 ? "no RomFS in it" : "its RomFS is a patch or sparse: not read here");
                continue;
            }
            a->romfs.nca = &a->nca;  // (where it stays)
            a->title = a->nca.title;
            for (u32 j = 0; j < nmetas; j++)
                if (metas[j].title == a->title) a->version = metas[j].version;
            snprintf(a->name, sizeof a->name, "%s", name);
            naocs++, taken++;
        }
        if (taken) nfiles_open++;
        else file_close(f);
    }
}

// ---------------------------------------------------------------- the whole: made as the game is opened
// The table of contents (as nup_toc.h reads it) of the packages listed, their folders and files, and their facts kept
static u32 told_dirs, told_files;
static int toc_write(u32 np, const u64 *titles, const u32 *versions, const u8 *kinds, u32 (*roots)[3], const u64 *meta_at, const u32 *meta_size,
                     u8 **toc_out, u64 *toc_size_out, u32 *npackages, u64 *size_out) {
    const u32 nd = t.ndirs, nf = t.nfiles, nc = t.nchildren;
    const u64 fixed = 0x30 + 0x40ull * np + 0x18ull * nd + 0x50ull * nf + 4ull * nc, pool_at = (fixed + 7) & ~7ull;
    const u64 toc_size = (pool_at + t.pool_len + 15) & ~15ull;
    u8 *toc = stay(toc_size);
    if (!toc) return -1;
    memcpy(toc, "TOC\x01", 4);
    memcpy(toc + 4, &np, 4);
    const u64 nd64 = nd, nf64 = nf;
    memcpy(toc + 8, &nd64, 8), memcpy(toc + 16, &nf64, 8), memcpy(toc + 24, &pool_at, 8), memcpy(toc + 32, &t.pool_len, 8);
    for (u32 k = 0; k < np; k++) {
        u8 *p = toc + 0x30 + 0x40 * k;
        memcpy(p, &titles[k], 8);
        memcpy(p + 8, &roots[k][0], 4), memcpy(p + 12, &roots[k][1], 4), memcpy(p + 16, &roots[k][2], 4);
        memcpy(p + 20, &versions[k], 4);
        p[24] = kinds[k];
        memcpy(p + 0x20, &meta_at[k], 8), memcpy(p + 0x28, &meta_size[k], 4);
    }
    u8 *d = toc + 0x30 + 0x40ull * np;
    for (u32 k = 0; k < nd; k++, d += 0x18) memcpy(d, &t.dirs[k], 16);
    for (u32 k = 0; k < nf; k++, d += 0x50) {
        memcpy(d, &t.files[k].name_off, 4), memcpy(d + 4, &t.files[k].name_len, 4);
        memcpy(d + 8, &t.files[k].size, 8), memcpy(d + 16, &t.files[k].at, 8), memcpy(d + 24, &t.files[k].size, 8);
    }
    for (u32 k = 0; k < nc; k++, d += 4) {
        const u32 v = t.children[k] & 0x80000000u ? nd + (NONE ^ t.children[k]) : t.children[k];
        memcpy(d, &v, 4);
    }
    memcpy(toc + pool_at, t.pool, t.pool_len);
    u8 *kept_facts = stay(facts_len);
    if (!kept_facts) return -1;
    memcpy(kept_facts, facts, facts_len);
    free(facts), facts = kept_facts;
    nx2_big_free(t.pool), nx2_big_free(t.dirs), nx2_big_free(t.files), nx2_big_free(t.children);
    memset(&t, 0, sizeof t);
    told_dirs = nd, told_files = nf;
    *toc_out = toc, *toc_size_out = toc_size, *npackages = np, *size_out = (u64)nstreams << STREAM_SHIFT;
    return 0;
}

static Opened game, update;
static int with_update;

int nx2_nsp_build(const char *named, const char *keys_path, u8 **toc_out, u64 *toc_size_out, u32 *npackages, u64 *size_out) {
    static char path[1024];
    const u64 which = path_title(named, path, sizeof path);
    if (keys_load(keys_path)) {
        nx2_log("[nsp] %s can't be read, or has no header_key: an NSP is opened with the console's keys\n", keys_path);
        return -1;
    }
    nx2_log("[nsp] keys from %s: application key areas %x, title key keys %x\n", keys_path, (u64)keys.have_kaek, (u64)keys.have_titlekek);
    scratch = stay(CHUNK + 64);  // (every read of an NCA goes through it)
    if (!scratch) return -1;
#ifndef NX2_NSP_PC
    if (nx2_remote_named(path) && nx2_remote_start(path)) {
        nx2_log("[nsp] %s: the %s can't be read (the lines above say why)\n", path, !strncmp(path, "usb:", 4) ? "USB drive" : "PC");
        return -1;
    }
#endif
    if (file_open(&files[0], path)) {
        nx2_log("[nsp] %s can't be opened\n", path);
        return -1;
    }
    nfiles_open = 1;
    if (nsp_open(&files[0], &game, which) || nsp_sections(&game)) {
        nx2_log("[nsp] %s: no program that can be read in it\n", path);
        return -1;
    }
    if (game.has_meta && (game.title & 0xFFF) == 0x800) {
        nx2_log("[nsp] %s is an update: the game's own NSP is what is opened (the update is found beside it)\n", path);
        return -1;
    }
    const u64 title = game.has_meta ? game.title : game.program.title;
    nx2_log("[nsp] the game %x, version %u: program NCA of %u MB, keygen %u%s\n", title, (u64)game.version, game.program.size >> 20,
            (u64)game.program.key_index + 1, game.has_romfs && game.romfs.packed ? ", its files kept compressed" : "");
    char upath[1024];
    static Opened u;
    beside_listed(path);
    if (!find_update(title, upath, sizeof upath, &u)) {
        if (file_open(&files[1], upath) || nsp_open(&files[1], &update, (title & ~0xFFFull) | 0x800) || nsp_sections(&update) || !update.has_romfs ||
            !update.romfs.patch) {
            nx2_log("[nsp] the update %s couldn't be read: the game is opened without it\n", upath);
        } else {
            nfiles_open = 2, with_update = 1;
            nx2_log("[nsp] its update: %s, version %u\n", upath, (u64)update.version);
        }
    }
    find_addons(title);
    for (u32 k = 0; k < naocs; k++) {
        if (sec_load(&aocs[k].romfs)) {
            nx2_log("[nsp] add-on %x: its RomFS tables couldn't be read, left out\n", aocs[k].title);
            memmove(&aocs[k], &aocs[k + 1], sizeof *aocs * (naocs - k - 1));
            naocs--, k--;
            for (u32 j = 0; j < naocs; j++) aocs[j].romfs.nca = &aocs[j].nca;  // (moved: its section points at its own NCA again)
            continue;
        }
        nx2_log("[nsp] add-on content %u (%x, version %u): %s\n", (u64)(aocs[k].title & 0xFFF), aocs[k].title, (u64)aocs[k].version, aocs[k].name);
    }
    // the sections' tables
    if (game.has_romfs && sec_load(&game.romfs)) {
        nx2_log("[nsp] the game's RomFS tables couldn't be read\n");
        return -1;
    }
    if (with_update) {
        // (the patch reads the game's own RomFS section, as it is kept: kept for as long as the streams are)
        Sec *under = stay(sizeof *under);
        if (!under || !game.has_romfs) return -1;
        *under = game.romfs;
        update.romfs.under = under;
        if (sec_load(&update.romfs)) {
            nx2_log("[nsp] the update's tables couldn't be read\n");
            return -1;
        }
    }
    zin = stay(zin_size + 16), zout = stay(zout_size + 16);
    if (!zin || !zout) return -1;
    // the table: the game's package (its files only when there is no update), then the update's, then each add-on's
    u32 roots[2 + AOC_MAX][3];
    u64 meta_at[2 + AOC_MAX];
    u32 meta_size[2 + AOC_MAX];
    if (package_tree("base", &game, NULL, with_update || !game.has_romfs ? NULL : &game.romfs, &roots[0][0], &roots[0][1], &roots[0][2]) ||
        package_facts(&game, base_name(path), &meta_at[0], &meta_size[0])) {
        nx2_log("[nsp] the game's files couldn't be listed\n");
        return -1;
    }
    if (with_update) {
        if (package_tree("update", &update, NULL, &update.romfs, &roots[1][0], &roots[1][1], &roots[1][2]) ||
            package_facts(&update, base_name(upath), &meta_at[1], &meta_size[1])) {
            nx2_log("[nsp] the update's files couldn't be listed\n");
            return -1;
        }
    }
    const u32 first_aoc = with_update ? 2 : 1;
    for (u32 k = 0; k < naocs; k++) {
        char root_name[16];
        snprintf(root_name, sizeof root_name, "aoc%u", (unsigned)k);
        meta_at[first_aoc + k] = facts_len;
        if (package_tree(root_name, NULL, NULL, &aocs[k].romfs, &roots[first_aoc + k][0], &roots[first_aoc + k][1], &roots[first_aoc + k][2]) ||
            fact_put(8, aocs[k].name, (u32)strlen(aocs[k].name))) {
            nx2_log("[nsp] add-on %x: its files couldn't be listed\n", aocs[k].title);
            return -1;
        }
        meta_size[first_aoc + k] = (u32)(facts_len - meta_at[first_aoc + k]);
    }
    const u32 np = first_aoc + naocs;
    u64 titles[2 + AOC_MAX];
    u32 versions[2 + AOC_MAX];
    u8 kinds[2 + AOC_MAX];
    for (u32 k = 0; k < np; k++) {
        const int aoc = k >= first_aoc;
        titles[k] = aoc ? aocs[k - first_aoc].title : title;
        versions[k] = aoc ? aocs[k - first_aoc].version : (k ? &update : &game)->version;
        kinds[k] = (u8)(aoc ? 2 : k);
    }
    if (toc_write(np, titles, versions, kinds, roots, meta_at, meta_size, toc_out, toc_size_out, npackages, size_out)) return -1;
    nx2_log("[nsp] read in place: %u folders, %u files in %u package(s); %u streams; blocks of up to %u KB kept, %u KB uncompressed\n", (u64)told_dirs,
            (u64)told_files, (u64)np, (u64)nstreams - 1, (u64)zin_size >> 10, (u64)zout_size >> 10);
    return 0;
}

// ---------------------------------------------------------------- an unpacked game: a folder with exefs/ and romfs.bin
// (nx2-flow's Unpack and nx2-layered make them for LayeredFS: exefs/ with the program's files, romfs.bin one file or a folder of
// its parts. Read in place as a package of its own: no keys, nothing to decrypt.)
static int card_path(char *out, size_t room, const char *path, const char *more) {
    const int n = snprintf(out, room, "%s%s%s", strchr(path, ':') ? "" : "sdmc:", path, more ? more : "");
    return n < 0 || (size_t)n >= room ? -1 : 0;
}
static int is_dir(const char *p) {
    struct stat st;
    return !stat(p, &st) && S_ISDIR(st.st_mode);
}
// a folder's entries, the card's or a USB drive's or a PC's: each(name, is_dir, context); their count, or -1 when it isn't there
typedef struct {
    void (*each)(const char *name, int dir, void *ctx);
    void *ctx;
} Lister;
static void list_one(const char *name, int dir, u64 size, void *ctx) {
    (void)size;
    const Lister *l = ctx;
    if (name[0] != '.') l->each(name, dir, l->ctx);
}
static int list_folder(const char *dir, void (*each)(const char *name, int is_dir, void *ctx), void *ctx) {
    Lister l = {each, ctx};
    if (nx2_remote_named(dir)) return nx2_remote_list(dir, list_one, &l);
    DIR *d = opendir(dir);
    if (!d) return -1;
    int n = 0;
    for (struct dirent *e; (e = readdir(d));) {
        char p[1024];
        if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) continue;
        list_one(e->d_name, is_dir(p), 0, &l), n++;
    }
    closedir(d);
    return n;
}
int nx2_folder_named(const char *path) {
    if (nx2_remote_named(path)) {  // (remote.c's: what is there is seen as it is read, nx2_folder_build. A NUP file there isn't one)
        const size_t n = strlen(path);
        return n < 4 || strcasecmp(path + n - 4, ".nup");
    }
    char p[1024];
    struct stat st;
    return !card_path(p, sizeof p, path, NULL) && is_dir(p) && !card_path(p, sizeof p, path, "/exefs/main") && !stat(p, &st) &&
           !S_ISDIR(st.st_mode);
}
// the files of a folder (the card's, or a USB drive's or a PC's) as an exefs: the program's (no ending), and main.npdm; LayeredFS's
// .stub and .old left out
typedef struct {
    const char *dir;
    int bad;
} ExefsWalk;
static void exefs_one(const char *nm, int dir, void *ctx) {
    ExefsWalk *w = ctx;
    if (w->bad || dir || (strchr(nm, '.') && strcmp(nm, "main.npdm"))) return;
    char p[1024];
    if (snprintf(p, sizeof p, "%s/%s", w->dir, nm) >= (int)sizeof p) return;
    if (nfiles_open >= (int)(sizeof files / sizeof *files)) {
        nx2_log("[folder] more files in %s than the loader keeps open: %s left out\n", w->dir, nm);
        return;
    }
    NspFile *f = &files[nfiles_open];
    if (file_open(f, p)) {
        nx2_log("[folder] %s can't be opened\n", p);
        w->bad = 1;
        return;
    }
    if (!f->size) {
        file_close(f);
        return;
    }
    nfiles_open++;
    Sec s;
    memset(&s, 0, sizeof s);
    s.plain = f, s.end = s.data_size = f->size;
    const u64 at = stream_of(&s);
    if (!at || file_new(nm, (u32)strlen(nm), f->size, at)) w->bad = 1;
}
static int exefs_folder(const char *dir) {
    ExefsWalk w = {dir, 0};
    if (list_folder(dir, exefs_one, &w) < 0) return -1;
    return w.bad ? -1 : 0;
}
static u8 *whole_file(const char *p, u32 most, u32 *size) {  // (a small file, read whole: NULL when there is none)
    if (nx2_remote_named(p)) {
        u64 n = 0;
        const int k = nx2_remote_open(p, &n);
        if (k < 0 || !n) return NULL;
        if (n > most) n = most;
        u8 *b = malloc(n + 1);
        if (!b || nx2_remote_read(k, 0, b, n)) return free(b), NULL;
        b[n] = 0, *size = (u32)n;
        return b;
    }
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    u8 *b = malloc(most + 1);
    const size_t n = b ? fread(b, 1, most, f) : 0;
    fclose(f);
    if (!b || !n) return free(b), NULL;
    b[n] = 0, *size = (u32)n;
    return b;
}
// its add-on content: aoc/<the add-on's title id>/romfs.bin (one file or a folder of its parts), each a package of its own, as an
// add-on's NSP beside a game's NSP is
typedef struct {
    char names[AOC_MAX * 2][24];
    int n;
} AocNames;
static void aoc_name(const char *name, int dir, void *ctx) {
    AocNames *a = ctx;
    if (a->n < AOC_MAX * 2 && strlen(name) < sizeof a->names[0]) snprintf(a->names[a->n++], sizeof a->names[0], "%s", name);
    (void)dir;
}
static void folder_addons(const char *root, u64 title) {
    char dir[1024];
    snprintf(dir, sizeof dir, "%s/aoc", root);
    static AocNames listed;
    listed.n = 0;
    if (list_folder(dir, aoc_name, &listed) < 0) return;
    const u64 base = (title & ~0xFFFull) + 0x1000;
    for (int i = 0; i < listed.n && naocs < AOC_MAX; i++) {
        struct {
            const char *d_name;
        } entry = {listed.names[i]}, *e = &entry;
        char *end = NULL;
        const u64 id = strtoull(e->d_name, &end, 16);
        if (e->d_name[0] == '.' || !end || *end || end - e->d_name != 16) continue;
        if ((id & ~0xFFFull) != base || !(id & 0xFFF)) {
            nx2_log("[folder] aoc/%s isn't one of this game's add-ons (theirs are %x and on): left out\n", e->d_name, base + 1);
            continue;
        }
        if (nfiles_open >= (int)(sizeof files / sizeof *files)) {
            nx2_log("[folder] more files than the loader keeps open: aoc/%s left out\n", e->d_name);
            break;
        }
        char p[1100];
        snprintf(p, sizeof p, "%s/%s/romfs.bin", dir, e->d_name);
        NspFile *f = &files[nfiles_open];
        memset(f, 0, sizeof *f);
        u8 h[8];
        if (file_open(f, p) || !f->size) {
            nx2_log("[folder] aoc/%s has no romfs.bin: left out\n", e->d_name);
            continue;
        }
        if (file_read(f, 0, h, sizeof h) || ((u64 *)h)[0] != 0x50) {
            nx2_log("[folder] aoc/%s/romfs.bin isn't a RomFS: left out\n", e->d_name);
            file_close(f);
            continue;
        }
        nfiles_open++;
        Aoc *a = &aocs[naocs++];
        memset(a, 0, sizeof *a);
        a->romfs.plain = f, a->romfs.end = a->romfs.data_size = f->size;
        a->title = id, a->version = 0;
        snprintf(a->name, sizeof a->name, "%s", e->d_name);
    }
}

// (a remote folder's small file: from its folder on the card when that has it, else from the drive or the PC)
static u8 *small_file(const char *root, const char *name, u32 most, u32 *size) {
    char p[1024];
    const char *home = nx2_remote_card_home();
    u8 *b = NULL;
    if (nx2_remote_named(root) && home[0] && snprintf(p, sizeof p, "%s/%s", home, name) < (int)sizeof p) b = whole_file(p, most, size);
    if (!b && snprintf(p, sizeof p, "%s/%s", root, name) < (int)sizeof p) b = whole_file(p, most, size);
    return b;
}
static void found_main(const char *name, int dir, void *ctx) {
    if (!dir && !strcmp(name, "main")) *(int *)ctx = 1;
}

int nx2_folder_build(const char *path, u8 **toc_out, u64 *toc_size_out, u32 *npackages, u64 *size_out) {
    char root[900], p[1024];
    if (card_path(root, sizeof root, path, NULL)) return -1;
    for (size_t n = strlen(root); n > 6 && root[n - 1] == '/';) root[--n] = 0;
    const int remote = nx2_remote_named(root);
    if (remote && nx2_remote_start(root)) {
        nx2_log("[folder] %s: the %s can't be read (the lines above say why)\n", root, !strncmp(root, "usb:", 4) ? "USB drive" : "PC");
        return -1;
    }
    // the files: romfs.bin
    snprintf(p, sizeof p, "%s/romfs.bin", root);
    if (file_open(&files[0], p) || !files[0].size) {
        snprintf(p, sizeof p, "%s/romfs", root);
        nx2_log(!remote && is_dir(p) ? "[folder] %s has its files loose, in romfs/: the game loader reads them only as one romfs.bin\n"
                          : "[folder] %s has no romfs.bin\n",
                root);
        return -1;
    }
    nfiles_open = 1;
    Sec romfs;
    memset(&romfs, 0, sizeof romfs);
    romfs.plain = &files[0], romfs.end = romfs.data_size = files[0].size;
    u8 h[0x50];
    if (file_read(&files[0], 0, h, sizeof h) || ((u64 *)h)[0] != 0x50) {
        nx2_log("[folder] %s/romfs.bin isn't a RomFS\n", root);
        return -1;
    }
    // the title: main.npdm's, else nx2-flow's info.txt's (title_id=), else nx2-layered's direct.txt's (its first word); the
    // game's name from info.txt or direct.txt; its control data when the folder has it
    u32 npdm_size = 0, direct_size = 0, info_size = 0, nacp_size = 0;
    u8 *info = small_file(root, "info.txt", 16384, &info_size);
    u8 *nacp = small_file(root, "control.nacp", 0x4000, &nacp_size);
    if (!nacp) nacp = small_file(root, "control/control.nacp", 0x4000, &nacp_size);
    // (the program's folder: the drive's or the PC's exefs/ when it has the program, else the one copied to the card)
    char exdir[1024];
    snprintf(exdir, sizeof exdir, "%s/exefs", root);
    if (remote) {
        int there = 0;
        list_folder(exdir, found_main, &there);
        if (!there && nx2_remote_card_home()[0]) snprintf(exdir, sizeof exdir, "%s/exefs", nx2_remote_card_home());
        nx2_log("[folder] %s: its program from %s\n", root, exdir);
    }
    char npdm_path[1040];
    snprintf(npdm_path, sizeof npdm_path, "%s/main.npdm", exdir);
    u8 *npdm = whole_file(npdm_path, 1u << 20, &npdm_size);
    u8 *direct = small_file(root, "direct.txt", 4096, &direct_size);
    u64 title = 0;
    const char *from = "main.npdm";
    if (npdm && npdm_size >= 0x80 && !memcmp(npdm, "META", 4)) {
        u32 at;
        memcpy(&at, npdm + 0x70, 4);
        if ((u64)at + 0x18 <= npdm_size && !memcmp(npdm + at, "ACI0", 4)) memcpy(&title, npdm + at + 0x10, 8);
    }
    const char *name = "";
    u32 name_len = 0;
    for (char *q = (char *)info; q && *q;) {  // (key=value lines)
        if (!title && !strncmp(q, "title_id=", 9)) title = strtoull(q + 9, NULL, 16), from = "info.txt";
        if (!name_len && !strncmp(q, "title=", 6)) {
            name = q + 6;
            while (name[name_len] && name[name_len] != '\n' && name[name_len] != '\r') name_len++;
        }
        q = strchr(q, '\n');
        q = q ? q + 1 : NULL;
    }
    if (direct) {
        char *q = (char *)direct;
        if (!title) title = strtoull(q, NULL, 16), from = "direct.txt";
        // ("<title> <number> <name>" on its first line)
        for (int word = 0; word < 2 && *q && *q != '\n'; word++) {
            while (*q && *q != ' ' && *q != '\n') q++;
            while (*q == ' ') q++;
        }
        if (!name_len) {
            name = q;
            while (q[name_len] && q[name_len] != '\n' && q[name_len] != '\r') name_len++;
        }
    }
    if (!title) {
        nx2_log("[folder] %s: no main.npdm in exefs/, no info.txt or direct.txt that says it: the game's title isn't known\n", root);
        return -1;
    }
    snprintf(p, sizeof p, "%s", exdir);
    u32 roots[1 + AOC_MAX][3];
    u64 meta_at[1 + AOC_MAX] = {0};
    u32 meta_size[1 + AOC_MAX];
    if (package_tree("base", NULL, p, &romfs, &roots[0][0], &roots[0][1], &roots[0][2])) {
        nx2_log("[folder] %s: its files couldn't be listed\n", root);
        return -1;
    }
    const char *base = strrchr(root, '/');
    base = base ? base + 1 : root;
    if ((npdm && fact_put(1, npdm, npdm_size)) || (nacp_size == 0x4000 && fact_put(2, nacp, nacp_size)) || fact_put(5, name, name_len) ||
        fact_put(8, base, (u32)strlen(base)))
        return -1;
    meta_size[0] = (u32)facts_len;
    free(npdm), free(direct), free(info), free(nacp);
    naocs = 0;
    folder_addons(root, title);
    for (u32 k = 0; k < naocs; k++) {
        char root_name[16];
        snprintf(root_name, sizeof root_name, "aoc%u", (unsigned)k);
        meta_at[1 + k] = facts_len;
        if (package_tree(root_name, NULL, NULL, &aocs[k].romfs, &roots[1 + k][0], &roots[1 + k][1], &roots[1 + k][2]) ||
            fact_put(8, aocs[k].name, (u32)strlen(aocs[k].name))) {
            nx2_log("[folder] add-on %x: its files couldn't be listed\n", aocs[k].title);
            return -1;
        }
        meta_size[1 + k] = (u32)(facts_len - meta_at[1 + k]);
        nx2_log("[folder] add-on content %u (%x): aoc/%s, romfs.bin of %u MB\n", (u64)(aocs[k].title & 0xFFF), aocs[k].title, aocs[k].name,
                aocs[k].romfs.data_size >> 20);
    }
    const u32 np = 1 + naocs;
    u64 titles[1 + AOC_MAX];
    u32 versions[1 + AOC_MAX];
    u8 kinds[1 + AOC_MAX];
    for (u32 k = 0; k < np; k++) titles[k] = k ? aocs[k - 1].title : title, versions[k] = k ? aocs[k - 1].version : 0, kinds[k] = (u8)(k ? 2 : 0);
    if (toc_write(np, titles, versions, kinds, roots, meta_at, meta_size, toc_out, toc_size_out, npackages, size_out)) return -1;
    nx2_log("[folder] %s read in place: the game %x (from %s)%s, romfs.bin of %u MB, %u add-on(s); %u folders, %u files\n", root, title, from,
            npdm_size ? "" : ", no main.npdm (LayeredFS's folder: the loader's own defaults)", files[0].size >> 20, (u64)naocs, (u64)told_dirs,
            (u64)told_files);
    return 0;
}

// so many bytes from a place: 0, or not 0 (from a game's thread: no C library here)
u32 nx2_nsp_read(u64 at, void *to, u64 size) {
    const u64 id = at >> STREAM_SHIFT, off = at & ((1ull << STREAM_SHIFT) - 1);
    if (!id) {
        if (off > facts_len || size > facts_len - off) return 0x2EE202u;
        memcpy(to, facts + off, size);
        return 0;
    }
    if (id >= nstreams) return 0x2EE202u;
    nx2_spin_lock(&read_lock);
    const int rc = sec_logical(streams[id], off, to, size);
    nx2_spin_unlock(&read_lock);
    return rc ? 0x2EE202u : 0;
}
