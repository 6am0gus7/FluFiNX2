// Part of nvnwatch.c: the overlay on a picture larger than 1080p (a Switch 2 game's 4K, or a Switch game's that has one of its own).
// The panel and the menu are drawn at 1080p's size, as always, and the graphics processor makes them larger as it copies them: at
// their own size they were half as large as they should be (2026-12-14). A picture of another size can only be copied from a
// texture, so each image of the pools is a texture too: rows one after another ("linear"), of the window's own format.
enum { BIG_MENU = 0, BIG_HUD = 1, BIG_UPL = 3, BIG_RB = 6, BIG_TEXTURES = 9, HUD_PITCH = HUD_MAX_W * 4 };
static struct {
    int state;   // 0 not yet, 1 ready, -1 can't be
    u32 format;  // (the window's, which the textures have)
    u8 builder[256] __attribute__((aligned(16)));
    u8 tex[BIG_TEXTURES][256] __attribute__((aligned(16)));
    Fn8 copy;
    FnN barrier;
} big;

static int big_ready(u64 tex) {
    const u32 f = fps.tex_format ? (u32)fps.tex_format(tex, 0, 0, 0, 0, 0) : 0x25;
    if (big.state < 0 || (big.state == 1 && big.format == f)) return big.state == 1;
    const int first = !big.state;
    big.state = -1, big.format = f;
#define PROC(n) ((FnN)real_get((void *)fps_device, n))
    const FnN defaults = PROC("nvnTextureBuilderSetDefaults"), device = PROC("nvnTextureBuilderSetDevice"), flags = PROC("nvnTextureBuilderSetFlags"),
              target = PROC("nvnTextureBuilderSetTarget"), format = PROC("nvnTextureBuilderSetFormat"), size = PROC("nvnTextureBuilderSetSize2D"),
              stride = PROC("nvnTextureBuilderSetStride"), storage = PROC("nvnTextureBuilderSetStorage"), init = PROC("nvnTextureInitialize"),
              finalize = PROC("nvnTextureFinalize");
    big.copy = (Fn8)PROC("nvnCommandBufferCopyTextureToTexture"), big.barrier = PROC("nvnCommandBufferBarrier");
#undef PROC
    if (!defaults || !device || !flags || !target || !format || !size || !stride || !storage || !init || !finalize || !big.copy || !big.barrier) {
        nx2_log("[overlay] the game's driver lacks a function to make the overlay larger: it stays at 1080p's size\n");
        return 0;
    }
    if (first) STEP("its images as textures, to make them larger");
    for (int k = 0; k < BIG_TEXTURES; k++) {
        const int menu = k == BIG_MENU, back = k >= BIG_RB;
        if (back && !fps.rb_ok) break;
        const u64 at = menu ? OV_MENU_AT : k < BIG_UPL ? OV_HUD_AT + (u64)(k - BIG_HUD) * HUD_BYTES : back ? (u64)(k - BIG_RB) * HUD_BYTES : OV_UPL_AT + (u64)(k - BIG_UPL) * HUD_BYTES;
        if (!first) finalize((u64)big.tex[k], 0, 0, 0, 0, 0);
        defaults((u64)big.builder, 0, 0, 0, 0, 0), device((u64)big.builder, (u64)fps_device, 0, 0, 0, 0);
        flags((u64)big.builder, 0x10, 0, 0, 0, 0);  // (linear)
        target((u64)big.builder, 1, 0, 0, 0, 0);    // (2D)
        format((u64)big.builder, f, 0, 0, 0, 0);
        size((u64)big.builder, menu ? MENU_MAX_W : HUD_MAX_W, menu ? MENU_MAX_H : HUD_MAX_H, 0, 0, 0);
        stride((u64)big.builder, menu ? MENU_MAX_W * 4 : HUD_PITCH, 0, 0, 0, 0);
        storage((u64)big.builder, (u64)(back ? fps.rbpool : fps.pool), at, 0, 0, 0);
        if (!(init((u64)big.tex[k], (u64)big.builder, 0, 0, 0, 0) & 0xFF)) {
            nx2_log("[overlay] the driver didn't take the overlay's image %u as a texture: it stays at 1080p's size\n", (u64)k);
            return 0;
        }
    }
    big.state = 1;
    if (first) STEP("its images as textures: made");
    return 1;
}

// How much larger: 1 for a picture up to 1080p's size (the copies are then as always)
static float big_scale(u64 tex, const s32 v[4]) {
    if (v[2] <= MENU_MAX_W || v[3] <= MENU_MAX_H) return 1;
    const float x = v[2] / (float)MENU_MAX_W, y = v[3] / (float)MENU_MAX_H, s = x < y ? x : y;
    return s > 1.02f && big_ready(tex) ? s : 1;
}
static s32 big_px(s32 n, float s) { return (s32)(n * s + 0.5f); }

// (inside a list of commands: a part of one texture onto a part of another, of whichever size. What came before is done first, and
// the textures' cache emptied: the processor writes the images between two frames)
static void big_put(u64 from, const s32 a[6], u64 to, const s32 b[6]) {
    big.copy((u64)fps.cmd, from, 0, (u64)a, to, 0, (u64)b, 1);  // (1: filtered)
}
static void big_wait(void) { big.barrier((u64)fps.cmd, 0x1 | 0x10 | 0x20, 0, 0, 0, 0); }
