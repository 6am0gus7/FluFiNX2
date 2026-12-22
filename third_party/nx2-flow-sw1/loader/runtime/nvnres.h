// The size the game draws its 3D at, for the overlay (nvnwatch.c): not the size of the picture it shows, which many games scale up
// to by themselves. The game says it to its driver again and again: the render targets, the viewport, then what is drawn there.
// The size with the most drawing calls into a colour and a depth target together is the 3D's: shadows have no colour target,
// and the effects on the whole picture are few calls, or have no depth. What is drawn straight into the window's own texture isn't
// counted (a menu's 2D, or the 2D over a 3D drawn smaller), and a size other than the picture's goes before it with a third of its
// calls. A game whose 3D goes straight into the window draws it at the picture's size, which is shown. Looked at again twice a second, so it
// follows a game that changes it as it goes, and only while the panel shows it. game.cfg renderres=off leaves these functions as the game's driver gives them.
// Costs a look at a small table for each drawing call while it is on; nothing is locked, and the figures needn't be exact.
#ifndef NVNRES_H
#define NVNRES_H
typedef u64 (*Fn8)(u64, u64, u64, u64, u64, u64, u64, u64);
int nx2_renderres = 1;
static int res_on;  // (the panel shows it now: else the functions below only pass on what they are given)
static struct {
    s32 w, h;      // (what the overlay shows: 0 not known)
    u32 draws;     // (its drawing calls, and all of them, in the last half second)
    u32 all;
} rres;

// A list of commands is recorded by one thread at a time: its line here needs no lock, only the taking of one.
typedef struct {
    u64 cb;
    s32 w, h;
    u32 n;
    u32 both;  // (a colour and a depth target are bound)
} __attribute__((aligned(64))) ResList;  // (a cache line each: two threads' lists don't slow one another)
#define RES_LISTS 256
static ResList res_lists[RES_LISTS];
static struct {
    u32 key, n;  // (width << 16 | height)
} res_sizes[2][16];
static u32 res_bank, res_all[2];

static inline ResList *res_list(u64 cb) {
    u32 k = (u32)(cb >> 3) * 0x9E3779B1u >> 24;  // (the top 8 bits of 32: one of RES_LISTS)
    for (u32 j = 0; j < 8; j++, k = (k + 1) & (RES_LISTS - 1)) {
        u64 at = __atomic_load_n(&res_lists[k].cb, __ATOMIC_RELAXED);
        if (at == cb) return &res_lists[k];
        if (!at && (__atomic_compare_exchange_n(&res_lists[k].cb, &at, cb, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED) || at == cb)) return &res_lists[k];
    }
    __atomic_store_n(&res_lists[k].cb, cb, __ATOMIC_RELAXED);  // (no room near its place: the oldest there, perhaps long gone, gives way)
    return &res_lists[k];
}
static void res_count(ResList *l) {  // (what was drawn with these targets and this viewport)
    const u32 n = l->n;
    l->n = 0;
    if (!n || l->w <= 0 || l->h <= 0) return;
    const u32 b = __atomic_load_n(&res_bank, __ATOMIC_RELAXED) & 1;
    __atomic_add_fetch(&res_all[b], n, __ATOMIC_RELAXED);
    if (!l->both || l->w <= l->h || l->h < 160 || l->w > 8192) return;  // (square or tall: a shadow, a reflection)
    const u32 key = (u32)l->w << 16 | (u32)l->h;
    for (u32 k = 0; k < 16; k++) {
        u32 at = __atomic_load_n(&res_sizes[b][k].key, __ATOMIC_RELAXED);
        if (!at && __atomic_compare_exchange_n(&res_sizes[b][k].key, &at, key, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) at = key;
        if (at != key) continue;
        __atomic_add_fetch(&res_sizes[b][k].n, n, __ATOMIC_RELAXED);
        return;
    }
}
static void res_look(s32 pw, s32 ph) {  // (twice a second, on the thread that shows the picture, pw by ph)
    if (!res_on) {
        rres.w = rres.h = 0;
        return;
    }
    const u32 b = __atomic_fetch_add(&res_bank, 1, __ATOMIC_RELAXED) & 1;
    u32 best = 0, n = 0, other = 0, on = 0;
    const u32 picture = (u32)pw << 16 | (u32)ph;
    for (u32 k = 0; k < 16; k++) {
        if (res_sizes[b][k].n > n) n = res_sizes[b][k].n, best = res_sizes[b][k].key;
        if (res_sizes[b][k].key != picture && res_sizes[b][k].n > on) on = res_sizes[b][k].n, other = res_sizes[b][k].key;
        res_sizes[b][k].n = 0, res_sizes[b][k].key = 0;
    }
    if (best == picture && on >= n / 3) best = other, n = on;
    if (n < 200) best = 0;  // (a few calls a picture: a title's drawing, not a scene)
    rres.draws = n, rres.all = res_all[b], res_all[b] = 0;
    static u32 none;
    if (best) none = 0, rres.w = (s32)(best >> 16), rres.h = (s32)(best & 0xFFFF);
    else if (++none == 3) rres.w = rres.h = 0;
    static u32 said, says;
    if (best && best != said && says < 60) {
        said = best, says++;
        nx2_log("[overlay] the 3D is drawn at %ux%u (%u of the %u drawing calls of half a second)\n", (u64)rres.w, (u64)rres.h, (u64)n, (u64)rres.all);
    }
}

static int res_window(u64 texture);  // (nvnwatch.c: whether it is one of the window's)
static FnN res_targets, res_viewport, res_viewports;
static u64 res_set_targets(u64 cb, u64 n, u64 colours, u64 views, u64 depth, u64 view) {
    ResList *l = res_on ? res_list(cb) : NULL;
    if (l) res_count(l), l->both = (s32)n > 0 && colours && *(const u64 *)colours && depth && !res_window(*(const u64 *)colours);
    return res_targets(cb, n, colours, views, depth, view);
}
static u64 res_set_viewport(u64 cb, u64 x, u64 y, u64 w, u64 h, u64 f) {
    ResList *l = res_on ? res_list(cb) : NULL;
    if (l) {
        const s32 ww = (s32)w, hh = (s32)h < 0 ? -(s32)h : (s32)h;
        if (ww != l->w || hh != l->h) res_count(l), l->w = ww, l->h = hh;
    }
    return res_viewport(cb, x, y, w, h, f);
}
static u64 res_set_viewports(u64 cb, u64 first, u64 count, u64 ranges, u64 e, u64 f) {  // (x, y, width, height of each, as floats)
    ResList *l = res_on && !(s32)first && (s32)count > 0 && ranges ? res_list(cb) : NULL;
    if (l) {
        const float *r = (const float *)ranges, h = r[3] < 0 ? -r[3] : r[3];
        const s32 ww = r[2] > 0 && r[2] < 32768 ? (s32)(r[2] + 0.5f) : 0, hh = h < 32768 ? (s32)(h + 0.5f) : 0;
        if (ww != l->w || hh != l->h) res_count(l), l->w = ww, l->h = hh;
    }
    return res_viewports(cb, first, count, ranges, e, f);
}

// The drawing calls: whole numbers and pointers only, eight at most, all in registers.
#define RES_DRAWS 11
static const char *const res_draw_names[RES_DRAWS] = {
    "DrawArrays",         "DrawArraysInstanced",  "DrawArraysIndirect",           "MultiDrawArraysIndirectCount",
    "DrawElements",       "DrawElementsInstanced", "DrawElementsIndirect",        "MultiDrawElementsIndirectCount",
    "DrawElementsBaseVertex", "DrawElementsInstancedBaseVertexBaseInstance", "DrawTransformFeedback"};
static Fn8 res_draw[RES_DRAWS];
#define RES_DRAW(k) \
    static u64 res_draw##k(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h) { \
        if (res_on) res_list(a)->n++; \
        return res_draw[k](a, b, c, d, e, f, g, h); \
    }
RES_DRAW(0) RES_DRAW(1) RES_DRAW(2) RES_DRAW(3) RES_DRAW(4) RES_DRAW(5) RES_DRAW(6) RES_DRAW(7) RES_DRAW(8) RES_DRAW(9) RES_DRAW(10)
static const Fn8 res_drawn[RES_DRAWS] = {res_draw0, res_draw1, res_draw2, res_draw3, res_draw4, res_draw5, res_draw6, res_draw7, res_draw8, res_draw9, res_draw10};

// The function the game is given for one it asks its driver for (`p`: the driver's own, given as it is when it isn't one of these,
// or when another one was already given under that name).
static void *res_watched(const char *name, void *p) {
    if (!p || !nx2_renderres || strncmp(name, "nvnCommandBuffer", 16)) return p;
    name += 16;
#define RES_TAKE(what, mine, to) \
    if (!strcmp(name, what)) { \
        if (to && (void *)to != p) return p; \
        to = (__typeof__(to))p; \
        return (void *)mine; \
    }
    RES_TAKE("SetRenderTargets", res_set_targets, res_targets)
    RES_TAKE("SetViewport", res_set_viewport, res_viewport)
    RES_TAKE("SetViewports", res_set_viewports, res_viewports)
    for (u32 k = 0; k < RES_DRAWS; k++) RES_TAKE(res_draw_names[k], res_drawn[k], res_draw[k])
#undef RES_TAKE
    return p;
}
#endif
