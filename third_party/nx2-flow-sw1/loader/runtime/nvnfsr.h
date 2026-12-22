// Part of nvnwatch.c: AMD's FidelityFX Super Resolution 1 (1.2.0, MIT: ../third_party/fsr1) on a Switch game's picture, just before
// it is shown. The version that needs only the finished picture: 2 and later ask the game for its motion and depth.
//
// Where the screen shows a part of the window's texture (in handheld, a game's 1280x720 of 1920x1080), that part is made as large
// as the texture (EASU), sharpened (RCAS), and the screen is given all of it. Where it shows the whole texture, it is sharpened
// only. Two programs of compute, reading and writing buffers: the pixels go texture -> buffer -> buffer -> texture with the copies
// the overlay uses already, so nothing of the game's textures, samplers or drawing is touched. The programs are made by
// ../fsr/build.py for the Switch's graphics processor: for games that run with the compat code only.
#include <math.h>
#include "fsr_code.h"

enum { FSR_W = 1920, FSR_H = 1080, FSR_IMAGE = (FSR_W * FSR_H * 4 + 0xFFFF) & ~0xFFFF, FSR_CODE = 0x10000, FSR_CON_AT = 200 << 10, FSR_CONS = 16 };
_Static_assert(2 * FSR_IMAGE + FSR_CODE == NX2_FSR_POOL, "FSR's pool");
_Static_assert(sizeof fsr_easu + 0x100 + sizeof fsr_rcas + 0x2000 <= FSR_CODE, "FSR's programs");
_Static_assert(FSR_CON_AT >= OV_STAMP_AT + 64 && FSR_CON_AT + FSR_CONS * 256 <= OV_MENU_AT, "FSR's constants");
int nx2_fsr;           // 0 off, 1 on, 2 sharper (game.cfg fsr=, the overlay's menu)
u8 *nx2_fsr_storage;   // (taken as the game is opened, game.c: null without the compat code)
static struct {
    int state;  // 0 not yet, 1 ready, -1 can't be
    u64 image[2];
    u8 pool[512] __attribute__((aligned(16)));
    u8 code_pool[512] __attribute__((aligned(16)));
    u8 easu[512] __attribute__((aligned(16)));
    u8 rcas[512] __attribute__((aligned(16)));
    u8 control[2][0x880] __attribute__((aligned(16)));
    FnN bind, storage, dispatch, barrier;
    u32 cons;                // (how many sets of constants were written: each in the next place)
    struct { s32 v[4]; s32 w, h; int mode; u64 at; } con[2];
    int on;                  // (1 at work on the picture now: the panel says so)
    int full[4];             // (the window of fps_wins whose whole texture is shown in place of the game's part)
} fsr;

static int fsr_available(void) { return nx2_fsr_storage && fsr.state >= 0; }

// NVN's record of a compute program, as its own compiler writes it for one with no textures, no constants and no shared memory
static void fsr_control(u8 *c, u32 size, u32 gprs) {
    memset(c, 0, 0x880);
    u32 *w = (u32 *)c;
    const u32 room = (size + 0xFF) & ~0xFFu;
    w[0] = 0x98761234, w[1] = 1, w[2] = 0x10, w[3] = 0x120, w[4] = 0xB, w[5] = 0x878, w[8] = 0x880;
    w[0x6F0 / 4] = 0x880, w[0x6F8 / 4] = size, w[0x700 / 4] = room, w[0x704 / 4] = room, w[0x70C / 4] = gprs, w[0x714 / 4] = 5;
    w[0x748 / 4] = 8, w[0x74C / 4] = 8, w[0x750 / 4] = 1;  // (8 by 8 pixels a group)
    w[0x790 / 4] = 0x220015, w[0x7C8 / 4] = 0x880, w[0x7E8 / 4] = 0x880, w[0x7F4 / 4] = 0xC;
    u32 sum = 0x811C9DC5;  // (a mark of the code, where theirs has one)
    const u32 *code = gprs == FSR_EASU_GPRS ? fsr_easu : fsr_rcas;
    for (u32 k = 0; k < size / 4; k++) {
        sum = (sum ^ code[k]) * 0x01000193;
        w[0x7D0 / 4 + k % 6] ^= sum;
    }
}

static void fsr_setup(void) {
    fsr.state = -1;
    void *dev = fps_device;
#define PROC(n) ((FnN)real_get(dev, n))
    const FnN pb_defaults = PROC("nvnMemoryPoolBuilderSetDefaults"), pb_device = PROC("nvnMemoryPoolBuilderSetDevice"),
              pb_storage = PROC("nvnMemoryPoolBuilderSetStorage"), pb_flags = PROC("nvnMemoryPoolBuilderSetFlags"),
              pool_init = PROC("nvnMemoryPoolInitialize"), pool_addr = PROC("nvnMemoryPoolGetBufferAddress"),
              prog_init = PROC("nvnProgramInitialize"), prog_set = PROC("nvnProgramSetShaders");
    fsr.bind = PROC("nvnCommandBufferBindProgram"), fsr.storage = PROC("nvnCommandBufferBindStorageBuffer");
    fsr.dispatch = PROC("nvnCommandBufferDispatchCompute"), fsr.barrier = PROC("nvnCommandBufferBarrier");
#undef PROC
    if (!prog_init || !prog_set || !fsr.bind || !fsr.storage || !fsr.dispatch || !fsr.barrier || !fps.to_buffer || !fps.tex_format) {
        nx2_log("[fsr] the game's driver lacks a function it needs: not available\n");
        return;
    }
    u8 *const code = nx2_fsr_storage + 2 * FSR_IMAGE;
    const u32 rcas_at = (sizeof fsr_easu + 0xFF) & ~0xFFu;
    memset(code, 0, FSR_CODE);
    memcpy(code, fsr_easu, sizeof fsr_easu), memcpy(code + rcas_at, fsr_rcas, sizeof fsr_rcas);
    armDCacheFlush(code, FSR_CODE);
    u64 at[2];
    for (int k = 0; k < 2; k++) {  // (the two images, the graphics processor's alone; then the programs)
        u8 *pool = k ? fsr.code_pool : fsr.pool;
        pb_defaults((u64)fps.builder, 0, 0, 0, 0, 0);
        pb_device((u64)fps.builder, (u64)dev, 0, 0, 0, 0);
        pb_storage((u64)fps.builder, (u64)(k ? code : nx2_fsr_storage), k ? FSR_CODE : 2 * FSR_IMAGE, 0, 0, 0);
        pb_flags((u64)fps.builder, k ? 0x2 | 0x20 | 0x40 : 0x2 | 0x20, 0, 0, 0, 0);
        if (!(pool_init((u64)pool, (u64)fps.builder, 0, 0, 0, 0) & 0xFF)) {
            nx2_log("[fsr] its pool of memory (%u) couldn't be made: not available\n", (u64)k);
            return;
        }
        at[k] = pool_addr((u64)pool, 0, 0, 0, 0, 0);
    }
    fsr.image[0] = at[0], fsr.image[1] = at[0] + FSR_IMAGE;
    fsr_control(fsr.control[0], sizeof fsr_easu, FSR_EASU_GPRS), fsr_control(fsr.control[1], sizeof fsr_rcas, FSR_RCAS_GPRS);
    STEP("FSR's programs");
    for (int k = 0; k < 2; k++) {
        u8 *prog = k ? fsr.rcas : fsr.easu;
        const struct { u64 data; const void *control; } shader = {at[1] + (k ? rcas_at : 0), fsr.control[k]};
        if (!(prog_init((u64)prog, (u64)dev, 0, 0, 0, 0) & 0xFF) || !(prog_set((u64)prog, 1, (u64)&shader, 0, 0, 0) & 0xFF)) {
            nx2_log("[fsr] the driver didn't take its program %u: not available\n", (u64)k);
            return;
        }
    }
    fsr.state = 1;
    nx2_log("[fsr] ready: AMD FSR 1.2.0 (images at %x, programs at %x)\n", at[0], at[1]);
}

// The constants of both programs, for a picture of iw x ih made ow x oh (each change in a new place: frames under way keep theirs)
static u64 fsr_constants(int w, const s32 v[4], s32 ow, s32 oh) {
    if (fsr.con[w].at && fsr.con[w].mode == nx2_fsr && fsr.con[w].w == ow && fsr.con[w].h == oh && !memcmp(fsr.con[w].v, v, 16)) return fsr.con[w].at;
    const u32 at = FSR_CON_AT + fsr.cons++ % FSR_CONS * 256;
    float *f = (float *)(fps.storage + at);
    const float iw = v[2], ih = v[3];
    const float con[20] = {iw / ow, ih / oh, 0.5f * iw / ow - 0.5f, 0.5f * ih / oh - 0.5f, 1 / iw, 1 / ih, 1 / iw, -1 / ih, -1 / iw, 2 / ih, 1 / iw, 2 / ih,
                           0, 4 / ih, 0, 0, nx2_fsr == 2 ? 1.0f : 0.66f, 0, 0, 0};  // (RCAS: 1 is the sharpest, 0.66 0.6 stops under it)
    for (int k = 0; k < 20; k++) f[k] = con[k];
    s32 *size = (s32 *)(f + 20);
    size[0] = v[2], size[1] = v[3], size[2] = ow, size[3] = oh;
    fsr.con[w].mode = nx2_fsr, fsr.con[w].w = ow, fsr.con[w].h = oh, memcpy(fsr.con[w].v, v, 16);
    nx2_log("[fsr] %ux%u to %ux%u%s\n", (u64)v[2], (u64)v[3], (u64)ow, (u64)oh, nx2_fsr == 2 ? ", sharper" : "");
    return fsr.con[w].at = fps.gpu + at;
}

static void *crop_layer;  // (the game's layer, when it crops it: nn::vi::SetLayerCrop)
static void (*real_layer_crop)(void *, int, int, int, int);
static int fsr_holds(u64 window) {  // (0: a layer's crop, of whichever window)
    for (u32 w = 0; w < fps_wins_count && w < 4; w++)
        if (fsr.full[w] && (!window || fps_wins[w].window == window)) return 1;
    return 0;
}
// The part of the window the screen shows: all of it (the picture made as large as that), or the game's own again
static void fsr_shows(int w, u64 window, int full, s32 tw, s32 th) {
    if (fsr.full[w] == full) return;
    u32 k = 0;
    while (k < 4 && crops[k].window != window) k++;
    const s32 *r = k < 4 ? crops[k].r : layer_crop, all[4] = {0, 0, tw, th};
    if (full) r = all;
    if (k < 4) real_set_crop(window, (u64)r[0], (u64)r[1], (u64)r[2], (u64)r[3], 0);
    else if (crop_layer) real_layer_crop(crop_layer, r[0], r[1], r[2], r[3]);
    fsr.full[w] = full;
    nx2_log("[fsr] the screen is given %s\n", full ? "the whole texture" : "the game's own part of it");
}

// A window's texture, before it is shown
static void fsr_picture(int w, u64 queue, u64 window, u64 tex) {
    if (w >= 2 || !nx2_fsr_storage) return;
    fsr.on = 0;
    if (!nx2_fsr && !fsr.full[w]) return;
    const s32 tw = (s32)fps.width(tex, 0, 0, 0, 0, 0), th = (s32)fps.height(tex, 0, 0, 0, 0, 0);
    if (!nx2_fsr) {
        fsr_shows(w, window, 0, tw, th);
        return;
    }
    if (!fsr.state) fsr_setup();
    if (fsr.state != 1) return;
    const u32 f = (u32)fps.tex_format(tex, 0, 0, 0, 0, 0);
    if (tw > FSR_W || th > FSR_H || (f != 0x25 && f != 0x38 && f != 0x6D && f != 0x9A && f != 0x9C)) {  // (8 bits a colour, four bytes)
        nx2_log("[fsr] not for this game's picture: %ux%u, format %x\n", (u64)tw, (u64)th, (u64)f);
        fsr.state = -1;
        return;
    }
    s32 v[4];
    ov_game_visible(window, tex, v);
    // larger, where the screen can be told to show it all and the part has the texture's shape
    u32 k = 0;
    while (k < 4 && crops[k].window != window) k++;
    const int up = (v[2] < tw || v[3] < th) && (k < 4 ? real_set_crop != 0 : crop_layer != 0) && (s64)v[2] * th == (s64)v[3] * tw;
    const s32 ow = up ? tw : v[2], oh = up ? th : v[3];
    const s32 from[6] = {v[0], v[1], 0, v[2], v[3], 1}, to[6] = {up ? 0 : v[0], up ? 0 : v[1], 0, ow, oh, 1};
    const u64 con = fsr_constants(w, v, ow, oh), cmd = (u64)fps.cmd;
    enum { COMPUTE = 5, COMPUTE_BIT = 0x20, AFTER_ALL = 0x1 | 0x10 | 0x20 };  // (the work before done, and the shaders' caches emptied)
    ov_begin();
    fsr.barrier(cmd, AFTER_ALL, 0, 0, 0, 0);
    int in = 0;
    fps.to_buffer(cmd, tex, 0, (u64)from, fsr.image[in], 0);
    for (int pass = up ? 0 : 1; pass < 2; pass++, in ^= 1) {
        fsr.barrier(cmd, AFTER_ALL, 0, 0, 0, 0);
        fsr.bind(cmd, (u64)(pass ? fsr.rcas : fsr.easu), COMPUTE_BIT, 0, 0, 0);
        fsr.storage(cmd, COMPUTE, 0, fsr.image[in], FSR_IMAGE, 0);
        fsr.storage(cmd, COMPUTE, 1, fsr.image[in ^ 1], FSR_IMAGE, 0);
        fsr.storage(cmd, COMPUTE, 2, con, 256, 0);
        fsr.dispatch(cmd, (u64)(ow + 7) / 8, (u64)(oh + 7) / 8, 1, 0, 0);
    }
    fsr.barrier(cmd, AFTER_ALL, 0, 0, 0, 0);
    fps.copy(cmd, fsr.image[in], tex, 0, (u64)to, 0);
    fsr.barrier(cmd, AFTER_ALL, 0, 0, 0, 0);
    const u64 h = fps.end(cmd, 0, 0, 0, 0, 0);
    if (!h) return;
    static int first;
    if (!first) STEP("FSR's first picture");
    fps.submit(queue, 1, (u64)&h, 0, 0, 0);
    if (!first++) STEP("FSR's first picture handed over");
    fsr_shows(w, window, up, tw, th);
    fsr.on = 1;
}
