// A Switch 2 game's own NVN, watched: the game draws through its SDK's driver (<folder>/native), and what it asks of the
// graphics processor goes by where this port can't see. A game was closed by the system between its twelfth second and
// its eighteenth with a black screen and no word (2026-11-24): to tell whether that follows its first work for the graphics
// processor, the driver's functions that hand work over (a queue's) and show a picture (a window's) are counted here as the game
// calls them, and with <folder>/nogpu there the lists of commands are never handed over and no picture is shown.
#ifdef __SWITCH2__
#include <stdio.h>

#include <string.h>

#include <switch.h>

#include "nx2.h"
#include "keep.h"
#include "patches.h"
#include "hhboost.h"
#include "spinlock.h"
void nx2_log(const char *fmt, ...);

typedef u64 (*Fn4)(u64, u64, u64, u64);
typedef void *(*Loader)(const char *);
typedef void *(*GetProc)(void *, const char *);

static GetProc real_get;
static int nogpu;
void nx2_log(const char *fmt, ...);
static void fps_present(u64 queue, u64 window, u64 index);
static void fps_window_made(u64 window, u64 builder);
typedef u64 (*Fn4)(u64, u64, u64, u64);
static void fps_after_present(u64 queue, u64 window, u64 index, Fn4 present);
extern int nx2_fps_view, nx2_overlay;
enum { WATCHED = 24 };
static struct {
    char name[56];
    Fn4 real;
    u32 calls;
    int held;  // (not done with <folder>/nogpu there)
    int shows;  // (it shows a picture: the game's pictures a second are said by these)
    u8 kind;    // (it makes or frees something: 1 a program of shaders, 2 a texture, 3 a pool of memory, 4 something else)
    u8 submits;  // (nvnQueueSubmitCommands)
} watched[WATCHED];
static u64 made_ticks[5], made_calls[5];  // (the time the driver took for each kind: the log's lines of loads)
static u64 frame_longest;                 // (the longest wait between two pictures since the meters last looked)
static void gpu_frame_begins(u64 queue);
static u32 watched_count;

// Each watched call, as it begins and as it ends, kept in a ring that netwatch.c sends to a computer: the call a thread was in when
// the game ended is the one with a beginning and no end.
struct nx2_nvn_mark nx2_nvn_ring[NX2_NVN_RING];
u32 nx2_nvn_ring_in;
static void mark(u32 k, u32 n, u32 phase, u64 a, u64 b, u64 r) {
    const u32 at = __atomic_fetch_add(&nx2_nvn_ring_in, 1, __ATOMIC_RELAXED) % NX2_NVN_RING;
    u64 tls;
    __asm__("mrs %0, tpidrro_el0" : "=r"(tls));
    nx2_nvn_ring[at] = (struct nx2_nvn_mark){.thread = tls, .a = a, .b = b, .r = r, .call = n, .what = (u16)k, .phase = (u16)phase};
}

static u64 called(u32 k, u64 a, u64 b, u64 c, u64 d) {
    const u32 n = __atomic_add_fetch(&watched[k].calls, 1, __ATOMIC_RELAXED);
    mark(k, n, 0, a, b, 0);
    // (how fast the game runs, in the log: the pictures it showed over each stretch of 256, a few hundred lines at most. A game
    // that is slow where another part of it is not says so here, with what else the log has of that moment.)
    // (and the longest wait between two pictures of the stretch: a game that stops for a moment now and then shows it here,
    // where the stretch's sum hides it)
    static u64 shown_last, shown_longest;
    if (watched[k].shows) {
        __atomic_add_fetch(&nx2_shown, 1, __ATOMIC_RELAXED);
        const u64 now = armGetSystemTick();
        if (shown_last && now - shown_last > shown_longest) shown_longest = now - shown_last;
        if (shown_last && now - shown_last > frame_longest) frame_longest = now - shown_last;
        shown_last = now;
    }
    if (watched[k].shows && !(n & 255)) {
        static u64 since;
        static u32 lines;
        const u64 now = armGetSystemTick();
        if (since && lines++ < 400) {
            const u64 ms = armTicksToNs(now - since) / 1000000;
            // (and how much of the memory for graphics in the program's name is in use, of what the started-over title has: a
            // game that ends as it loads a new place with this at its top ended for lack of it)
            u64 most = 0, held = 0;
            svcGetInfo(&most, 31, CUR_PROCESS_HANDLE, 0), svcGetInfo(&held, 32, CUR_PROCESS_HANDLE, 0);
            nx2_log("[nvn] 256 pictures shown in %u ms: %u a second, the longest wait between two %u ms; memory for graphics: %u of %u MB in use\n", ms, ms ? 256000 / ms : 0,
                    armTicksToNs(shown_longest) / 1000000, held >> 20, most >> 20);
            shown_longest = 0;
        }
        since = now;
    }
    if (n <= 6 || (n & (n - 1)) == 0)
        nx2_log("[nvn] %s, call %u (%x, %x, %x, %x)%s\n", watched[k].name, (u64)n, a, b, c, d, watched[k].held ? ": not done (<folder>/nogpu)" : "");
    if (!strcmp(watched[k].name, "nvnMemoryPoolInitialize") && nx2_ipclog) {
        const u64 *w = (const u64 *)b;
        nx2_log("[nvn] pool %u: builder %x %x %x %x %x %x\n", (u64)n, w[0], w[1], w[2], w[3], w[4], w[5]);
    }
    if (watched[k].held) return 0;
    // (<folder>/nvnlock: one watched call at a time, whichever thread makes it. A try: the game ended with two of them under way.)
    static u64 owner;
    static u32 depth;
    u64 me;
    __asm__("mrs %0, tpidrro_el0" : "=r"(me));
    if (nx2_nvnlock && __atomic_load_n(&owner, __ATOMIC_ACQUIRE) != me) {
        u64 none = 0;
        u32 spins = 0;
        while (!__atomic_compare_exchange_n(&owner, &none, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            none = 0;
            nx2_spin_backoff(&spins);
        }
    }
    if (nx2_nvnlock) depth++;
    if (nx2_overlay && watched[k].shows) fps_present(a, b, c);  // (the overlay: the counter, before the picture)
    if (nx2_overlay && watched[k].submits) gpu_frame_begins(a);
    const u64 t0 = watched[k].kind ? armGetSystemTick() : 0;
    const u64 r = watched[k].real(a, b, c, d);
    if (t0) {
        __atomic_add_fetch(&made_ticks[watched[k].kind], armGetSystemTick() - t0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&made_calls[watched[k].kind], 1, __ATOMIC_RELAXED);
    }
    if (nx2_overlay && watched[k].shows) fps_after_present(a, b, c, watched[k].real);  // (and its menu, when asked for)
    if (nx2_overlay && (r & 0xFF) && !strcmp(watched[k].name, "nvnWindowInitialize")) fps_window_made(a, b);
    if (nx2_nvnlock && !--depth) __atomic_store_n(&owner, 0, __ATOMIC_RELEASE);
    mark(k, n, 1, a, b, r);
    if (n <= 6) nx2_log("[nvn] %s, call %u: back (%x)\n", watched[k].name, (u64)n, r);
    // (the functions that make something answer whether they could: one that couldn't is always said, with what it was asked)
    if (!(r & 0xFF) && strstr(watched[k].name, "Initialize"))
        nx2_log("[nvn] %s, call %u, COULD NOT: (%x, %x, %x, %x) gave %x\n", watched[k].name, (u64)n, a, b, c, d, r);
    return r;
}
#define ENTRY(k) \
    static u64 entry##k(u64 a, u64 b, u64 c, u64 d) { return called(k, a, b, c, d); }
ENTRY(0) ENTRY(1) ENTRY(2) ENTRY(3) ENTRY(4) ENTRY(5) ENTRY(6) ENTRY(7) ENTRY(8) ENTRY(9) ENTRY(10) ENTRY(11)
ENTRY(12) ENTRY(13) ENTRY(14) ENTRY(15) ENTRY(16) ENTRY(17) ENTRY(18) ENTRY(19) ENTRY(20) ENTRY(21) ENTRY(22) ENTRY(23)
static const Fn4 entries[WATCHED] = {entry0,  entry1,  entry2,  entry3,  entry4,  entry5,  entry6,  entry7,  entry8,  entry9,  entry10, entry11,
                                     entry12, entry13, entry14, entry15, entry16, entry17, entry18, entry19, entry20, entry21, entry22, entry23};

static u64 set_textures(u64 b, u64 n, u64 t, u64 d);
static u64 set_device(u64 b, u64 dev, u64 c, u64 d);
typedef u64 (*FnN)(u64, u64, u64, u64, u64, u64);
static FnN real_set_textures, real_set_device, real_set_interval, real_set_crop;
static u64 set_crop(u64 window, u64 x, u64 y, u64 w, u64 h, u64 f);
#include "nvnres.h"
static u64 set_interval(u64 window, u64 interval, u64 c, u64 d);
static void *fps_device;
static int ov_top_first;  // (the game's windows have their origin at the upper left: a texture's first row is the screen's top)
static void *get_watched(void *device, const char *name) {
    void *p = real_get(device, name);
    if (device) fps_device = device;
    // (a game that loads its functions twice, the second time with the device and the getter the first round gave it: that
    // getter is this one again, or nothing of the second round is watched and the overlay never comes, 2026-12-13)
    if (p && !strcmp(name, "nvnDeviceGetProcAddress")) {
        static int said_getter;
        if (!said_getter++) nx2_log("[nvn] the game asks for nvnDeviceGetProcAddress itself: given this watcher's\n");
        return (void *)get_watched;
    }
    if (p && nx2_overlay && !strcmp(name, "nvnWindowBuilderSetTextures")) return real_set_textures = (FnN)p, (void *)set_textures;
    if (p && nx2_overlay && !strcmp(name, "nvnWindowSetPresentInterval")) return real_set_interval = (FnN)p, (void *)set_interval;
    if (p && nx2_overlay && !strcmp(name, "nvnWindowSetCrop")) return real_set_crop = (FnN)p, (void *)set_crop;
    if (p && nx2_overlay && (!strcmp(name, "nvnWindowBuilderSetDevice") || !strcmp(name, "nvnQueueBuilderSetDevice"))) {
        if (!real_set_device || real_set_device == (FnN)p) return real_set_device = (FnN)p, (void *)set_device;
    }
    // the queue's and the window's functions that take a few whole numbers or pointers, and nothing by value in a vector register
    if (nx2_overlay) p = res_watched(name, p);
    const int queue = !strncmp(name, "nvnQueue", 8), window = !strncmp(name, "nvnWindow", 9);
    // (and what is made of the game's own memory and data: a pool of memory, a texture, a buffer, a program of shaders)
    const int made = !strcmp(name, "nvnMemoryPoolInitialize") || !strcmp(name, "nvnTextureInitialize") || !strcmp(name, "nvnBufferInitialize") ||
                     !strcmp(name, "nvnProgramInitialize") || !strcmp(name, "nvnProgramSetShaders") || !strcmp(name, "nvnSamplerInitialize") ||
                     !strcmp(name, "nvnCommandBufferInitialize") || !strcmp(name, "nvnTextureFinalize") || !strcmp(name, "nvnMemoryPoolFinalize");
    if (!p || !(queue || window || made)) return p;
    const int work = !strcmp(name, "nvnQueueSubmitCommands") || !strcmp(name, "nvnQueuePresentTexture") || !strcmp(name, "nvnQueuePresentTextureSync") ||
                     !strcmp(name, "nvnQueueFlush") || !strcmp(name, "nvnQueueFinish") || !strcmp(name, "nvnQueueFenceSync") ||
                     !strcmp(name, "nvnQueueInitialize") || !strcmp(name, "nvnWindowInitialize") || !strcmp(name, "nvnWindowAcquireTexture") || made;
    static u32 said;
    if (!work) {
        if (said++ < 80) nx2_log("[nvn] the game asks for %s\n", name);
        return p;
    }
    for (u32 k = 0; k < watched_count; k++)
        if (!strcmp(watched[k].name, name)) return (void *)entries[k];
    if (watched_count >= WATCHED) return p;
    const u32 k = watched_count++;
    strncpy(watched[k].name, name, sizeof watched[k].name - 1);
    watched[k].real = (Fn4)p;
    watched[k].held = ((nogpu & 1) && !strcmp(name, "nvnQueueSubmitCommands")) || ((nogpu & 2) && !strncmp(name, "nvnQueuePresentTexture", 22));
    watched[k].shows = !strncmp(name, "nvnQueuePresentTexture", 22);
    watched[k].submits = !strcmp(name, "nvnQueueSubmitCommands");
    watched[k].kind = !strncmp(name, "nvnProgram", 10)                                          ? 1
                      : !strncmp(name, "nvnTexture", 10)                                        ? 2
                      : !strncmp(name, "nvnMemoryPool", 13)                                     ? 3
                      : made                                                                    ? 4
                                                                                                : 0;
    nx2_log("[nvn] the game asks for %s: watched%s\n", name, watched[k].held ? ", and not done (<folder>/nogpu)" : "");
    return (void *)entries[k];
}

static void *loader_watched(const char *name) {
    static Loader real;
    if (!real) real = (Loader)nx2_symbol("nvnBootstrapLoader");
    void *p = real ? real(name) : NULL;
    nx2_log("[nvn] the game's own driver is asked for %s: %p\n", name, (u64)p);
    if (p && !strcmp(name, "nvnDeviceGetProcAddress")) {
        real_get = (GetProc)p;
        return (void *)get_watched;
    }
    return p;
}


// ---------------------------------------------------------------- the loader's overlay: the pictures a second, and a menu
// Drawn with the game's own driver, as the game shows a picture. Images of this loader's, in a pool of memory of its own, are copied
// into the window's texture about to be shown, by lists of commands handed to the game's queue before the picture is. Only copies
// of a buffer to a texture: nothing of the game's state (its shaders, its targets) is touched.
// - The pictures a second (game.cfg fps=on, or the menu): a small image at the top left of what the screen shows of the texture
//   (the window's crop: a game that draws fewer pixels than the texture has shows only a part of it, scaled up).
// - The menu (its buttons, overlay_keys: Plus and Minus held two seconds, by default): the game is held in its call that shows a picture (its thread that draws waits
//   there, and a game's other threads wait for that one), and the menu is shown full screen through the game's own window, with
//   textures of that window taken in turn. The game sees nothing of the buttons pressed meanwhile: it isn't running.
// - The frame rate (the menu): the game's frames shown as soon as they are ready (present interval 0), at most 120 a second.
// game.cfg overlay=off leaves all of this out (and the memory it takes).
int nx2_fps_view, nx2_overlay = 1;
extern u64 nx2_hid_shmem;  // (svc.c: the game's controllers' shared memory, as its SDK maps it)
// The frame rate (the menu, or game.cfg framerate=unlocked/120): 0 the game's own; 1 unlocked (present interval 0, at most 120
// a second); 2 the same, and the game told of a 120 Hz screen (below: its waits for the display's vsync come twice as often).
int fps_unlock;
static int game_interval = 1;

// The button combinations that open the menu (menu.cfg's overlay_keys, or the game's game.cfg: "plus+minus/2,l+up+rstick/0"),
// each held for its own time first: 0 opens it at once. Read once on the loader's thread, before the game starts.
#define OV_COMBOS 8
static struct {
    u64 buttons;
    u64 wait_ticks;
    u64 held_since;
    int armed;  // (let go since it last opened the menu: a combo still held as the menu closes doesn't open it again)
} ov_combo[OV_COMBOS];
static int ov_combos;
static u64 ov_opened_by;  // (the buttons of the combination that opened the menu: let go before the menu takes a press)
static const struct {
    const char *name;
    u64 bit;
} ov_names[] = {{"a", HidNpadButton_A},         {"b", HidNpadButton_B},         {"x", HidNpadButton_X},         {"y", HidNpadButton_Y},
                {"l", HidNpadButton_L},         {"r", HidNpadButton_R},         {"zl", HidNpadButton_ZL},       {"zr", HidNpadButton_ZR},
                {"plus", HidNpadButton_Plus},   {"minus", HidNpadButton_Minus}, {"up", HidNpadButton_Up},       {"down", HidNpadButton_Down},
                {"left", HidNpadButton_Left},   {"right", HidNpadButton_Right}, {"lstick", HidNpadButton_StickL}, {"rstick", HidNpadButton_StickR}};
static int ov_combos_read(const char *text) {
    ov_combos = 0;
    const char *p = text;
    while (p && *p && ov_combos < OV_COMBOS) {
        u64 buttons = 0;
        int known = 1, wait = 0;
        char name[16];
        for (;;) {  // (names joined by "+")
            u32 n = 0;
            while (*p && *p != '+' && *p != '/' && *p != ',' && n < sizeof name - 1) name[n++] = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p), p++;
            name[n] = 0;
            u64 bit = 0;
            for (u32 k = 0; k < sizeof ov_names / sizeof ov_names[0]; k++)
                if (!strcmp(name, ov_names[k].name)) bit = ov_names[k].bit;
            if (!bit) known = 0;
            buttons |= bit;
            if (*p != '+') break;
            p++;
        }
        if (*p == '/') {
            p++;
            while (*p >= '0' && *p <= '9') wait = wait * 10 + (*p++ - '0');
        }
        while (*p && *p != ',') p++, known = 0;  // (anything else in it: not understood)
        if (*p == ',') p++;
        if (wait > 10) wait = 10;
        int twice = 0;
        for (int k = 0; k < ov_combos; k++) twice |= ov_combo[k].buttons == buttons;
        if (known && !twice && __builtin_popcountll(buttons) >= 2) {
            ov_combo[ov_combos].buttons = buttons, ov_combo[ov_combos].wait_ticks = (u64)wait * armGetSystemTickFreq();
            ov_combo[ov_combos].held_since = 0, ov_combo[ov_combos].armed = 1;
            ov_combos++;
        }
    }
    return ov_combos;
}
// (game.c: game.cfg's overlay_keys, else menu.cfg's, else the defaults; and what came of it, in the log)
void nx2_overlay_keys(const char *text, const char *from) {
    if (!text || !*text || !ov_combos_read(text)) {
        from = text && *text ? "the defaults (nothing understood in it)" : "the defaults";
        ov_combos_read("plus+minus/2,l+up+rstick/0");
    }
    char said[256];
    u32 at = 0;
    for (int k = 0; k < ov_combos && at < sizeof said - 40; k++) {
        if (k) said[at++] = ',', said[at++] = ' ';
        for (u32 j = 0, first = 1; j < sizeof ov_names / sizeof ov_names[0]; j++)
            if (ov_combo[k].buttons & ov_names[j].bit) {
                if (!first) said[at++] = '+';
                for (const char *c = ov_names[j].name; *c && at < sizeof said - 24;) said[at++] = *c++;
                first = 0;
            }
        const u32 secs = (u32)(ov_combo[k].wait_ticks / armGetSystemTickFreq());
        said[at++] = ' ';
        if (secs >= 10) said[at++] = (char)('0' + secs / 10);
        if (secs) said[at++] = (char)('0' + secs % 10);
        for (const char *c = secs ? " s" : "at once"; *c;) said[at++] = *c++;
    }
    said[at] = 0;
    nx2_log("[overlay] its menu opens with: %s (%s)\n", said, from);
}

static struct {
    u64 builder, window;
    u32 count;
    int pf;  // (how its pixels are laid out: 1 + one of OV_RGBA8 and the rest, 0 not looked at yet)
    u64 tex[8];
} fps_wins[4];
static u32 fps_wins_count;
static int res_window(u64 texture) {
    for (u32 k = 0; k < fps_wins_count; k++)
        for (u32 j = 0; j < fps_wins[k].count; j++)
            if (fps_wins[k].tex[j] == texture) return 1;
    return 0;
}
static u64 set_textures(u64 b, u64 n, u64 t, u64 d) {
    if (n && n <= 8 && t) {
        u32 k = 0;
        while (k < fps_wins_count && fps_wins[k].builder != b) k++;
        if (k == fps_wins_count && k < 4) fps_wins_count++;
        if (k < 4) {
            fps_wins[k].builder = b, fps_wins[k].window = 0, fps_wins[k].count = (u32)n, fps_wins[k].pf = 0;
            for (u32 j = 0; j < n; j++) fps_wins[k].tex[j] = ((const u64 *)t)[j];
        }
    }
    return real_set_textures(b, n, t, d, 0, 0);
}
static u64 set_device(u64 b, u64 dev, u64 c, u64 d) {
    if (dev) fps_device = (void *)dev;
    return real_set_device(b, dev, c, d, 0, 0);
}
static u64 set_interval(u64 window, u64 interval, u64 c, u64 d) {  // (the game's own figure, kept; 0 while the frame rate is unlocked)
    game_interval = (int)interval;
    return real_set_interval(window, fps_unlock ? 0 : interval, c, d, 0, 0);
}
// The crop each window was given by the game (nvnWindowGetCrop told the whole texture in handheld, where a game showed 1280x720 of
// its 1920x1080: the menu was seen cut and the counter not at all, 2026-12-12)
static struct {
    u64 window;
    s32 r[4];
} crops[4];
int nx2_mode_forced;  // 0 the console's own, 1 handheld, 2 docked
static s32 layer_crop[4];  // (the game's own layer crop, x y w h: 0 0 0 0 none seen)
static int fsr_holds(u64 window);
static u64 set_crop(u64 window, u64 x, u64 y, u64 w, u64 h, u64 f) {
    u32 k = 0;
    while (k < 4 && crops[k].window && crops[k].window != window) k++;
    if (k < 4) {
        const s32 r[4] = {(s32)x, (s32)y, (s32)w, (s32)h};
        static u32 says;
        if (memcmp(crops[k].r, r, sizeof r) && says++ < 24) nx2_log("[overlay] the game crops its window %x to %ux%u from %u,%u\n", window, w, h, x, y);
        crops[k].window = window, memcpy(crops[k].r, r, sizeof r);
    }
    if (fsr_holds(window)) return 0;  // (FSR's picture fills the texture: the game's crop is kept for when it is off)
    return real_set_crop(window, x, y, w, h, f);
}
static void fps_window_made(u64 window, u64 builder) {
    int known = 0;
    for (u32 k = 0; k < fps_wins_count; k++)
        if (fps_wins[k].builder == builder) fps_wins[k].window = window, known = 1;
    if (known || !real_get || !fps_device) return;
    // (a builder whose textures weren't set through this: a copy the game made of another. The newer drivers tell them)
    const FnN how_many = (FnN)real_get(fps_device, "nvnWindowBuilderGetNumTextures"), one = (FnN)real_get(fps_device, "nvnWindowBuilderGetTexture");
    const u32 n = how_many && one ? (u32)how_many(builder, 0, 0, 0, 0, 0) : 0;
    nx2_log("[overlay] the window's textures weren't seen as they were set: its builder tells of %u\n", (u64)n);
    if (!n || n > 8) return;
    u32 k = 0;
    while (k < fps_wins_count && fps_wins[k].window != window) k++;
    if (k == fps_wins_count && k < 4) fps_wins_count++;
    if (k == 4) return;
    fps_wins[k].builder = builder, fps_wins[k].window = window, fps_wins[k].count = n, fps_wins[k].pf = 0;
    for (u32 j = 0; j < n; j++) fps_wins[k].tex[j] = one(builder, j, 0, 0, 0, 0);
}

// The pool: lists of commands (two halves, used in turn), the lists that time the graphics processor and its timestamps, the menu's
// image (as big as a 1080p screen), and the panel's two images (drawn in turn on the loader's thread, log.c, twice a second).
enum { OV_HALF = 64 << 10, OV_MARK_AT = 128 << 10, OV_MARK_SIZE = 16 << 10, OV_REPORT_AT = 160 << 10, OV_MENU_AT = 256 << 10, FPS_CTRL = 16 << 10 };
enum { MENU_MAX_W = 1920, MENU_MAX_H = 1080, OV_RECORDS = 48 };
enum { OV_HUD_AT = OV_MENU_AT + MENU_MAX_W * MENU_MAX_H * 4, HUD_BYTES = 0xA0000, HUD_MAX_W = 464, HUD_MAX_H = 352 };
// (the see-through panel: three images blended for it, in this pool; and three of the frame's pixels under it, read back into a pool
// of their own after this one, cached for the processor)
enum { OV_UPL_AT = OV_HUD_AT + 2 * HUD_BYTES, OV_RB_AT = OV_UPL_AT + 3 * HUD_BYTES, OV_STAMP_AT = OV_REPORT_AT + 0x1000 };
_Static_assert(OV_RB_AT + 3 * HUD_BYTES <= NX2_OVERLAY_POOL, "the overlay's pool");
_Static_assert(HUD_MAX_W * HUD_MAX_H * 4 <= HUD_BYTES, "the panel's image");
typedef u64 (*Fn8)(u64, u64, u64, u64, u64, u64, u64, u64);
static struct {
    int state;  // 0 not yet, 1 ready, -1 given up
    u8 pool[512] __attribute__((aligned(16)));
    u8 builder[512] __attribute__((aligned(16)));
    u8 cmd[512] __attribute__((aligned(16)));
    u8 sync[512] __attribute__((aligned(16)));
    int sync_made;
    u8 *storage;
    u64 gpu;  // the pool's address for the graphics processor
    u8 control[2][FPS_CTRL] __attribute__((aligned(16)));
    u32 half, used;  // (the half of the command memory being filled, and how many lists were made in it)
    u64 hud_handle[4][8][2];
    s32 hud_at[4][8][2][4];  // (where each texture's list puts each of the panel's images, and their size)
    FnN copy, begin, end, submit, height, width, crop, cb_cmd, cb_ctrl, acquire, sync_init, sync_wait, interval, report, ts_ns, cmd_free, ctrl_free;
    FnN to_buffer, fence, flush, tex_format;
    u8 rbpool[512] __attribute__((aligned(16)));  // (the see-through panel's pool: the frame's pixels read back)
    u64 rbgpu;
    int rb_ok;
    u8 fsync[512] __attribute__((aligned(16)));  // (the menu: its copy done before its image is drawn again)
    int fsync_made, fenced;
    u32 last_figure;
    // the graphics processor's time for the game's frames: a timestamp before the first list of a frame and one before its picture
    u8 mcmd[512] __attribute__((aligned(16)));
    u8 mctrl[8 << 10] __attribute__((aligned(16)));
    u64 mark[4][2];  // (the lists that write them, made once: four frames in turn)
    int gpu_on, gstarted;
    u32 gslot;
    u8 gpending[4];
    u64 gpu_queue;
    u64 since, frames, held_since, last_present;
    int interval_now, want_menu;
    int asked_120;     // (the display service told 120 Hz is welcome: -1 never told)
    int vrr_sent;      // (the variable refresh told to the display service: 0 nothing told, as nx2_vrr)
    u64 recheck_at;    // (when the screen's refresh rate is asked again, after a wish: 0 none)
} fps = {.interval_now = -1, .asked_120 = -1};
int nx2_vrr;  // variable refresh: 0 as the game's compat code left it, 1 on, 2 off
#ifdef __SWITCH2__
extern u32 nx2_vi2_session;
extern u64 nx2_vi2_compat_allowed;
extern int nx2_vi2_compat_said;
u32 nx2_vi2_set(u64 allowed, u64 mask, u32 *hz, int *vrr);
u32 nx2_vi2_refresh(int *vrr);
#endif
static u32 screen_hz;  // (the screen's refresh rate as the display service last said it: 0 not known)
static int screen_vrr;
int nx2_gputime = 1;  // (game.cfg gputime=off: the graphics processor isn't timed)

void nx2_log_settle(void);  // (log.c: waits for the writer thread; nx2_log_flush uses the C library, never on a game thread)
#define STEP(what) (nx2_log("[overlay] %s\n", what), nx2_log_settle())  // (said and written before a first step: to find one that ends the game)
static void fps_setup(void) {
    void *dev = fps_device;
    nx2_log("[overlay] made at the first picture: the device %p\n", (u64)dev), nx2_log_settle();
    if (!dev || !real_get) return;
#define PROC(n) ((FnN)real_get(dev, n))
    const FnN pb_defaults = PROC("nvnMemoryPoolBuilderSetDefaults"), pb_device = PROC("nvnMemoryPoolBuilderSetDevice"),
              pb_storage = PROC("nvnMemoryPoolBuilderSetStorage"), pb_flags = PROC("nvnMemoryPoolBuilderSetFlags"),
              pool_init = PROC("nvnMemoryPoolInitialize"), pool_addr = PROC("nvnMemoryPoolGetBufferAddress"),
              cb_init = PROC("nvnCommandBufferInitialize");
    fps.cb_cmd = PROC("nvnCommandBufferAddCommandMemory"), fps.cb_ctrl = PROC("nvnCommandBufferAddControlMemory");
    fps.copy = PROC("nvnCommandBufferCopyBufferToTexture"), fps.begin = PROC("nvnCommandBufferBeginRecording");
    fps.height = PROC("nvnTextureGetHeight"), fps.width = PROC("nvnTextureGetWidth"), fps.crop = PROC("nvnWindowGetCrop");
    fps.end = PROC("nvnCommandBufferEndRecording"), fps.submit = PROC("nvnQueueSubmitCommands");
    fps.acquire = PROC("nvnWindowAcquireTexture"), fps.sync_init = PROC("nvnSyncInitialize"), fps.sync_wait = PROC("nvnSyncWait");
    fps.interval = real_set_interval ? real_set_interval : PROC("nvnWindowSetPresentInterval");
    fps.report = PROC("nvnCommandBufferReportCounter"), fps.ts_ns = PROC("nvnDeviceGetTimestampInNanoseconds");
    fps.cmd_free = PROC("nvnCommandBufferGetCommandMemoryFree"), fps.ctrl_free = PROC("nvnCommandBufferGetControlMemoryFree");
    fps.to_buffer = PROC("nvnCommandBufferCopyTextureToBuffer"), fps.fence = PROC("nvnQueueFenceSync"), fps.flush = PROC("nvnQueueFlush");
    fps.tex_format = PROC("nvnTextureGetFormat");
    // (the window's origin: a texture's first row is the screen's bottom by default, its top when the game asked for the upper
    // left; a game that did drew the panel and the menu upside down, 2026-12-13)
    const FnN origin = PROC("nvnDeviceGetWindowOriginMode");
    ov_top_first = origin && (origin((u64)dev, 0, 0, 0, 0, 0) & 0xFF) == 1;
    nx2_log("[overlay] the window's origin: %s\n", !origin ? "not told (the lower left)" : ov_top_first ? "the upper left" : "the lower left");
#undef PROC
    fps.state = -1;
    if (!pb_defaults || !pb_device || !pb_storage || !pb_flags || !pool_init || !pool_addr || !cb_init || !fps.cb_cmd || !fps.cb_ctrl || !fps.copy ||
        !fps.begin || !fps.end || !fps.submit || !fps.height || !fps.width) {
        nx2_log("[overlay] the game's driver lacks a function the overlay needs: no overlay\n");
        return;
    }
    // (taken when the game was opened, on the loader's thread: nothing of the C library on a game's thread, whose thread-local
    // data is its SDK's; aligned_alloc here ended the game at its first picture, 2026-12-12)
    extern u8 *nx2_fps_storage;
    fps.storage = nx2_fps_storage;
    if (!fps.storage) {
        nx2_log("[overlay] no memory for the overlay's pool\n");
        return;
    }
    memset(fps.storage, 0, OV_MENU_AT);
    STEP("the pool");
    pb_defaults((u64)fps.builder, 0, 0, 0, 0, 0);
    pb_device((u64)fps.builder, (u64)dev, 0, 0, 0, 0);
    pb_storage((u64)fps.builder, (u64)fps.storage, OV_RB_AT, 0, 0, 0);
    pb_flags((u64)fps.builder, 0x2 | 0x20, 0, 0, 0, 0);  // (the processor's writes uncached, the graphics processor's reads cached)
    if (!(pool_init((u64)fps.pool, (u64)fps.builder, 0, 0, 0, 0) & 0xFF)) {
        nx2_log("[overlay] the overlay's pool of memory couldn't be made\n");
        return;
    }
    fps.gpu = pool_addr((u64)fps.pool, 0, 0, 0, 0, 0);
    // (the see-through panel's: the frame's pixels under the panel read back into it, read by the processor through its cache)
    if (fps.to_buffer && fps.report) {
        pb_defaults((u64)fps.builder, 0, 0, 0, 0, 0);
        pb_device((u64)fps.builder, (u64)dev, 0, 0, 0, 0);
        pb_storage((u64)fps.builder, (u64)(fps.storage + OV_RB_AT), 3 * HUD_BYTES, 0, 0, 0);
        pb_flags((u64)fps.builder, 0x4 | 0x20, 0, 0, 0, 0);  // (the processor's reads cached, the graphics processor's too)
        fps.rb_ok = (pool_init((u64)fps.rbpool, (u64)fps.builder, 0, 0, 0, 0) & 0xFF) != 0;
        if (fps.rb_ok) fps.rbgpu = pool_addr((u64)fps.rbpool, 0, 0, 0, 0, 0);
    }
    nx2_log("[overlay] the see-through panel: %s\n", fps.rb_ok ? "possible" : "not possible (the driver lacks a function, or its pool couldn't be made)");
    STEP("the list of commands");
    if (!(cb_init((u64)fps.cmd, (u64)dev, 0, 0, 0, 0) & 0xFF)) {
        nx2_log("[overlay] the overlay's list of commands couldn't be made\n");
        return;
    }
    fps.cb_cmd((u64)fps.cmd, (u64)fps.pool, 0, OV_HALF, 0, 0);
    fps.cb_ctrl((u64)fps.cmd, (u64)fps.control[0], FPS_CTRL, 0, 0, 0);
    // (the lists that time the graphics processor: a timestamp each, written into the pool; made once, in a list of their own)
    if (nx2_gputime && fps.report && fps.ts_ns) {
        STEP("the timestamps");
        memset(fps.storage + OV_REPORT_AT, 0, 4 * 32);
        int ok = (cb_init((u64)fps.mcmd, (u64)dev, 0, 0, 0, 0) & 0xFF) != 0;
        if (ok) {
            fps.cb_cmd((u64)fps.mcmd, (u64)fps.pool, OV_MARK_AT, OV_MARK_SIZE, 0, 0);
            fps.cb_ctrl((u64)fps.mcmd, (u64)fps.mctrl, sizeof fps.mctrl, 0, 0, 0);
        }
        for (u32 k = 0; k < 8 && ok; k++) {
            fps.begin((u64)fps.mcmd, 0, 0, 0, 0, 0);
            fps.report((u64)fps.mcmd, 0, fps.gpu + OV_REPORT_AT + k * 16, 0, 0, 0);  // (NVN_COUNTER_TYPE_TIMESTAMP)
            fps.mark[k / 2][k % 2] = fps.end((u64)fps.mcmd, 0, 0, 0, 0, 0);
            ok = fps.mark[k / 2][k % 2] != 0;
        }
        fps.gpu_on = ok;
        nx2_log("[overlay] the graphics processor's time for each frame: %s\n", ok ? "measured" : "not measured (its lists couldn't be made)");
    } else
        nx2_log("[overlay] the graphics processor's time for each frame: not measured (%s)\n", nx2_gputime ? "the driver lacks a function" : "game.cfg gputime=off");
    fps.state = 1;
    nx2_log("[overlay] ready (the pool at %x): Plus and Minus held two seconds open its menu%s\n", fps.gpu,
            nx2_fps_view ? "; the pictures a second are shown (game.cfg: fps=on)" : "");
}

// (the first list of a frame for the queue that shows pictures: a timestamp before it. The one of four frames before is read here.)
static void gpu_read(u32 s) {
    u8 *r = fps.storage + OV_REPORT_AT + s * 32;
    const u64 raw0 = *(volatile u64 *)(r + 8), raw1 = *(volatile u64 *)(r + 24);
    if (raw0 && raw1) {
        const u64 a = fps.ts_ns((u64)fps_device, (u64)r, 0, 0, 0, 0), b = fps.ts_ns((u64)fps_device, (u64)(r + 16), 0, 0, 0, 0);
        extern u64 nx2_gpu_busy_ns, nx2_gpu_frames;
        if (b > a && b - a < 1000000000ull) {
            __atomic_add_fetch(&nx2_gpu_busy_ns, b - a, __ATOMIC_RELAXED);
            __atomic_add_fetch(&nx2_gpu_frames, 1, __ATOMIC_RELAXED);
        }
    }
    memset(r, 0, 32);
    fps.gpending[s] = 0;
}
static void gpu_frame_begins(u64 queue) {
    extern int nx2_show, nx2_panel;
    if (fps.state != 1 || !fps.gpu_on || queue != fps.gpu_queue || fps.gstarted || !nx2_panel || !(nx2_show & 4)) return;  // (only while the panel shows it)
    const u32 s = fps.gslot;
    if (fps.gpending[s]) gpu_read(s);
    fps.submit(queue, 1, (u64)&fps.mark[s][0], 0, 0, 0);
    fps.gstarted = 1;
}
static void gpu_frame_ends(u64 queue) {
    if (!fps.gpu_on) return;
    if (!fps.gpu_queue) fps.gpu_queue = queue;
    if (queue != fps.gpu_queue || !fps.gstarted) return;
    fps.submit(queue, 1, (u64)&fps.mark[fps.gslot][1], 0, 0, 0);
    fps.gpending[fps.gslot] = 1, fps.gslot = (fps.gslot + 1) & 3, fps.gstarted = 0;
}

// A list of commands that copies an image of the pool into a texture. The command memory's halves are used in turn: a half is
// given again only after the other has had its lists, long after the graphics processor is done with them.
static u64 ov_record_list(u64 tex, const s32 (*regions)[6], const u64 *offsets, int n);
static u64 ov_record(u64 tex, const s32 *region, u64 offset) { return ov_record_list(tex, (const s32 (*)[6])region, &offset, 1); }
// (n regions of the texture, each from its own place in the pool, in one list of commands)
static void ov_begin(void) {
    const int low = fps.cmd_free && fps.ctrl_free &&
                    (fps.cmd_free((u64)fps.cmd, 0, 0, 0, 0, 0) < (24u << 10) || fps.ctrl_free((u64)fps.cmd, 0, 0, 0, 0, 0) < (4u << 10));
    if (fps.used >= OV_RECORDS || low) {
        fps.half ^= 1, fps.used = 0;
        fps.cb_cmd((u64)fps.cmd, (u64)fps.pool, fps.half * OV_HALF, OV_HALF, 0, 0);
        fps.cb_ctrl((u64)fps.cmd, (u64)fps.control[fps.half], FPS_CTRL, 0, 0, 0);
        memset(fps.hud_handle, 0, sizeof fps.hud_handle);
    }
    fps.used++;
    fps.begin((u64)fps.cmd, 0, 0, 0, 0, 0);
}
static u64 ov_record_list(u64 tex, const s32 (*regions)[6], const u64 *offsets, int n) {
    ov_begin();
    for (int k = 0; k < n; k++) fps.copy((u64)fps.cmd, fps.gpu + offsets[k], tex, 0, (u64)regions[k], 0);
    return fps.end((u64)fps.cmd, 0, 0, 0, 0, 0);
}

// What the screen shows of a window's texture: its crop, or all of it. (A texture's first row is the screen's bottom, or its top
// when the game set the upper left as the origin.)
static void ov_game_visible(u64 window, u64 tex, s32 v[4]) {
    const s32 tw = (s32)fps.width(tex, 0, 0, 0, 0, 0), th = (s32)fps.height(tex, 0, 0, 0, 0, 0);
    s32 r[4] = {0, 0, 0, 0};
    u32 k = 0;
    while (k < 4 && crops[k].window != window) k++;
    if (k < 4) memcpy(r, crops[k].r, sizeof r);  // (what the game set)
    else if (fps.crop) fps.crop(window, (u64)r, 0, 0, 0, 0);
    const int whole = r[2] <= 0 || r[3] <= 0 || r[0] < 0 || r[1] < 0 || r[0] + r[2] > tw || r[1] + r[3] > th;
    v[0] = whole ? 0 : r[0], v[1] = whole ? 0 : r[1], v[2] = whole ? tw : r[2], v[3] = whole ? th : r[3];
    // (a Switch game under compat, in handheld, with no crop of its own seen: it draws the Switch's handheld 1280x720 at the bottom
    // left of a 1920x1080 texture, and that is what the screen shows; nvnWindowGetCrop told the whole texture, 2026-12-12)
    // (the game's own nn::vi::SetLayerCrop first, when it set one inside the texture: it follows the mode the game was told)
    extern int nx2_compat, nx2_handheld;
    const s32 *lc = layer_crop;
    const int layer = k == 4 && lc[2] > 0 && lc[3] > 0 && lc[0] >= 0 && lc[1] >= 0 && lc[0] + lc[2] <= tw && lc[1] + lc[3] <= th;
    if (layer) memcpy(v, lc, sizeof layer_crop);
    const int handheld = nx2_mode_forced ? nx2_mode_forced == 1 : nx2_handheld == 1;
    if (!layer && k == 4 && nx2_compat && handheld && v[0] == 0 && v[1] == 0 && v[2] == 1920 && v[3] == 1080) v[2] = 1280, v[3] = 720;
    static s32 said[4], says;
    if (memcmp(said, v, sizeof said) && says < 40) {
        says++, memcpy(said, v, sizeof said);
        nx2_log("[overlay] the screen shows %ux%u of the texture (%ux%u) from %u,%u%s\n", (u64)v[2], (u64)v[3], (u64)tw, (u64)th, (u64)v[0],
                (u64)v[1], whole ? "" : k < 4 ? " (the crop the game set)" : " (the window's crop)");
    }
}

// The overlay's pixels are drawn as 8 bits a colour, red first, and copied as they are into the window's textures: in a window of
// 10 bits a colour (a Switch 2 game that can show HDR) the panel and the menu came out bright blue (2026-12-13). Each pixel is given
// in the window's own layout. In an HDR picture (PQ) the colours are put where an SDR white of 250 nits goes.
enum { OV_RGBA8, OV_BGRA8, OV_RGB10A2, OV_PQ10A2, OV_NO_FORMAT };
static int ov_pf, ov_hdr;  // (the layout of the window shown; the HDR encoding the game gave its layer: 0 none)
static const u16 pq10[256] = {
    0, 57, 76, 89, 100, 109, 116, 123, 129, 134, 139, 144, 149, 154, 158, 163, 167, 172, 176, 180,
    184, 189, 193, 197, 201, 205, 208, 212, 216, 220, 223, 227, 231, 234, 238, 241, 245, 248, 251, 255,
    258, 261, 264, 267, 271, 274, 277, 280, 283, 286, 289, 292, 294, 297, 300, 303, 306, 308, 311, 314,
    317, 319, 322, 324, 327, 330, 332, 335, 337, 340, 342, 344, 347, 349, 352, 354, 356, 359, 361, 363,
    365, 368, 370, 372, 374, 377, 379, 381, 383, 385, 387, 389, 391, 393, 395, 398, 400, 402, 404, 406,
    407, 409, 411, 413, 415, 417, 419, 421, 423, 425, 426, 428, 430, 432, 434, 436, 437, 439, 441, 443,
    444, 446, 448, 449, 451, 453, 455, 456, 458, 460, 461, 463, 464, 466, 468, 469, 471, 472, 474, 476,
    477, 479, 480, 482, 483, 485, 486, 488, 489, 491, 492, 494, 495, 497, 498, 499, 501, 502, 504, 505,
    507, 508, 509, 511, 512, 513, 515, 516, 518, 519, 520, 522, 523, 524, 526, 527, 528, 530, 531, 532,
    533, 535, 536, 537, 538, 540, 541, 542, 543, 545, 546, 547, 548, 550, 551, 552, 553, 554, 556, 557,
    558, 559, 560, 561, 563, 564, 565, 566, 567, 568, 569, 571, 572, 573, 574, 575, 576, 577, 578, 579,
    581, 582, 583, 584, 585, 586, 587, 588, 589, 590, 591, 592, 593, 594, 595, 596, 598, 599, 600, 601,
    602, 603, 604, 605, 606, 607, 608, 609, 610, 611, 612, 613, 614, 614, 615, 616,
};
static u32 px_to(u32 c, int pf) {
    const u32 r = c & 255, g = c >> 8 & 255, b = c >> 16 & 255;
    if (pf == OV_BGRA8) return (c & 0xFF00FF00u) | r << 16 | b;
    if (pf == OV_RGB10A2) return 0xC0000000u | (b << 2 | b >> 6) << 20 | (g << 2 | g >> 6) << 10 | (r << 2 | r >> 6);
    if (pf == OV_PQ10A2) return 0xC0000000u | (u32)pq10[b] << 20 | (u32)pq10[g] << 10 | pq10[r];
    return c;
}
static u32 px_from(u32 c, int pf) {  // (a pixel of the game's, as 8 bits a colour, red first)
    if (pf == OV_BGRA8) return (c & 0xFF00FF00u) | (c & 255) << 16 | (c >> 16 & 255);
    if (pf == OV_RGB10A2) return 0xFF000000u | (c >> 22 & 255) << 16 | (c >> 12 & 255) << 8 | (c >> 2 & 255);
    if (pf == OV_PQ10A2) {
        u32 o = 0xFF000000u;
        for (int k = 0; k < 3; k++) {
            const u32 v = c >> (k * 10) & 1023;
            u32 lo = 0, hi = 255;
            while (lo < hi) {
                const u32 m = (lo + hi) / 2;
                if (pq10[m] < v) lo = m + 1;
                else hi = m;
            }
            o |= lo << (k * 8);
        }
        return o;
    }
    return c;
}
static int ov_format(u32 w, u64 tex) {
    if (!fps_wins[w].pf || (fps_wins[w].pf - 1 >= OV_RGB10A2 && fps_wins[w].pf - 1 <= OV_PQ10A2 && (fps_wins[w].pf - 1 == OV_PQ10A2) != (ov_hdr != 0))) {
        const u32 f = fps.tex_format ? (u32)fps.tex_format(tex, 0, 0, 0, 0, 0) : 0x25;
        const int pf = f == 0x3D ? (ov_hdr ? OV_PQ10A2 : OV_RGB10A2) : f >= 0x99 && f <= 0x9C ? OV_BGRA8 : f == 0x25 || f == 0x37 || f == 0x38 || f == 0x6D ? OV_RGBA8 : OV_NO_FORMAT;
        fps_wins[w].pf = pf + 1;
        static const char *const is[] = {"8 bits a colour", "8 bits a colour, blue first", "10 bits a colour", "10 bits a colour, HDR", "not one the overlay can draw in: no panel and no menu"};
        nx2_log("[overlay] the window's texture format %x: %s\n", (u64)f, is[pf]);
    }
    return fps_wins[w].pf - 1;
}

#include "nvnfsr.h"
// ... with FSR's larger picture in place of the game's: all of the texture
static void ov_visible(u64 window, u64 tex, s32 v[4]) {
    ov_game_visible(window, tex, v);
    for (u32 w = 0; w < fps_wins_count; w++)
        if (fps_wins[w].window == window && fsr.full[w])
            v[0] = v[1] = 0, v[2] = (s32)fps.width(tex, 0, 0, 0, 0, 0), v[3] = (s32)fps.height(tex, 0, 0, 0, 0, 0);
}

#include "nvnbig.h"
// The game's controllers, read from its own shared memory with hid (read only): the buttons of every controller connected.
static u64 ov_buttons(void) {
    const u64 at = __atomic_load_n(&nx2_hid_shmem, __ATOMIC_RELAXED);
    if (!at) return 0;
    const HidSharedMemory *m = (const HidSharedMemory *)at;
    u64 b = 0;
    for (int i = 0; i < 10; i++) {
        const HidNpadInternalState *s = &m->npad.entries[i].internal_state;
        const HidNpadCommonLifo *l[3] = {&s->full_key_lifo, &s->handheld_lifo, &s->joy_dual_lifo};
        for (int j = 0; j < 3; j++) {
            const u64 tail = l[j]->header.tail;
            if (!l[j]->header.count || tail >= 17) continue;
            const HidNpadCommonState *st = &l[j]->storage[tail].state;
            if (st->attributes & HidNpadAttribute_IsConnected) b |= st->buttons;
        }
    }
    static int said;
    if (b && !said++) nx2_log("[overlay] the controllers are read (buttons %x)\n", b);
    return b;
}

// ---- the menu, drawn by the processor into the pool: the look of the console's settings (dark), in 720ths of the screen's height
extern const u8 nx2_font[];  // tools/font.py's atlas (font.s): 24x36 cells, 16 a row, from character 32
typedef struct {
    u32 *px;
    s32 w, h;
    float s;  // pixels for one 720th of the height
    int pf;   // the pixels' layout (px_to)
} Canvas;
#define RGB(r, g, b) (0xFF000000u | (u32)(b) << 16 | (u32)(g) << 8 | (u32)(r))
static const u32 C_BACK = RGB(45, 45, 45), C_ROW = RGB(52, 52, 52), C_LINE = RGB(78, 78, 78), C_HEAD = RGB(105, 105, 105), C_TEXT = RGB(255, 255, 255),
                 C_DIM = RGB(170, 170, 170), C_ACCENT = RGB(0, 200, 230), C_RED = RGB(200, 40, 35), C_WARN = RGB(255, 90, 80);
static u32 mix(u32 a, u32 b, u32 t) {  // (a toward b by t of 255, alpha too)
    u32 o = 0;
    for (int sh = 0; sh < 32; sh += 8) o |= ((((a >> sh) & 255) * (255 - t) + ((b >> sh) & 255) * t) / 255) << sh;
    return o;
}
static void fill(Canvas *c, float x, float y, float w, float h, u32 col) {
    s32 x0 = (s32)(x * c->s + 0.5f), y0 = (s32)(y * c->s + 0.5f), x1 = (s32)((x + w) * c->s + 0.5f), y1 = (s32)((y + h) * c->s + 0.5f);
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    col = px_to(col, c->pf);
    for (s32 y = y0; y < y1; y++) {
        u32 *row = c->px + (u64)(ov_top_first ? y : c->h - 1 - y) * c->w;
        for (s32 x = x0; x < x1; x++) row[x] = col;
    }
}
static void frame(Canvas *c, float x, float y, float w, float h, float t, u32 col) {
    fill(c, x, y, w, t, col), fill(c, x, y + h - t, w, t, col), fill(c, x, y, t, h, col), fill(c, x + w - t, y, t, h, col);
}
static float text_w(const char *s, float size) {
    float w = 0;
    for (; *s; s++) {
        const u32 ch = (u8)*s < 32 ? 0 : (u8)*s - 32;
        if (ch < 224) w += nx2_font[8 + ch] * size / 36.0f;
    }
    return w;
}
// text with its top at y, `size` the character cell's height, over `under` (a known colour: nothing is read back)
static void text(Canvas *c, float x, float y, float size, const char *s, u32 col, u32 under) {
    const u16 aw = 384;
    const u8 *atlas = nx2_font + 8 + 224;
    const float k = size / 36.0f * c->s;  // (pixels for one of the atlas's)
    float px = x * c->s;
    const s32 py = (s32)(y * c->s);
    const s32 gw = (s32)(24 * k + 1), gh = (s32)(36 * k + 1);
    for (; *s; s++) {
        const u32 ch = (u8)*s < 32 ? 0 : (u8)*s - 32;
        if (ch >= 224) continue;
        const u32 cx = ch % 16 * 24, cy = ch / 16 * 36;
        for (s32 dy = 0; dy < gh; dy++) {
            const s32 Y = py + dy;
            if (Y < 0 || Y >= c->h) continue;
            const float v = dy / k - 0.5f;
            const s32 v0 = (s32)(v < 0 ? -1 : v);
            const float fv = v - v0;
            u32 *row = c->px + (u64)(ov_top_first ? Y : c->h - 1 - Y) * c->w;
            for (s32 dx = 0; dx < gw; dx++) {
                const s32 X = (s32)px + dx;
                if (X < 0 || X >= c->w) continue;
                const float u = dx / k - 0.5f;
                const s32 u0 = (s32)(u < 0 ? -1 : u);
                const float fu = u - u0;
                float a = 0;
                for (int j = 0; j < 2; j++)
                    for (int i = 0; i < 2; i++) {
                        const s32 U = u0 + i, V = v0 + j;
                        if (U < 0 || V < 0 || U >= 24 || V >= 36) continue;
                        a += atlas[(cy + V) * aw + cx + U] * (i ? fu : 1 - fu) * (j ? fv : 1 - fv);
                    }
                if (a >= 4) row[X] = px_to(mix(under, col, a > 255 ? 255 : (u32)a), c->pf);
            }
        }
        px += nx2_font[8 + ch] * k;
    }
}
static void disc(Canvas *c, float cx, float cy, float r, u32 col, u32 under) {
    const float X = cx * c->s, Y = cy * c->s, R = r * c->s;
    for (s32 y = (s32)(Y - R - 1); y <= (s32)(Y + R + 1); y++) {
        if (y < 0 || y >= c->h) continue;
        u32 *row = c->px + (u64)(ov_top_first ? y : c->h - 1 - y) * c->w;
        for (s32 x = (s32)(X - R - 1); x <= (s32)(X + R + 1); x++) {
            if (x < 0 || x >= c->w) continue;
            const float dx = x + 0.5f - X, dy = y + 0.5f - Y;
            float d2 = dx * dx + dy * dy, e = R + 0.5f;
            if (d2 >= e * e) continue;
            // (a pixel's coverage at the edge, roughly)
            float over = R + 0.5f - __builtin_sqrtf(d2);
            row[x] = px_to(over >= 1 ? col : mix(under, col, (u32)(over * 255)), c->pf);
        }
    }
}
static void toggle(Canvas *c, float right, float y, int on, u32 under) {  // a switch, its right edge at `right`, 32 high from y
    const float w = 60, h = 32, r = h / 2, x = right - w;
    const u32 col = on ? C_ACCENT : RGB(92, 92, 92);
    disc(c, x + r, y + r, r, col, under), disc(c, x + w - r, y + r, r, col, under);
    fill(c, x + r, y, w - 2 * r, h, col);
    disc(c, on ? x + w - r : x + r, y + r, r - 4, C_TEXT, col);
}
static void button(Canvas *c, float right, float y, const char *letter, const char *label) {  // a hint at the bottom: a round button and its word
    const float lw = text_w(label, 26);
    text(c, right - lw, y, 26, label, C_TEXT, C_BACK);
    const float cx = right - lw - 22;
    disc(c, cx, y + 16, 15, C_TEXT, C_BACK);
    text(c, cx - text_w(letter, 22) / 2, y + 4, 22, letter, C_BACK, C_TEXT);
}

// ---- the meters: measured twice a second on the loader's thread that writes the log (log.c), shown in the menu (as they were just
// before it opened) and, those chosen, in a panel at the top left while the game runs
enum { SHOW_CPU = 2, SHOW_GPU = 4, SHOW_RAM = 8, SHOW_RES = 16, SHOW_MODE = 32, SHOW_GRAPHS = 64 };
int nx2_show;   // what the panel shows besides the frame rate (game.cfg show=, the menu)
// The panel's mode: 0 the frame rate alone, 1 all on one line, 2 a line for each thing, 3 that and graphs of the last 30 seconds,
// 4 what was chosen thing by thing (game.cfg panel=fps, compact, full or graphs; the menu). A touch on the panel takes the next of
// the first four. Its background: 0 one box under all of it, 1 a box under each line only (game.cfg panelback=lines). (A copy
// can't blend: rows left out looked striped, 2026-12-12; a see-through panel is blended by the processor, below.)
int nx2_hud_mode = 4, nx2_hud_back;
// The panel on or off as a whole (the menu's switch: what it shows is kept), and how much of its background hides the game, in
// percent: under 100, the frame's pixels under the panel are read back each frame and blended with it by a thread of the loader's
// (the panel then shows the game as it was a frame or two before; game.cfg opacity=75, 50 or 25).
int nx2_panel = 1, nx2_hud_alpha = 100;
static int panel_items(void) { return nx2_panel ? (nx2_fps_view ? 1 : 0) | nx2_show : 0; }
// Something chosen waits for the game's next start (a patch, the compat code's memory): said in red for as long as it does, in the
// panel, or in a small box of its own where the panel would be when that is off.
enum { SHOW_RESTART = 1 << 10 };
extern int nx2_compat;  // (game.c)
static int patches_waiting(void) {  // (those chosen that the game doesn't run with yet)
    int n = 0;
    for (int k = 0; k < nx2_patch_count; k++) n += nx2_patches[k].want != nx2_patches[k].applied;
    return n;
}
static int restart_waiting(void) { return nx2_compat_mb_want != nx2_compat_mb_was || patches_waiting(); }
static int drawn_items(void) { return panel_items() | (restart_waiting() ? SHOW_RESTART : 0); }
static const int mode_items[4] = {0, SHOW_CPU | SHOW_GPU | SHOW_RAM, SHOW_CPU | SHOW_GPU | SHOW_RAM | SHOW_RES | SHOW_MODE,
                                  SHOW_CPU | SHOW_GPU | SHOW_RAM | SHOW_RES | SHOW_MODE | SHOW_GRAPHS};
void nx2_hud_set_mode(int m) {
    nx2_hud_mode = m;
    if (m >= 0 && m < 4) nx2_fps_view = 1, nx2_show = mode_items[m];
}
enum { HIST = 60 };  // (the last 30 seconds, a look each half second)
static u8 hist_fps[HIST], hist_cpu[HIST], hist_gpu[HIST];  // (gpu 255: not known)
static u32 hist_n;
int nx2_boost;  // the system's load boost: 0 as the game asks for it, 1 always on (game.cfg boost=always, the menu)
extern u32 nx2_perf_now;  // (log.c)
extern u32 nx2_threads[96], nx2_main_handle;
extern u64 nx2_rom_ticks, nx2_rom_bytes;  // (rom.c)
u64 nx2_gpu_busy_ns, nx2_gpu_frames;
static void (*real_boost)(int);
static int boost_game, boost_used = 1, boost_sent;  // (what the game asked last, the boost it uses, what was asked last)
static struct {
    volatile int updating;
    int valid;
    u32 ncores, core[8];  // (percent of each core of the program's the game used)
    u32 cpu;              // (percent of all of them)
    u32 mhz;              // (the processor's clock, measured: 0 not known)
    u32 perf;
    int gpu;  // (percent of the time the graphics processor worked on the game's frames: -1 not known)
    u32 gmem_used, gmem_most;  // (MB)
    u32 ram_used, ram_most;    // (the game's: what it has written to since it started, and what it has in all; MB)
    int ram;                   // (percent of it: -1 not known)
} meters = {.gpu = -1, .ram = -1};
static volatile int menu_open;
void nx2_game_memory(u64 *at, u64 *heap, u64 *more, u64 *told, int *probe);  // (svc.c)
static volatile float hud_up = 1;  // (how much larger the panel is made: nvnbig.h)
static volatile s32 vis_w, vis_h;  // (what the screen shows of the game's picture)
enum { BANDS = 16 };
static struct {
    volatile int shown;  // (the image being shown: -1 none yet)
    s32 w[2], h[2];
    float up[2];  // (how much larger it is made)
    // (each image is copied as bands: one, the whole of it, or one for each line; each band's pixels one after another in the pool)
    s32 nb[2], by[2][BANDS], bh[2][BANDS], bw[2][BANDS], sig[2];
    u32 boff[2][BANDS];
    int trans[2];  // (made see-through: hud_src holds it, each pixel's share of the game in its alpha byte)
} hud = {.shown = -1};
static u32 hud_src[2][464 * 352];  // (HUD_MAX_W x HUD_MAX_H, in cached memory: read by the blending thread)

// (text made without the C library: the menu is drawn on a game's thread)
static char *cat(char *e, const char *t) {
    while (*t) *e++ = *t++;
    *e = 0;
    return e;
}
static char *cat_u(char *e, u64 v) {
    char t[24];
    int n = 0;
    do t[n++] = (char)('0' + v % 10);
    while (v /= 10);
    while (n) *e++ = t[--n];
    *e = 0;
    return e;
}
static char *cat_gb(char *e, u32 mb) {  // (one decimal)
    e = cat_u(e, mb / 1024);
    *e++ = '.';
    return cat(cat_u(e, (u64)(mb % 1024) * 10 / 1024), " GB");
}
static char *cat_ram(char *e) {  // ("2.1 of 4.9 GB")
    if (meters.ram < 0) return cat_gb(cat(e, "of "), meters.ram_most);
    e = cat_u(e, meters.ram_used / 1024);
    *e++ = '.';
    return cat_gb(cat(cat_u(e, (u64)(meters.ram_used % 1024) * 10 / 1024), " of "), meters.ram_most);
}
static char *cat_hex(char *e, u32 v) {
    char t[9];
    int n = 0;
    do t[n++] = "0123456789abcdef"[v & 15];
    while (v >>= 4);
    while (n) *e++ = t[--n];
    *e = 0;
    return e;
}
static char *cat_perf(char *e, u32 p) {  // (0x3000x: bit 0 the docked speeds, bit 1 the load boost; anything else as it is)
    if ((p & ~3u) != 0x30000) return cat_hex(cat(e, "configuration "), p);
    return cat(cat(e, p & 1 ? "Docked speeds" : "Handheld speeds"), p & 2 ? ", boost" : "");
}
static char *cat_mode(char *e) {
    extern int nx2_handheld;
    if (nx2_mode_forced) return cat(e, nx2_mode_forced == 2 ? "Docked (chosen)" : "Handheld (chosen)");
    return cat(e, nx2_handheld == 1 ? "Handheld" : nx2_handheld == 0 ? "Docked" : "Not known");
}
static u32 level(u32 pct) { return pct < 60 ? RGB(90, 220, 120) : pct < 85 ? RGB(250, 205, 60) : RGB(250, 95, 85); }
// The frame rate's colour, against the most this game shows: green from 90 of each 100 of it, yellow from 60, red below. The most is
// what its present interval allows (2: 30 a second on a 60 Hz screen), or what it reached lately when less (a game that holds itself
// at 30 by its own clock): that falls a quarter of a picture a second each half second, so a game at 30 for a minute counts as one.
static u32 fps_target = 60, fps_peak16 = 60 << 4;
static void fps_target_update(u32 f) {
    const u32 most = (screen_hz == 120 ? 120u : 60u) / (!fps_unlock && game_interval > 1 ? (u32)game_interval : 1u);
    fps_peak16 = f << 4 > fps_peak16 ? f << 4 : fps_peak16 > 4 ? fps_peak16 - 4 : 0;
    const u32 peak = fps_peak16 >> 4, seen = peak <= 33 ? 30 : peak <= 43 ? 40 : peak <= 65 ? 60 : 120;  // (40: a game, or a patch of one, held there)
    fps_target = seen < most ? seen : most;
}
static u32 fps_colour(u32 f) {
    const u32 r = f * 100 / (fps_target ? fps_target : 60);
    return r >= 90 ? RGB(90, 220, 120) : r >= 60 ? RGB(250, 205, 60) : RGB(250, 95, 85);
}

// The processor's clock: a chain of additions, each waiting for the one before (one a cycle), timed by the system's counter. The
// shortest of three, so that a moment given to another thread doesn't count.
u32 nx2_cpu_mhz(void) {
    u64 best = ~0ull;
    for (int t = 0; t < 3; t++) {
        u64 x = 0, n = 5000;
        const u64 t0 = armGetSystemTick();
        __asm__ volatile("1:\n\t.rept 40\n\tadd %0, %0, #1\n\t.endr\n\tsubs %1, %1, #1\n\tb.ne 1b" : "+r"(x), "+r"(n) : : "cc");
        const u64 d = armGetSystemTick() - t0;
        if (d && d < best) best = d;
    }
    return best == ~0ull ? 0 : (u32)(200000ull * armGetSystemTickFreq() / best / 1000000);
}

// How much of its memory the game uses. Most games take all they are given as they start and share it out themselves, so the kernel's
// figure is always full. But the heap starts clear: each 64 KB of it found with something other than zero has been used. The look is
// the kernel's own (WaitForAddress, "wait if this is zero", no time to wait): an address that can't be read is an answer, not a fault.
// 512 looks each 30 ms, each time round at another word of each piece; a piece found used isn't looked at again, so what the game
// gave back since still counts.
enum { RAM_PIECE = 0x10000, RAM_PIECES = 1 << 18, RAM_LOOKS = 512 };
static u32 ram_map[RAM_PIECES / 32], ram_found, ram_rounds;
static void ram_look(void) {
    static u64 base;
    static u32 last, at_piece, rnd = 1;
    u64 at, heap, more, told;
    int probe;
    nx2_game_memory(&at, &heap, &more, &told, &probe);
    const u32 n = heap / RAM_PIECE < RAM_PIECES ? (u32)(heap / RAM_PIECE) : RAM_PIECES;
    if (at != base || n < last) memset(ram_map, 0, sizeof ram_map), ram_found = ram_rounds = at_piece = 0;  // (another heap, or a smaller one)
    base = at, last = n;
    if (!n || !probe) return;
    for (u32 looks = 0; looks < RAM_LOOKS; at_piece++) {
        if (at_piece >= n) {
            at_piece = 0, ram_rounds++;
            break;
        }
        if (ram_map[at_piece / 32] >> (at_piece % 32) & 1) continue;
        rnd = rnd * 1664525u + 1013904223u, looks++;
        const Result rc = svcWaitForAddress((void *)(at + (u64)at_piece * RAM_PIECE + (rnd >> 18) * 4), ArbitrationType_WaitIfEqual, 0, 0);
        if (rc == 0xFA01 || rc == 0xD401) ram_map[at_piece / 32] |= 1u << (at_piece % 32), ram_found++;  // (not zero, or lent to something)
    }
}
static void ram_sample(void) {
    u64 at, heap, more, told;
    int probe;
    nx2_game_memory(&at, &heap, &more, &told, &probe);
    // (a game that has the kernel map its memory as it goes, with little or no heap: out of what it was told there is)
    const u64 used = (u64)ram_found * RAM_PIECE + more;
    u64 most = heap >= told / 4 ? heap + more : told;
    if (most < used) most = used;
    const int known = most && (heap ? probe && ram_rounds : more != 0);
    meters.ram_used = (u32)(used >> 20), meters.ram_most = (u32)(most >> 20);
    meters.ram = known ? (int)(used * 100 / most) : -1;
    static int said = -10;
    if (known && meters.ram >= said + 10) {
        said = meters.ram - meters.ram % 10;
        nx2_log("[overlay] the game has used %u MB of its %u MB of memory (%u%%): %u MB of heap, %u MB mapped besides, told of %u MB\n", (u64)meters.ram_used,
                (u64)meters.ram_most, (u64)meters.ram, heap >> 20, more >> 20, told >> 20);
    }
}

static void meters_sample(u64 elapsed, int publish) {
    // the processor: for each of the game's threads, the time it ran on each core since the last look
    static u64 mask;
    static u32 seen_h[97];
    static u64 seen_t[97][8];
    if (!mask) svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0), mask &= 0xFF;
    u64 used[8] = {0};
    for (int k = 0; k < 97; k++) {
        const u32 h = k < 96 ? nx2_threads[k] : nx2_main_handle;
        int dup = !h;
        for (int j = 0; j < k && !dup; j++) dup = nx2_threads[j] == h;
        u64 total = 0;
        const Result trc = dup ? 0 : svcGetInfo(&total, InfoType_ThreadTickCount, h, UINT64_MAX);
        if (dup || R_FAILED(trc)) {
            if (!dup) seen_h[k] = 0;
            continue;
        }
        // (the kernel tells a core's part only of the thread asking, on its own core: a thread's whole time, put on the core it
        // prefers, measured 2026-12-12)
        s32 core = -1;
        u64 cores = 0;
        svcGetThreadCoreMask(&core, &cores, h);
        if (core < 0 || core > 7) core = cores ? __builtin_ctzll(cores) : 0;
        if (seen_h[k] == h) used[core] += total >= seen_t[k][0] ? total - seen_t[k][0] : 0;
        seen_h[k] = h;
        seen_t[k][0] = total;
    }
    // the reads of the game's files and what its driver made, and the longest wait between two pictures: a stall is said in the log
    static u64 rom_t, rom_b, mt[5], mc[5];
    const u64 rt = nx2_rom_ticks, rb = nx2_rom_bytes, longest = __atomic_exchange_n(&frame_longest, 0, __ATOMIC_RELAXED);
    u64 dmt[5], dmc[5];
    for (int k = 0; k < 5; k++) {
        const u64 a = made_ticks[k], b = made_calls[k];
        dmt[k] = a - mt[k], dmc[k] = b - mc[k], mt[k] = a, mc[k] = b;
    }
    const u64 drt = rt - rom_t, drb = rb - rom_b;
    rom_t = rt, rom_b = rb;
    const u64 busy = __atomic_exchange_n(&nx2_gpu_busy_ns, 0, __ATOMIC_RELAXED), frames = __atomic_exchange_n(&nx2_gpu_frames, 0, __ATOMIC_RELAXED);
    if (!publish || !elapsed) return;
    u32 n = 0;
    u64 all = 0;
    for (u32 c = 0; c < 8; c++)
        if (mask >> c & 1) {
            const u64 pct = used[c] * 100 / elapsed;
            meters.core[n++] = pct > 100 ? 100 : (u32)pct;
            all += used[c];
        }
    meters.ncores = n;
    meters.cpu = n ? (u32)(all * 100 / elapsed / n) : 0;
    if (meters.cpu > 100) meters.cpu = 100;
    meters.mhz = nx2_cpu_mhz();
    meters.perf = nx2_perf_now;
    const u64 ns = armTicksToNs(elapsed);
    meters.gpu = frames && ns ? (int)(busy * 100 / ns > 100 ? 100 : busy * 100 / ns) : -1;
    u64 v = 0;
    svcGetInfo(&v, 32, CUR_PROCESS_HANDLE, 0), meters.gmem_used = (u32)(v >> 20);
    v = 0, svcGetInfo(&v, 31, CUR_PROCESS_HANDLE, 0), meters.gmem_most = (u32)(v >> 20);
    ram_sample();
    meters.valid = 1;
    const u64 ms = armTicksToNs(longest) / 1000000, rms = armTicksToNs(drt) / 1000000;
    u64 mms = 0;
    for (int k = 1; k < 5; k++) mms += armTicksToNs(dmt[k]) / 1000000;
    static u32 lines;
    if ((ms >= 50 || rms + mms >= 50) && lines++ < 600)
        nx2_log("[load] the last half second: the longest wait between two pictures %u ms; the game's files read for %u ms (%u KB); its driver: %u "
                "programs in %u ms, %u textures in %u ms, %u pools of memory in %u ms, %u other things in %u ms; the processor at %u (of 100), the "
                "graphics processor at %d\n",
                ms, rms, drb >> 10, dmc[1], armTicksToNs(dmt[1]) / 1000000, dmc[2], armTicksToNs(dmt[2]) / 1000000, dmc[3], armTicksToNs(dmt[3]) / 1000000,
                dmc[4], armTicksToNs(dmt[4]) / 1000000, (u64)meters.cpu, (s64)meters.gpu);
}

// the panel: a line for each thing shown (or all on one), in 720ths of the screen's height
static const u32 C_HUD = RGB(16, 16, 16), C_GRAPH = RGB(44, 44, 44);
static const u32 C_HUD0 = 0x00101010u;  // (the panel's background drawn with alpha 0: text over it keeps its coverage in alpha)
static float hud_right;  // (how far the line being drawn reaches)
static void hud_text(Canvas *c, float x, float y, float size, const char *t, u32 col) {
    text(c, x, y, size, t, col, C_HUD0);
    const float r = x + text_w(t, size);
    if (r > hud_right) hud_right = r;
}
static float line_y0[BANDS], line_y1[BANDS], line_r[BANDS];
static int lines;
static void hud_line(float y0, float y1) {  // (a line drawn: its band)
    if (lines < BANDS) line_y0[lines] = y0, line_y1[lines] = y1, line_r[lines] = hud_right, lines++;
    hud_right = 0;
}
static void hist_push(void) {
    const u32 k = hist_n++ % HIST;
    hist_fps[k] = (u8)(fps.last_figure > 255 ? 255 : fps.last_figure);
    hist_cpu[k] = (u8)meters.cpu;
    hist_gpu[k] = meters.gpu >= 0 ? (u8)meters.gpu : 255;
}
static void hud_graph(Canvas *c, float y, const char *label, const u8 *h, int is_fps, float W) {
    const float x0 = 64, gw = W - 12 - x0, gh = 26, bw = gw / HIST;
    text(c, 12, y + 2, 20, label, C_DIM, C_HUD0);
    fill(c, x0, y, gw, gh, C_GRAPH);
    const u32 n = hist_n < HIST ? hist_n : HIST, top = is_fps ? (fps_target ? fps_target : 60) : 100;
    for (u32 k = 0; k < n; k++) {  // (the newest at the right)
        const u32 v = h[(hist_n - n + k) % HIST];
        if (v == 255 && !is_fps) continue;
        const float hgt = gh * (v > top ? 1.0f : (float)v / top);
        if (hgt > 0.5f) fill(c, x0 + (HIST - n + k) * bw, y + gh - hgt, bw > 2 ? bw - 1 : bw, hgt, is_fps ? fps_colour(v) : level(v));
    }
    hud_right = W - 12;
}
static void hud_draw(void) {
    const int items = drawn_items(), note = items & SHOW_RESTART, note_only = items == SHOW_RESTART, fsr_on = fsr.on && !note_only;
    if (!items || fps.state != 1 || vis_h <= 0) return;
    const int b = hud.shown == 0 ? 1 : 0;
    float sc = vis_h / 720.0f;
    if (sc > 1.5f) sc = 1.5f;
    if (sc < 0.5f) sc = 0.5f;
    const int one_line = nx2_hud_mode == 1 || note_only;
    const char *const note_text = note_only ? "Restart to apply" : "Restart";
    char tf[16], tc[16], tg[16], tr[16], tx[64];
    cat_u(tf, fps.last_figure);
    cat(cat_u(tc, meters.cpu), "%");
    if (meters.gpu >= 0) cat(cat_u(tg, (u64)meters.gpu), "%");
    else cat(tg, "-");
    if (meters.ram >= 0) cat(cat_u(tr, (u64)meters.ram), "%");
    else cat(tr, "-");
    float W = 300, H = 16;
    if (one_line) {  // (its width from what it says)
        W = 12 + ((items & 1) ? text_w(tf, 32) + 6 + text_w("fps", 20) + 16 : 0);
        if (items & SHOW_CPU) W += text_w("CPU", 18) + 6 + text_w(tc, 24) + 16;
        if (items & SHOW_GPU) W += text_w("GPU", 18) + 6 + text_w(tg, 24) + 16;
        if (items & SHOW_RAM) W += text_w("RAM", 18) + 6 + text_w(tr, 24) + 16;
        if (fsr_on) W += text_w("FSR 1", 18) + 16;
        if (note) W += text_w(note_text, 18) + 16;
        W += 12 - 16;
        H = note_only ? 30 : 8 + 38 + 8;
    } else {
        if (items & 1) H += 40;
        if (items & SHOW_CPU) H += 30 + 24 + 26;
        if (items & SHOW_GPU) H += 30;
        if (items & SHOW_RAM) H += 30;
        if (items & SHOW_RES) H += 30;
        if ((items & SHOW_MODE) || fsr_on) H += 30;
        if (items & SHOW_GRAPHS) H += 3 * 32 + 4;
        if (note) H += 30;
    }
    if (sc > HUD_MAX_H / H) sc = HUD_MAX_H / H;  // (all of it fits in its image)
    if (sc > HUD_MAX_W / W) sc = HUD_MAX_W / W;
    static u32 scratch[HUD_MAX_W * HUD_MAX_H];  // (drawn here, in cached memory, and copied: the pool isn't cached)
    Canvas c = {.px = scratch, .w = (s32)(W * sc + 0.5f), .h = (s32)(H * sc + 0.5f), .s = sc};
    if (c.w > HUD_MAX_W) c.w = HUD_MAX_W;
    if (c.h > HUD_MAX_H) c.h = HUD_MAX_H;
    if (vis_w > 0 && c.w > vis_w - 32) c.w = vis_w - 32;
    const float up = hud_up;
    if (c.w <= 0 || c.h <= 0) return;
    fill(&c, 0, 0, W, H, C_HUD0);
    lines = 0, hud_right = 0;
    if (one_line) {
        float x = 12;
        const float y = 8;
        if (items & 1) {
            hud_text(&c, x, y, 32, tf, fps_colour(fps.last_figure));
            x += text_w(tf, 32) + 6;
            hud_text(&c, x, y + 10, 20, "fps", C_TEXT);
            x += text_w("fps", 20) + 16;
        }
        const char *names[3] = {"CPU", "GPU", "RAM"}, *vals[3] = {tc, tg, tr};
        const u32 cols[3] = {level(meters.cpu), meters.gpu >= 0 ? level((u32)meters.gpu) : C_DIM, C_TEXT};
        for (int k = 0; k < 3; k++) {
            if (!(items & (SHOW_CPU << k))) continue;
            hud_text(&c, x, y + 11, 18, names[k], C_DIM);
            x += text_w(names[k], 18) + 6;
            hud_text(&c, x, y + 6, 24, vals[k], cols[k]);
            x += text_w(vals[k], 24) + 16;
        }
        if (fsr_on) hud_text(&c, x, y + 11, 18, "FSR 1", RGB(90, 220, 120)), x += text_w("FSR 1", 18) + 16;
        if (note) {
            const float nw = text_w(note_text, 18);
            if (note_only) fill(&c, 0, 0, W, H, C_RED);
            else fill(&c, x - 6, y + 8, nw + 12, 26, C_RED);
            text(&c, x, note_only ? 5 : y + 11, 18, note_text, C_TEXT, C_RED);
            hud_right = x + nw;
        }
        hud_line(0, H);
    } else {
        float y = 8;
        if (items & 1) {
            hud_text(&c, 12, y, 36, tf, fps_colour(fps.last_figure));
            char *e = cat(tx, "fps");
            if (screen_hz == 120) e = cat(e, "  120 Hz");
            if (screen_vrr) e = cat(e, "  VRR");
            hud_text(&c, 12 + text_w(tf, 36) + 8, y + 10, 22, tx, C_TEXT);
            hud_line(y - 8, y + 40);
            y += 40;
        }
        if (items & SHOW_CPU) {
            const float y0 = y;
            hud_text(&c, 12, y, 24, "CPU", C_TEXT);
            hud_text(&c, 70, y, 24, tc, level(meters.cpu));
            if (meters.mhz) cat(cat_u(tx, meters.mhz), " MHz"), hud_text(&c, 70 + text_w(tc, 24) + 16, y + 2, 22, tx, C_DIM);
            y += 30;
            // a bar for each core
            const float bw = (W - 24 - (meters.ncores ? meters.ncores - 1 : 0) * 6) / (meters.ncores ? meters.ncores : 1);
            for (u32 k = 0; k < meters.ncores; k++) {
                const float x = 12 + k * (bw + 6), hgt = 18 * meters.core[k] / 100.0f;
                fill(&c, x, y, bw, 18, RGB(52, 52, 52));
                if (hgt > 0.5f) fill(&c, x, y + 18 - hgt, bw, hgt, level(meters.core[k]));
            }
            hud_right = W - 12;
            y += 24;
            cat_perf(tx, meters.perf);
            hud_text(&c, 12, y, 20, tx, C_DIM);
            y += 26;
            hud_line(y0 == 8 ? 0 : y0, y);
        }
        if (items & SHOW_GPU) {
            hud_text(&c, 12, y, 24, "GPU", C_TEXT);
            hud_text(&c, 70, y, 24, tg, meters.gpu >= 0 ? level((u32)meters.gpu) : C_DIM);
            cat(cat_u(cat(cat_u(tx, meters.gmem_used), "/"), meters.gmem_most), " MB");
            hud_text(&c, 70 + text_w(tg, 24) + 16, y + 2, 22, tx, C_DIM);
            hud_line(y == 8 ? 0 : y, y + 30);
            y += 30;
        }
        if (items & SHOW_RAM) {
            hud_text(&c, 12, y, 24, "RAM", C_TEXT);
            hud_text(&c, 70, y, 24, tr, meters.ram >= 0 ? level((u32)meters.ram) : C_DIM);
            cat_ram(tx);
            hud_text(&c, 70 + text_w(tr, 24) + 16, y + 2, 22, tx, C_DIM);
            hud_line(y == 8 ? 0 : y, y + 30);
            y += 30;
        }
        if (items & SHOW_RES) {
            // (the size the 3D is drawn at, once known, and the picture's, which the game scales it up to)
            char *e = tx;
            if (rres.w > 0) e = cat(cat_u(cat(cat_u(cat(e, "3D "), (u64)rres.w), "x"), (u64)rres.h), " > ");
            cat_u(cat(cat_u(e, (u64)vis_w), "x"), (u64)vis_h);
            hud_text(&c, 12, y, 24, tx, C_TEXT);
            hud_line(y == 8 ? 0 : y, y + 30);
            y += 30;
        }
        if ((items & SHOW_MODE) || fsr_on) {
            cat_mode(tx);
            hud_text(&c, 12, y, 24, tx, C_TEXT);
            if (fsr_on) hud_text(&c, 12 + text_w(tx, 24) + 14, y, 24, "FSR 1", RGB(90, 220, 120));
            hud_line(y == 8 ? 0 : y, y + 30);
            y += 30;
        }
        if (items & SHOW_GRAPHS) {
            const float y0 = y;
            y += 2;
            hud_graph(&c, y, "FPS", hist_fps, 1, W), y += 32;
            hud_graph(&c, y, "CPU", hist_cpu, 0, W), y += 32;
            hud_graph(&c, y, "GPU", hist_gpu, 0, W), y += 32;
            hud_line(y0 == 8 ? 0 : y0, y + 2);
        }
        if (note) {
            hud_text(&c, 12, y, 24, "Restart to apply changes", C_WARN);
            hud_line(y == 8 ? 0 : y, y + 30);
        }
        if (lines) line_y1[lines - 1] = H;  // (the last line takes the padding below)
    }
    // the bands: one, or one for each line; each one's pixels put one after another in the pool
    int nb = 0;
    if (!nx2_hud_back || one_line || !lines) hud.by[b][0] = 0, hud.bh[b][0] = c.h, hud.bw[b][0] = c.w, nb = 1;
    else
        for (int k = 0; k < lines; k++) {
            const s32 y0 = (s32)(line_y0[k] * sc + 0.5f), y1 = k == lines - 1 ? c.h : (s32)(line_y1[k] * sc + 0.5f);
            s32 w = (s32)((line_r[k] + 12) * sc + 0.5f);
            if (w > c.w) w = c.w;
            if (y1 <= y0 || w <= 0) continue;
            // (the image is kept in the texture's order of rows: from its bottom row up, a line from y0 to y1 down from the top is
            // rows c.h - y1 to c.h - y0; with the origin at the upper left, rows y0 to y1)
            const s32 top = y1 > c.h ? c.h : y1;
            hud.by[b][nb] = ov_top_first ? y0 : c.h - top, hud.bh[b][nb] = top - y0, hud.bw[b][nb] = w, nb++;
        }
    u8 *const pool = fps.storage + OV_HUD_AT + b * HUD_BYTES;
    u32 off = 0;
    s32 sig = c.w * 7 + c.h * 131;
    static s32 row_w[HUD_MAX_H];  // (how much of each row a band covers: beside it, a see-through panel shows the game alone)
    for (s32 r = 0; r < c.h; r++) row_w[r] = 0;
    for (int k = 0; k < nb; k++) {
        const s32 y0 = hud.by[b][k], h = hud.bh[b][k], w = hud.bw[b][k];
        hud.boff[b][k] = off;
        u32 *to = (u32 *)(pool + off);
        for (s32 r = 0; r < h; r++) {  // (opaque: every pixel's alpha 255)
            if (up > 1) to = (u32 *)(pool + (size_t)(y0 + r) * HUD_PITCH);  // (made larger: the image in its own place, a texture's rows)
            const u32 *from = scratch + (size_t)(y0 + r) * c.w;
            for (s32 x = 0; x < w; x++) *to++ = px_to(from[x] | 0xFF000000u, ov_pf);
            row_w[y0 + r] = w;
        }
        off = (off + (u32)(w * h * 4) + 255) & ~255u;
        sig = sig * 31 + y0 * 3 + h * 5 + w * 11;
    }
    // see-through: each pixel's share of the game's in its alpha byte (the background's, the opacity's rest; text's, less by its
    // coverage; beside the bands, all of it), for the thread that blends it with the frame's pixels
    const u32 a8 = nx2_hud_alpha >= 100 ? 255 : (u32)(nx2_hud_alpha > 0 ? nx2_hud_alpha : 0) * 255 / 100;
    if (a8 < 255) {
        u32 *t = hud_src[b];
        for (s32 r = 0; r < c.h; r++)
            for (s32 x = 0; x < c.w; x++) {
                const u32 p = scratch[(size_t)r * c.w + x], cov = p >> 24;
                const u32 k = x < row_w[r] ? (255 - cov) * (255 - a8) / 255 : 255;
                *t++ = (p & 0xFFFFFFu) | k << 24;
            }
    }
    hud.trans[b] = a8 < 255;
    hud.nb[b] = nb, hud.sig[b] = sig;
    hud.w[b] = c.w, hud.h[b] = c.h, hud.up[b] = up;
    __atomic_store_n(&hud.shown, b, __ATOMIC_RELEASE);
}

// The see-through panel's pixels over the frame's (read back): out = the panel's + its share of the game's x (the game's - the
// background's). (The panel's colours were drawn over the background: that is the exact blend of text over a see-through box.)
static void hud_blend(u32 *out, const u32 *src, const u32 *game, u32 n) {
    const s32 hr = C_HUD & 255, hg = C_HUD >> 8 & 255, hb = C_HUD >> 16 & 255;
    const int pf = ov_pf;
    for (u32 i = 0; i < n; i++) {
        const u32 p = src[i], k = p >> 24;
        if (!k) {
            out[i] = px_to(p | 0xFF000000u, pf);
            continue;
        }
        if (k == 255) {
            out[i] = pf < OV_RGB10A2 ? game[i] | 0xFF000000u : game[i];
            continue;
        }
        const u32 g = px_from(game[i], pf);
        s32 r = (s32)(p & 255) + ((s32)(g & 255) - hr) * (s32)k / 255, gg = (s32)(p >> 8 & 255) + ((s32)(g >> 8 & 255) - hg) * (s32)k / 255,
            bb = (s32)(p >> 16 & 255) + ((s32)(g >> 16 & 255) - hb) * (s32)k / 255;
        r = r < 0 ? 0 : r > 255 ? 255 : r, gg = gg < 0 ? 0 : gg > 255 ? 255 : gg, bb = bb < 0 ? 0 : bb > 255 ? 255 : bb;
        out[i] = px_to(0xFF000000u | (u32)bb << 16 | (u32)gg << 8 | (u32)r, pf);
    }
}

// A touch on the panel (the handheld's screen, read from the game's own shared memory with hid): the next of its modes.
static int ov_touch(u32 *tx, u32 *ty) {  // (1: a finger is on the screen, at a place of 1280x720)
    const u64 at = __atomic_load_n(&nx2_hid_shmem, __ATOMIC_RELAXED);
    if (!at) return 0;
    const HidTouchScreenLifo *l = &((const HidSharedMemory *)at)->touchscreen.lifo;
    const u64 tail = l->header.tail;
    if (!l->header.count || tail >= 17) return 0;
    const HidTouchScreenState *st = &l->storage[tail].state;
    if (st->count <= 0 || st->count > 16) return 0;
    *tx = st->touches[0].x, *ty = st->touches[0].y;
    static int said;
    if (!said++) nx2_log("[overlay] the touch screen is read (%u, %u)\n", (u64)*tx, (u64)*ty);
    return 1;
}
static void hud_touch(void) {
    static int down;
    u32 tx = 0, ty = 0;
    const int now = ov_touch(&tx, &ty);
    if (now && !down) {
        const int hb = __atomic_load_n(&hud.shown, __ATOMIC_ACQUIRE);
        if (hb >= 0 && panel_items() && vis_w > 0 && vis_h > 0 && tx <= 1280 && ty <= 720 &&
            (s64)tx * vis_w <= (s64)((16 + hud.w[hb]) * hud.up[hb]) * 1280 + 24 * vis_w && (s64)ty * vis_h <= (s64)((16 + hud.h[hb]) * hud.up[hb]) * 720 + 24 * vis_h) {
            nx2_hud_set_mode(nx2_hud_mode >= 3 ? 0 : nx2_hud_mode + 1);
            nx2_log("[overlay] the panel touched: mode %u\n", (u64)nx2_hud_mode);
            hud_draw();
        }
    }
    down = now;
}

// (a thread of its own, every 100 ms: twice a second, the meters measured and the panel drawn. While the menu is open the game waits:
// nothing is measured then, and the first look after it only starts anew.)
static void nx2_overlay_tick(void) {
    if (!nx2_overlay) return;
    static u64 last;
    static int anew = 1;
    const u64 now = armGetSystemTick(), freq = armGetSystemTickFreq();
    if (menu_open) {
        anew = 1;
        return;
    }
    if (!anew && now - last < freq / 2) return;
    meters.updating = 1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!menu_open) meters_sample(now - last, !anew);
    if (!menu_open && !anew) hist_push();
    meters.updating = 0;
    anew = 0, last = now;
    if (!menu_open) hud_draw();
}

// (made by log.c's thread once the overlay is on: below every thread of the game's (the log's own thread had the priority of the
// game's main thread, and the panel drawn there cost it frames, 2026-12-12), on core 3, which the game's threads leave to others)
static void meters_main(void *arg) {
    (void)arg;
    for (;;) {  // (a touch looked for each 30 ms, the meters each half second)
        svcSleepThread(30000000);
        if (!menu_open) hud_touch(), ram_look();
        nx2_overlay_tick();
    }
}
static void blend_main(void *arg);
void nx2_overlay_thread(void) {
    static int made;
    if (made || !nx2_overlay || fps.state != 1) return;
    made = 1;
    static Thread t;
    u64 mask = 0;
    svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    const int core = mask >> 3 & 1 ? 3 : -2;
    const Result rc = threadCreate(&t, meters_main, NULL, NULL, 0x10000, 0x3B, core);
    if (R_SUCCEEDED(rc)) threadStart(&t);
    nx2_log("[overlay] the meters' thread: %x (core %d, priority 59)\n", (u64)rc, (s64)core);
    if (fps.rb_ok) {  // (and the see-through panel's: it sleeps while the panel is solid)
        static Thread bt;
        const Result rc2 = threadCreate(&bt, blend_main, NULL, NULL, 0x8000, 0x3B, core);
        if (R_SUCCEEDED(rc2)) threadStart(&bt);
        nx2_log("[overlay] the see-through panel's thread: %x\n", (u64)rc2);
    }
}

enum { MENU_ROWS = NX2_PATCHES + 1, MENU_SHOWN = 8 };
// (three pages: the game's settings, the panel's and the patches')
// What the game is told of its controllers and its touch screen while the menu is open: that they are there, with nothing pressed. Only
// the thread that shows pictures waits in the menu; a game's others went on reading them, and the presses of the menu reached the
// game. Its own calls of nn::hid are given back with the buttons, the sticks and the touches cleared; the menu reads the shared
// memory itself. The same while a whole combination that opens the menu is held (from the very state that has it whole, not from the
// next picture on: a game read Plus in between and opened the system's controllers page, 2026-12-14) and until its last button is
// let go, and a fifth of a second after the menu closes. A combination of one button is the game's until the menu opens.
enum { PAD_ONE = 1, PAD_MANY, TOUCH_ONE, TOUCH_MANY, INPUTS = 24 };
static struct {
    u64 (*real)(u64, u64, u64, u64);
    u8 kind;
    u32 size;  // (of one state: 0 not known, only the first is cleared)
} inputs[INPUTS];
static u32 input_count, input_hidden;
static u64 input_back_at;
static volatile int combo_held;
static int input_hides(void) { return menu_open || combo_held || (input_back_at && armGetSystemTick() < input_back_at); }
// (the buttons of the combinations of two or more that are whole among these)
static u64 combo_in(u64 b) {
    u64 got = 0;
    for (int k = 0; k < ov_combos; k++) {
        const u64 c = ov_combo[k].buttons;
        if (ov_combo[k].armed && (c & (c - 1)) && (b & c) == c) got |= c;
    }
    return got;
}
static u64 input_called(int k, u64 a, u64 b, u64 c, u64 d) {
    const u64 r = inputs[k].real(a, b, c, d);
    if (!a) return r;
    if (!input_hides()) {
        if (inputs[k].kind > PAD_MANY || (inputs[k].kind == PAD_MANY && (s32)r < 1) || !combo_in(*(const u64 *)(a + 8))) return r;
        combo_held = 1;  // (until the next picture says)
    }
    __atomic_add_fetch(&input_hidden, 1, __ATOMIC_RELAXED);
    const int kind = inputs[k].kind;
    s32 n = kind == PAD_MANY || kind == TOUCH_MANY ? (s32)r : 1;
    if (n > (s32)b && n != 1) n = (s32)b;
    if (n > 1 && !inputs[k].size) n = 1;
    for (s32 j = 0; j < n && j < 32; j++) {
        u8 *s = (u8 *)a + (u64)j * inputs[k].size;
        memset(s + 8, 0, kind <= PAD_MANY ? 24 : 4);  // (after the sampling number: the buttons and the two sticks, or how many touches)
    }
    return r;
}
#define INPUT(k) \
    static u64 input##k(u64 a, u64 b, u64 c, u64 d) { return input_called(k, a, b, c, d); }
INPUT(0) INPUT(1) INPUT(2) INPUT(3) INPUT(4) INPUT(5) INPUT(6) INPUT(7) INPUT(8) INPUT(9) INPUT(10) INPUT(11)
INPUT(12) INPUT(13) INPUT(14) INPUT(15) INPUT(16) INPUT(17) INPUT(18) INPUT(19) INPUT(20) INPUT(21) INPUT(22) INPUT(23)
static u64 (*const input_entries[INPUTS])(u64, u64, u64, u64) = {input0,  input1,  input2,  input3,  input4,  input5,  input6,  input7,
                                                                input8,  input9,  input10, input11, input12, input13, input14, input15,
                                                                input16, input17, input18, input19, input20, input21, input22, input23};
static void *input_watch(const char *name) {
    if (strncmp(name, "_ZN2nn3hid", 10)) return NULL;
    const char *n = name + 10;
    int kind = 0;
    u32 size = 0;
    if (!strncmp(n, "12GetNpadStateEPNS0_", 20)) kind = PAD_ONE;
    else if (!strncmp(n, "13GetNpadStatesEPNS0_", 21)) kind = PAD_MANY;
    else if (!strncmp(n, "19GetTouchScreenStateILm", 24)) kind = TOUCH_ONE;
    else if (!strncmp(n, "20GetTouchScreenStatesILm", 25)) kind = TOUCH_MANY;
    if (!kind) return NULL;
    if (kind == PAD_MANY && (strstr(n, "NpadFullKeyState") || strstr(n, "NpadHandheldState") || strstr(n, "NpadJoyDualState") ||
                             strstr(n, "NpadJoyLeftState") || strstr(n, "NpadJoyRightState")))
        size = 0x28;
    if (kind == TOUCH_MANY) {  // (a state: the sampling number, how many, and as many touches as the template's number, 0x28 each)
        u32 most = 0;
        for (const char *p = n + 25; *p >= '0' && *p <= '9'; p++) most = most * 10 + (u32)(*p - '0');
        size = 16 + most * 0x28;
    }
    u64 (*real)(u64, u64, u64, u64) = (u64 (*)(u64, u64, u64, u64))nx2_symbol(name);
    if (!real) return NULL;
    u32 k = 0;
    while (k < input_count && inputs[k].real != real) k++;
    if (k == INPUTS) return NULL;
    if (k == input_count) inputs[k].real = real, inputs[k].kind = (u8)kind, inputs[k].size = size, input_count++;
    return (void *)input_entries[k];
}

enum { PAGE_MAIN, PAGE_PANEL, PAGE_PATCHES };
enum { ROWS_MAIN = 12, ROWS_PANEL = 11, ROW_HHBOOST = 4, ROW_CORES = 5, ROW_FSR = 6, ROW_COMPAT = 7, ROW_PANEL_ON = 8, ROW_PANEL_PAGE = 9, ROW_PATCHES = 10 };
static const int opacities[4] = {100, 75, 50, 25};
static void mode_chosen(void);
static struct {
    Canvas c;
    float up;  // (how much larger it is made: nvnbig.h)
    int sel, top, page;
    float rows_x, rows_w, row_y0, row_h;
} menu;
// (the first page's rows: those for Switch games only are left out with a Switch 2 game. main_row: the nth that is there; main_pos: its place)
static int main_there(int row) { return nx2_compat || (row != ROW_CORES && row != ROW_FSR && row != ROW_COMPAT); }
static int main_row(int pos) {
    int row = 0;
    for (; row < ROWS_MAIN - 1; row++)
        if (main_there(row) && !pos--) break;
    return row;
}
static int main_pos(int row) {
    int pos = 0;
    for (int k = 0; k < row; k++) pos += main_there(k);
    return pos;
}
static int menu_rows(void) { return menu.page == PAGE_PATCHES ? nx2_patch_count + 1 : menu.page ? ROWS_PANEL : main_pos(ROWS_MAIN); }
static void patch_chosen(Nx2Patch *p) {
    const int on = p->want != 1;
    if (on && *p->group)  // (one of its kind at a time, as nx2-flow's menu has it)
        for (int k = 0; k < nx2_patch_count; k++) {
            Nx2Patch *o = &nx2_patches[k];
            int same = o != p && o->want;
            for (u32 j = 0; same && j < sizeof p->group; j++) {
                const char a = p->group[j], b = o->group[j];
                if ((a >= 'A' && a <= 'Z' ? a + 32 : a) != (b >= 'A' && b <= 'Z' ? b + 32 : b)) same = 0;
                if (!a) break;
            }
            if (same) o->want = 0;
        }
    p->want = (s8)on, p->failed = 0;
    __atomic_store_n(&nx2_patches_dirty, 1, __ATOMIC_RELEASE);
}
// a name shortened to fit (the font's own characters only)
static const char *fitted(char *to, const char *s, float size, float most) {
    u32 n = 0;
    for (; *s && n < 120; s++) {
        if (((u8)*s & 0xC0) == 0x80) continue;
        to[n++] = (u8)*s < 127 ? *s : '?', to[n] = 0;
    }
    to[n] = 0;
    if (text_w(to, size) <= most) return to;
    while (n > 3) {
        n--;
        to[n - 3] = to[n - 2] = to[n - 1] = '.', to[n] = 0;
        if (text_w(to, size) <= most) break;
    }
    return to;
}
static void menu_rows_border(u64 now) {  // the chosen row's outline, which glows slowly as on the console
    Canvas *c = &menu.c;
    const u64 period = armGetSystemTickFreq() * 6 / 5, p = now % period;
    const u32 t = (u32)(p < period / 2 ? p * 510 / period : (period - p) * 510 / period);
    const u32 col = mix(RGB(0, 170, 215), RGB(120, 240, 250), t > 255 ? 255 : t);
    frame(c, menu.rows_x, menu.row_y0 + (menu.sel - menu.top) * menu.row_h, menu.rows_w, menu.row_h, 4, col);
}
// the meters at the left: as they were just before the menu opened
static void menu_meters(Canvas *c) {
    const float x = 52, w = 330, r = x + w;
    char t[64];
    text(c, x, 106, 20, "Just before this menu", C_DIM, C_BACK);
    // the frame rate
    char *e = cat_u(t, fps.last_figure);
    text(c, x, 128, 60, t, fps_colour(fps.last_figure), C_BACK);
    const float fx = x + text_w(t, 60) + 10;
    text(c, fx, 156, 26, "fps", C_TEXT, C_BACK);
    t[0] = 0, e = t;
    if (screen_hz) e = cat(cat_u(t, screen_hz), " Hz");
    if (screen_vrr) e = cat(e, screen_hz ? ", VRR" : "VRR");
    if (*t) text(c, r - text_w(t, 22), 160, 22, t, C_DIM, C_BACK);
    if (!meters.valid) {
        text(c, x, 220, 24, "Measuring: open the menu", C_DIM, C_BACK);
        text(c, x, 250, 24, "again in a moment.", C_DIM, C_BACK);
        return;
    }
    // the processor
    float y = 206;
    text(c, x, y, 28, "CPU", C_TEXT, C_BACK);
    cat(cat_u(t, meters.cpu), "%");
    text(c, x + 72, y, 28, t, level(meters.cpu), C_BACK);
    if (meters.mhz) cat(cat_u(t, meters.mhz), " MHz"), text(c, r - text_w(t, 24), y + 4, 24, t, C_TEXT, C_BACK);
    y += 38;
    const u32 n = meters.ncores ? meters.ncores : 1;
    const float bw = (w - (n - 1) * 10) / n, bh = 60;
    for (u32 k = 0; k < meters.ncores; k++) {
        const float bx = x + k * (bw + 10), hgt = bh * meters.core[k] / 100.0f;
        fill(c, bx, y, bw, bh, C_ROW);
        frame(c, bx, y, bw, bh, 1, C_LINE);
        if (hgt > 0.5f) fill(c, bx + 1, y + bh - hgt, bw - 2, hgt, level(meters.core[k]));
        cat_u(t, k);
        text(c, bx + (bw - text_w(t, 18)) / 2, y + bh + 2, 18, t, C_DIM, C_BACK);
    }
    y += bh + 26;
    cat_perf(t, meters.perf);
    text(c, x, y, 22, t, C_DIM, C_BACK);
    // the graphics processor
    y += 40;
    text(c, x, y, 28, "GPU", C_TEXT, C_BACK);
    if (meters.gpu >= 0) cat(cat_u(t, (u64)meters.gpu), "%");
    else cat(t, nx2_panel && (nx2_show & SHOW_GPU) ? "not known" : "off (Show: GPU)");
    text(c, x + 72, y, 28, t, meters.gpu >= 0 ? level((u32)meters.gpu) : C_DIM, C_BACK);
    y += 36;
    fill(c, x, y, w, 12, C_ROW);
    if (meters.gpu > 0) fill(c, x, y, w * meters.gpu / 100.0f, 12, level((u32)meters.gpu));
    y += 18;
    cat(cat_u(cat(cat_u(cat(t, "Graphics memory: "), meters.gmem_used), " of "), meters.gmem_most), " MB");
    text(c, x, y, 22, t, C_DIM, C_BACK);
    // the memory
    y += 38;
    text(c, x, y, 28, "RAM", C_TEXT, C_BACK);
    if (meters.ram >= 0) cat(cat_u(t, (u64)meters.ram), "%");
    else cat(t, "not known");
    text(c, x + 72, y, 28, t, meters.ram >= 0 ? level((u32)meters.ram) : C_DIM, C_BACK);
    y += 34;
    fill(c, x, y, w, 12, C_ROW);
    if (meters.ram > 0) fill(c, x, y, w * meters.ram / 100.0f, 12, level((u32)meters.ram));
    y += 18;
    if (meters.ram >= 0) cat(cat_ram(cat(t, "Used: ")), " for the game");
    else cat(cat_gb(t, meters.ram_most), " for the game");
    text(c, x, y, 22, t, C_DIM, C_BACK);
    // the picture and the mode
    y += 30;
    e = cat(t, "Picture: ");
    if (rres.w > 0) e = cat(cat_u(cat(cat_u(cat(e, "3D "), (u64)rres.w), "x"), (u64)rres.h), ", shown ");
    cat_u(cat(cat_u(e, (u64)vis_w), "x"), (u64)vis_h);
    text(c, x, y, 24, t, C_TEXT, C_BACK);
    y += 30;
    cat_mode(cat(t, "Mode: "));
    text(c, x, y, 24, t, C_TEXT, C_BACK);
}
static void menu_draw(void) {
    Canvas *c = &menu.c;
    const float W = c->w / c->s, H = 720;
    fill(c, 0, 0, W, H, C_BACK);
    // the heading
    text(c, 64, 28, 32, menu.page == PAGE_PATCHES ? "Game settings  >  Patches" : menu.page ? "Game settings  >  Performance panel" : "Game settings", C_TEXT, C_BACK);
    const float tw = text_w("nx2-flow loader", 22);
    text(c, W - 64 - tw, 36, 22, "nx2-flow loader", C_DIM, C_BACK);
    fill(c, 30, 88, W - 60, 1.5f, C_HEAD);
    menu_meters(c);
    fill(c, 400, 104, 1.5f, 530, C_LINE);
    // the rows, MENU_SHOWN of them at a time
    const int rows = menu_rows();
    menu.rows_x = 420, menu.rows_w = W - 420 - 64, menu.row_y0 = 108, menu.row_h = 54;
    if (menu.sel < menu.top) menu.top = menu.sel;
    if (menu.sel >= menu.top + MENU_SHOWN) menu.top = menu.sel - MENU_SHOWN + 1;
    if (menu.top > rows - MENU_SHOWN) menu.top = rows > MENU_SHOWN ? rows - MENU_SHOWN : 0;
    static const char *const main_labels[ROWS_MAIN] = {"Frame rate", "Console mode", "Variable refresh (VRR)", "CPU boost",
                                                       "Docked speeds in handheld", "More CPU cores", "FSR 1 (sharper picture)", "Compat memory", "Performance panel", "Panel settings", "Patches", "Back to the game"};
    static const char *const panel_labels[ROWS_PANEL] = {"Opacity", "Panel mode", "Show: frame rate", "Show: CPU", "Show: GPU", "Show: RAM", "Show: resolution",
                                                         "Show: console mode", "Show: graphs", "Background", "Back"};
    static const char *const panel_modes[5] = {"Frame rate", "Compact", "Full", "Graphs", "Custom"};
    static const char *const rates[3] = {"Game's own", "Unlocked", "120 (experimental)"};
    static const char *const modes[3] = {"The console's", "Handheld", "Docked"};
    static const char *const vrrs[3] = {"Unchanged", "On", "Off"};
    static const char *const opac[4] = {"Solid", "75%", "50%", "25%"};
    int op = 0;
    while (op < 3 && opacities[op] > nx2_hud_alpha) op++;
    // (a row that is on or off: a switch, -1 for none)
    int sw[MENU_ROWS];
    const char *values[MENU_ROWS];
    const char *const *labels = menu.page ? panel_labels : main_labels;
    static const char *patch_labels[MENU_ROWS];
    static char patch_names[NX2_PATCHES][128], patches_on[32], compat_mb[32];
    for (int k = 0; k < MENU_ROWS; k++) sw[k] = -1, values[k] = "";
    const int count = nx2_patch_count;
    if (menu.page == PAGE_PATCHES) {
        labels = patch_labels;
        for (int k = 0; k < count; k++) {
            const Nx2Patch *p = &nx2_patches[k];
            patch_labels[k] = fitted(patch_names[k], *p->folder ? p->folder : "Loose patches", 28, menu.rows_w - 24 - 230);
            if (p->want == 2) values[k] = "Some on";
            else if (p->want != p->applied) values[k] = p->want ? "On after a restart" : "Off after a restart";
            else sw[k] = p->want;
        }
        patch_labels[count] = "Back";
    } else if (!menu.page) {
        int on = 0;
        for (int k = 0; k < count; k++) on += nx2_patches[k].want != 0;
        if (count) cat(cat_u(cat(cat_u(patches_on, (u64)on), " of "), (u64)count), patches_waiting() ? " on (restart)  >" : " on  >");
        values[ROW_PATCHES] = count ? patches_on : "None";
        values[0] = rates[fps_unlock % 3], values[1] = modes[nx2_mode_forced % 3], values[2] = vrrs[nx2_vrr % 3];
        values[3] = !real_boost ? "Not available" : nx2_boost ? "Always on (slower GPU)" : "Game's own";
        static const char *const hhboosts[7] = {"On", "On", "On: for handheld only", "On: waiting for a charger", "Paused: hot", "Stopped: CPU slowed", "Not possible"};
        values[ROW_HHBOOST] = !nx2_hhboost ? "Off" : hhboosts[nx2_hhboost_state % 7];
        if (nx2_wide_ok) sw[ROW_CORES] = nx2_wide != 0;
        else values[ROW_CORES] = "Not available";
        static const char *const fsrs[3] = {"Off", "On", "On, sharper"};
        values[ROW_FSR] = fsr_available() ? fsrs[nx2_fsr % 3] : "Not available";
        if (!nx2_compat) values[ROW_COMPAT] = "Not available";
        else {
            char *e = nx2_compat_mb_want ? cat(cat_u(compat_mb, (u64)nx2_compat_mb_want), " MB") : cat(compat_mb, "Automatic");
            if (nx2_compat_mb_want != nx2_compat_mb_was) cat(e, " (restart)");
            values[ROW_COMPAT] = compat_mb;
        }
        sw[ROW_PANEL_ON] = panel_items() != 0;
        values[ROW_PANEL_PAGE] = ">";
    } else {
        values[0] = !fps.rb_ok ? "Solid (not possible)" : opac[op];
        values[1] = panel_modes[nx2_hud_mode >= 0 && nx2_hud_mode < 5 ? nx2_hud_mode : 4];
        sw[2] = nx2_fps_view != 0;
        for (int k = 0; k < 6; k++) sw[3 + k] = (nx2_show & (SHOW_CPU << k)) != 0;
        values[9] = nx2_hud_back ? "Behind each line" : "One box";
    }
    for (int i = 0; i < MENU_SHOWN && menu.top + i < rows; i++) {
        const int k = menu.page ? menu.top + i : main_row(menu.top + i);
        const float y = menu.row_y0 + i * menu.row_h;
        const u32 back = menu.top + i == menu.sel ? C_ROW : C_BACK;
        fill(c, menu.rows_x, y, menu.rows_w, menu.row_h, back);
        if (i == 0) fill(c, menu.rows_x, y, menu.rows_w, 1, C_LINE);
        fill(c, menu.rows_x, y + menu.row_h - 1, menu.rows_w, 1, C_LINE);
        text(c, menu.rows_x + 24, y + 11, 28, labels[k], C_TEXT, back);
        if (sw[k] >= 0) toggle(c, menu.rows_x + menu.rows_w - 24, y + 11, sw[k], back);
        else if (*values[k]) text(c, menu.rows_x + menu.rows_w - 24 - text_w(values[k], 28), y + 11, 28, values[k], C_ACCENT, back);
    }
    // (where the list is: a bar at its right, when it doesn't all fit)
    const float lh = MENU_SHOWN * menu.row_h, bx = menu.rows_x + menu.rows_w + 14;
    if (rows > MENU_SHOWN) {
        fill(c, bx, menu.row_y0, 4, lh, C_ROW);
        fill(c, bx, menu.row_y0 + lh * menu.top / rows, 4, lh * MENU_SHOWN / rows, C_DIM);
    }
    // what the chosen row does
    static const char *const about_main[ROWS_MAIN][2] = {
        {"Unlocked: no wait of the game's own, up to the screen's 60 Hz. 120: the", "screen is asked for 120 Hz too. Experimental: a game may run too fast."},
        {"Changes only the picture the game makes (its size and detail), not the", "console's speeds. For those: Docked speeds in handheld."},
        {"Lets the screen follow the game's frame rate when it drops.", "The handheld screen has it; most TVs don't. Unchanged: as set."},
        {"Always on: a faster CPU, but the system slows the GPU down for it.", "Made for loading screens: most games lose frames while playing."},
        {"In handheld ON A CHARGER, the speeds the console uses docked: a faster", "GPU, more heat. Nothing on the battery (it'd be slower), nor docked."},
        {"The game's threads also on cores 3 to 5, its main thread alone on", "core 0. May help a game slow on the CPU; if it crashes, turn it off."},
        {"AMD's FSR 1: a game that shows 720p is made 1080p, then sharpened;", "one at 1080p is sharpened only. Costs some GPU."},
        {"Kept for the graphics code. Less gives the game more, for big mods. TOO", "LITTLE MAY CRASH the game, even hours later. Applied at the next start."},
        {"The panel at the top left of the screen, on or off. What it shows", "is kept: Panel settings."},
        {"What the panel shows, its look and how much of the game", "shows through it."},
        {"The game's patches (frame rate, resolution and others), on or off.", "They are applied as the game starts: a change needs a restart."},
        {"Closes this menu. Hold + and - for two seconds", "to open it again."}};
    static const char *const about_panel[ROWS_PANEL][2] = {
        {"How much the panel's background hides the game. See-through: the", "game under it shows a frame late, and costs a little more."},
        {"Frame rate, Compact (one line), Full, Graphs (the last 30 seconds).", "A touch on the panel takes the next. Custom: the rows below."},
        {"The pictures a second, in the panel at the top left", "of the screen."},
        {"How busy the processor's cores are (each thread of the game's on the", "core it prefers), their clock and the console's speeds, in the panel."},
        {"How busy the graphics processor is with the game's frames, and its", "memory in use, in the panel. Measured only while this is on."},
        {"The memory the game has used since it started, of all it can use, in", "the panel. What it used and gave back still counts."},
        {"The size of the picture the screen shows,", "in the panel."},
        {"Docked or handheld, as the game is told,", "in the panel."},
        {"Graphs of the frame rate, the CPU and the GPU", "over the last 30 seconds, in the panel."},
        {"Behind each line: the box only as wide as each line, so the panel", "covers less of the game."},
        {"Back to the game's settings.", ""}};
    // (a game that never asks for the load boost has nothing of it to keep on: said so where the row's help is)
    static const char *const no_boost[2] = {"Not available: this game never asks for the load boost (it has", "no call for it), so there is nothing to keep on."};
    static const char *const about_patch[3][2] = {
        {"On or off for the next start: the game goes on as it is until then.", "Only the patches made for this version of the game are listed."},
        {"Its files couldn't be renamed on the card: nothing was changed.", ""},
        {"Back to the game's settings. What was chosen stays,", "for the next time the game starts."}};
    const int sel = main_row(menu.sel);
    const char *const *ab = menu.page == PAGE_PATCHES ? about_patch[menu.sel >= count ? 2 : nx2_patches[menu.sel].failed ? 1 : 0] : menu.page ? about_panel[menu.sel] : !real_boost && sel == 3 ? no_boost : about_main[sel];
    const float ay = menu.row_y0 + MENU_SHOWN * menu.row_h + 18;
    text(c, menu.rows_x + 8, ay, 24, ab[0], C_DIM, C_BACK);
    text(c, menu.rows_x + 8, ay + 32, 24, ab[1], C_DIM, C_BACK);
    // the bottom: the buttons
    fill(c, 30, H - 72, W - 60, 1.5f, C_HEAD);
    if (restart_waiting()) text(c, 64, H - 52, 24, "Some changes wait for a restart: close the game and open it again", C_WARN, C_BACK);
    else text(c, 64, H - 52, 24, "The game waits while this menu is open", C_DIM, C_BACK);
    button(c, W - 64, H - 52, "B", "Back");
    button(c, W - 64 - text_w("Back", 26) - 70, H - 52, "A", "OK");
    menu_rows_border(armGetSystemTick());
}

// A finger on the menu: a touch on a row chooses it as A does, one on "Back" is B, and a finger moved up or down scrolls the rows.
// The buttons it stands for; *redraw when the rows moved.
static struct {
    int down, moved, ready;
    float x0, y0;
    int top0;
} mt;
static u64 menu_touch(const s32 vis[4], int ready, int *redraw) {
    u32 tx = 0, ty = 0;
    const int now = ov_touch(&tx, &ty);
    const float s = menu.c.s * menu.up, W = menu.c.w / menu.c.s, w = menu.c.w * menu.up, h = menu.c.h * menu.up;
    static float x, y;
    if (now) {
        x = (tx * (float)vis[2] / 1280 - (vis[2] - w) / 2) / s;
        y = (ty * (float)vis[3] / 720 - (vis[3] - h) / 2) / s;
    }
    if (!now && !mt.down) mt.ready = ready;  // (a finger there since before the menu opened isn't a choice)
    if (!mt.ready) {
        mt.down = now;
        return 0;
    }
    if (now && !mt.down) {
        mt.down = 1, mt.moved = 0, mt.x0 = x, mt.y0 = y, mt.top0 = menu.top;
        return 0;
    }
    const int rows = menu_rows(), most = rows > MENU_SHOWN ? rows - MENU_SHOWN : 0;
    if (now) {
        const float d = mt.y0 - y;
        if (d > 20 || d < -20 || x - mt.x0 > 40 || mt.x0 - x > 40) mt.moved = 1;
        if (mt.moved) {
            int top = mt.top0 + (int)(d / menu.row_h + (d < 0 ? -0.5f : 0.5f));
            top = top < 0 ? 0 : top > most ? most : top;
            if (top != menu.top) {
                menu.top = top, *redraw = 1;
                if (menu.sel < top) menu.sel = top;
                if (menu.sel >= top + MENU_SHOWN) menu.sel = top + MENU_SHOWN - 1;
            }
        }
        return 0;
    }
    if (!mt.down) return 0;
    mt.down = 0;
    if (mt.moved) return 0;
    if (y >= 720 - 72) return x >= W - 64 - text_w("Back", 26) - 60 ? HidNpadButton_B : 0;
    if (x < menu.rows_x || x >= menu.rows_x + menu.rows_w || y < menu.row_y0) return 0;
    const int row = menu.top + (int)((y - menu.row_y0) / menu.row_h);
    if (row >= rows || row >= menu.top + MENU_SHOWN) return 0;
    menu.sel = row, *redraw = 1;
    return HidNpadButton_A;
}

// The menu, run on the game's thread that shows pictures, just after it showed one: the game waits here until the menu is closed.
static void menu_run(u64 queue, u64 window, u64 last, Fn4 present) {
    if (fps.state != 1 || !fps.acquire || !fps.sync_init || !fps.sync_wait) {
        nx2_log("[overlay] the menu can't be shown: the game's driver lacks a function it needs\n");
        return;
    }
    u32 w = 0;
    while (w < fps_wins_count && fps_wins[w].window != window) w++;
    if (w == fps_wins_count || last >= fps_wins[w].count) return;
    if (ov_format(w, fps_wins[w].tex[last]) == OV_NO_FORMAT) return;
    if (!fps.sync_made) {
        STEP("the menu's sync");
        if (!(fps.sync_init((u64)fps.sync, (u64)fps_device, 0, 0, 0, 0) & 0xFF)) {
            nx2_log("[overlay] the menu's sync couldn't be made\n");
            return;
        }
        fps.sync_made = 1;
    }
    s32 v[4];
    ov_visible(window, fps_wins[w].tex[last], v);
    menu.c.w = v[2] < MENU_MAX_W ? v[2] : MENU_MAX_W, menu.c.h = v[3] < MENU_MAX_H ? v[3] : MENU_MAX_H;
    menu.c.px = (u32 *)(fps.storage + OV_MENU_AT), menu.c.s = menu.c.h / 720.0f;
    menu.c.pf = ov_format(w, fps_wins[w].tex[last]);
    memset(&mt, 0, sizeof mt);
    const u32 hidden0 = input_hidden;
    menu.up = big_scale(fps_wins[w].tex[last], v);
    const s32 mw = menu.up > 1 ? big_px(menu.c.w, menu.up) : menu.c.w, mh = menu.up > 1 ? big_px(menu.c.h, menu.up) : menu.c.h;
    const s32 region[6] = {v[0] + (v[2] - mw) / 2, v[1] + (v[3] - mh) / 2, 0, mw, mh, 1}, image[6] = {0, 0, 0, menu.c.w, menu.c.h, 1};
    menu.sel = 0, menu.top = 0, menu.page = 0;
    if (!fps.fsync_made && fps.fence && fps.flush) fps.fsync_made = (fps.sync_init((u64)fps.fsync, (u64)fps_device, 0, 0, 0, 0) & 0xFF) != 0;
    fps.fenced = 0;
    menu_open = 1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (int k = 0; k < 200 && meters.updating; k++) svcSleepThread(1000000);  // (the meters' look under way, finished first)
    menu_draw();
    nx2_log("[overlay] the menu is open (%ux%u); the game waits\n", (u64)menu.c.w, (u64)menu.c.h), nx2_log_settle();
    const u64 PLUS = HidNpadButton_Plus, MINUS = HidNpadButton_Minus, A = HidNpadButton_A, B = HidNpadButton_B;
    const u64 UP = HidNpadButton_AnyUp, DOWN = HidNpadButton_AnyDown, LEFT = HidNpadButton_AnyLeft, RIGHT = HidNpadButton_AnyRight;
    const u64 ALL = PLUS | MINUS | A | B | UP | DOWN | LEFT | RIGHT | HidNpadButton_X | HidNpadButton_Y;
    u64 prev = ov_buttons();
    int opening = 1, closing = 0, shown = 0;
    for (u32 n = 0; n < 60u * 60 * 30; n++) {  // (half an hour at most)
        const u64 b = ov_buttons();
        u64 pressed = b & ~prev;
        prev = b;
        int redraw = 0;
        pressed |= menu_touch(v, !opening && !closing, &redraw);
        if (opening) opening = (b & (ov_opened_by ? ov_opened_by : PLUS | MINUS)) != 0;  // (the buttons that opened it, let go first)
        else if (closing) {
            if (!(b & ALL) && !mt.down) break;  // (and the ones that closed it: the game sees none of them)
        } else if (pressed || redraw) {
            int changed = 1;
            const int rows = menu_rows(), page_row = menu.page == PAGE_PATCHES ? ROW_PATCHES : ROW_PANEL_PAGE;
            if (!pressed) changed = 1;  // (the rows scrolled by a finger)
            else if (pressed & UP) menu.sel = (menu.sel + rows - 1) % rows;
            else if (pressed & DOWN) menu.sel = (menu.sel + 1) % rows;
            else if ((pressed & (B | PLUS)) && menu.page) menu.page = 0, menu.sel = main_pos(page_row), menu.top = 0;
            else if (pressed & (B | PLUS)) closing = 1, changed = 0;
            else if ((pressed & (A | LEFT | RIGHT)) && !menu.page) {
                const int back = (pressed & LEFT) != 0, row = main_row(menu.sel);
                if (row == 0) fps_unlock = (fps_unlock + (back ? 2 : 1)) % 3;
                else if (row == 1) nx2_mode_forced = (nx2_mode_forced + (back ? 2 : 1)) % 3, mode_chosen();
                else if (row == 2) nx2_vrr = (nx2_vrr + (back ? 2 : 1)) % 3;
                else if (row == 3) nx2_boost = real_boost ? !nx2_boost : 0;
                else if (row == ROW_HHBOOST) nx2_hhboost = !nx2_hhboost;
                else if (row == ROW_CORES) {
                    if (nx2_wide_ok) nx2_wide_switch(!nx2_wide);
                    else changed = 0;
                }
                else if (row == ROW_FSR) {
                    if (fsr_available()) nx2_fsr = (nx2_fsr + (back ? 2 : 1)) % 3;
                    else changed = 0;
                } else if (row == ROW_COMPAT) {  // (for the next start; a size written by hand goes on to automatic)
                    const int now = nx2_compat_mb_want;
                    if (nx2_compat) nx2_compat_mb_want = back ? (now == 2048 ? 0 : now == 1536 ? 2048 : 1536) : (now == 2048 ? 1536 : now ? 0 : 2048);
                    else changed = 0;
                } else if (row == ROW_PANEL_ON) {  // (off: hidden, what it shows kept; on: as it was, or the frame rate when nothing was chosen)
                    if (panel_items()) nx2_panel = 0;
                    else {
                        nx2_panel = 1;
                        if (!((nx2_fps_view ? 1 : 0) | nx2_show)) nx2_hud_set_mode(0);
                    }
                } else if (row == ROW_PANEL_PAGE) {
                    if (back) changed = 0;
                    else menu.page = PAGE_PANEL, menu.sel = 0, menu.top = 0;
                } else if (row == ROW_PATCHES) {
                    if (back || !nx2_patch_count) changed = 0;
                    else menu.page = PAGE_PATCHES, menu.sel = 0, menu.top = 0;
                } else if (row == ROWS_MAIN - 1 && (pressed & A)) closing = 1;
                else changed = 0;
            } else if ((pressed & (A | LEFT | RIGHT)) && menu.page == PAGE_PATCHES) {
                if (menu.sel < nx2_patch_count) patch_chosen(&nx2_patches[menu.sel]);
                else if (menu.sel == nx2_patch_count && (pressed & A)) menu.page = 0, menu.sel = main_pos(ROW_PATCHES), menu.top = 0;
                else changed = 0;
            } else if (pressed & (A | LEFT | RIGHT)) {  // (the panel's page: a choice there turns the panel on)
                const int back = (pressed & LEFT) != 0;
                if (menu.sel == 0) {
                    int op = 0;
                    while (op < 3 && opacities[op] > nx2_hud_alpha) op++;
                    nx2_hud_alpha = fps.rb_ok ? opacities[(op + (back ? 3 : 1)) % 4] : 100;
                } else if (menu.sel == 1) nx2_hud_set_mode(nx2_hud_mode >= 4 ? (back ? 3 : 0) : (nx2_hud_mode + (back ? 3 : 1)) % 4), nx2_panel = 1;
                else if (menu.sel == 2) nx2_fps_view = !nx2_fps_view, nx2_hud_mode = 4, nx2_panel = 1;
                else if (menu.sel >= 3 && menu.sel <= 8) nx2_show ^= 2 << (menu.sel - 3), nx2_hud_mode = 4, nx2_panel = 1;
                else if (menu.sel == 9) nx2_hud_back = !nx2_hud_back;
                else if (pressed & A) menu.page = 0, menu.sel = main_pos(ROW_PANEL_PAGE), menu.top = 0;
                else changed = 0;
            } else changed = 0;
            if (changed || redraw) {
                // (the copy of the image before, done first: drawn over while the graphics processor still copied it, it flickered)
                if (fps.fenced) fps.sync_wait((u64)fps.fsync, 100000000ull, 0, 0, 0, 0), fps.fenced = 0;
                menu_draw();
                nx2_log("[overlay] menu: page %u row %u; boost %s, panel %s, shown %x (panel mode %u, background %u, opacity %u%%); counter %s, frame rate %s, console mode %s, variable refresh %s, cores %s, FSR %u, docked speeds in handheld %u\n",
                        (u64)menu.page, (u64)menu.sel, nx2_boost ? "always" : "the game's", nx2_panel ? "on" : "off", (u64)nx2_show, (u64)nx2_hud_mode, (u64)nx2_hud_back,
                        (u64)nx2_hud_alpha, nx2_fps_view ? "on" : "off", fps_unlock == 2 ? "120 (the screen asked for 120 Hz)" : fps_unlock ? "unlocked" : "the game's own",
                        nx2_mode_forced == 2 ? "docked" : nx2_mode_forced == 1 ? "handheld" : "the console's", nx2_vrr == 1 ? "on" : nx2_vrr == 2 ? "off" : "unchanged", nx2_wide ? "wide" : "the game's", (u64)nx2_fsr, (u64)nx2_hhboost);
            }
        }
        static int failed_then;
        int failed = 0;
        for (int k = 0; k < nx2_patch_count; k++) failed += nx2_patches[k].failed;
        if (fps.fenced) fps.sync_wait((u64)fps.fsync, 100000000ull, 0, 0, 0, 0), fps.fenced = 0;
        if (failed != failed_then) failed_then = failed, menu_draw();  // (the loader's thread said so since)
        menu_rows_border(armGetSystemTick());
        // a texture of the window, the menu copied into it, shown
        int idx = -1;
        if (!shown) STEP("the menu: a texture taken");
        const u32 got = (u32)fps.acquire(window, (u64)fps.sync, (u64)&idx, 0, 0, 0);
        if (got != 0 || idx < 0 || (u32)idx >= fps_wins[w].count) {
            nx2_log("[overlay] the window gave no texture (%x, %d): the menu is closed\n", (u64)got, idx);
            break;
        }
        const u32 waited = (u32)fps.sync_wait((u64)fps.sync, 500000000ull, 0, 0, 0, 0);  // (until it is free: once a picture of the screen's)
        if (waited >= 2) nx2_log("[overlay] the texture taken for the menu wasn't free in half a second (%u)\n", (u64)waited);
        u64 h;
        if (menu.up > 1) {
            ov_begin(), big_wait();
            big_put((u64)big.tex[BIG_MENU], image, fps_wins[w].tex[idx], region);
            h = fps.end((u64)fps.cmd, 0, 0, 0, 0, 0);
        } else h = ov_record(fps_wins[w].tex[idx], region, OV_MENU_AT);
        if (h) fps.submit(queue, 1, (u64)&h, 0, 0, 0);
        if (h && fps.fsync_made) fps.fence(queue, (u64)fps.fsync, 0, 0, 0, 0), fps.flush(queue, 0, 0, 0, 0, 0), fps.fenced = 1;  // (all commands done)
        present(queue, window, (u64)idx, 0);
        if (!shown++) STEP("the menu: shown");
        if (waited >= 2) break;
    }
    fps.since = 0, fps.frames = 0;  // (the time in the menu isn't the game's)
    fps.gstarted = 0;               // (nor is the graphics processor's)
    input_back_at = armGetSystemTick() + armGetSystemTickFreq() / 5;  // (what was pressed here is still among the states the game may ask for)
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    menu_open = 0;
    nx2_log("[overlay] the menu is closed; the game goes on (it asked for the controllers or the touch screen %u times meanwhile: told of nothing pressed)\n", (u64)(input_hidden - hidden0)), nx2_log_settle();
}

// (three in turn: a frame's pixels under the panel read back into slot n % 3; the loader's thread blends the newest one read with the
// panel into one of three images, which a later frame copies over the game's)
static struct {
    u32 n;                  // (frames)
    volatile u32 frame[3];  // (the frame read back into each slot: 0 none yet, or being read)
    s32 at[3][4];           // (where it was read: x y w h)
    int hb[3];              // (the panel's image of then)
    volatile int pub;       // (the newest blend: -1 none)
    s32 uat[3][4];          // (where each blend goes)
    u32 done;               // (the newest frame blended)
    u32 blends, said;
} tr = {.pub = -1};
static u64 tr_ticks;  // (the time the blending took, for the log)
static void blend_step(void) {
    const u8 *stamp = fps.storage + OV_STAMP_AT;
    int s = -1;
    u32 best = 0;
    for (int k = 0; k < 3; k++) {
        const u32 f = __atomic_load_n(&tr.frame[k], __ATOMIC_ACQUIRE);
        if (f && (s32)(f - tr.done) > 0 && (s < 0 || (s32)(f - best) > 0) && *(volatile u64 *)(stamp + k * 16 + 8)) s = k, best = f;
    }
    if (s < 0) return;
    const s32 *g = tr.at[s];
    const int hb = tr.hb[s];
    tr.done = best;
    if (hb < 0 || hb > 1 || !hud.trans[hb] || hud.w[hb] != g[2] || hud.h[hb] != g[3]) return;
    const u32 pitch = hud.up[hb] > 1 ? HUD_MAX_W : (u32)g[2];  // (pixels from a row to the next: a texture's when it is made larger)
    const u64 t0 = armGetSystemTick();
    const u32 n = (u32)(g[2] * g[3]);
    u8 *const rb = fps.storage + OV_RB_AT + (u64)s * HUD_BYTES;
    armDCacheFlush(rb, pitch * g[3] * 4);  // (what the graphics processor wrote, not old lines of the cache)
    const int pub = __atomic_load_n(&tr.pub, __ATOMIC_ACQUIRE), u = pub < 0 ? 0 : (pub + 1) % 3;
    u32 *const out = (u32 *)(fps.storage + OV_UPL_AT + (u64)u * HUD_BYTES);
    if (pitch == (u32)g[2]) hud_blend(out, hud_src[hb], (const u32 *)rb, n);
    else
        for (s32 r = 0; r < g[3]; r++) hud_blend(out + (size_t)r * pitch, hud_src[hb] + (size_t)r * g[2], (const u32 *)rb + (size_t)r * pitch, (u32)g[2]);
    memcpy(tr.uat[u], g, sizeof tr.uat[u]);
    __atomic_store_n(&tr.pub, u, __ATOMIC_RELEASE);
    tr_ticks += armGetSystemTick() - t0, tr.blends++;
    if (tr.blends == 1 || tr.blends == 600) {
        nx2_log("[overlay] see-through panel: %u blends of %ux%u, %u us each\n", (u64)tr.blends, (u64)g[2], (u64)g[3],
                (u64)(armTicksToNs(tr_ticks) / 1000 / tr.blends));
    }
}
static int tr_wanted(void) { return nx2_hud_alpha < 100 && fps.rb_ok && !menu_open && drawn_items(); }
// (the loader's thread that blends: on the meters' core, each 2 ms while the panel is see-through)
static void blend_main(void *arg) {
    (void)arg;
    for (;;) {
        const int on = tr_wanted();
        svcSleepThread(on ? 2000000 : 50000000);
        if (on) blend_step();
        else tr.pub = -1;
    }
}

// The panel on a picture larger than 1080p (nvnbig.h): the same steps as fps_present's end, with copies that make it larger
static void hud_larger(u64 queue, u64 tex, const s32 v[4], int hb, float up) {
    const s32 hw = hud.w[hb], hh = hud.h[hb], W = big_px(hw, up), H = big_px(hh, up), m = big_px(16, up);
    if (W > v[2] || H > v[3]) return;
    const s32 x = v[0] + m, y = v[3] <= H + 2 * m ? v[1] : ov_top_first ? v[1] + m : v[1] + v[3] - m - H;
    const s32 image[6] = {0, 0, 0, hw, hh, 1}, place[6] = {x, y, 0, W, H, 1};
    const int see = hud.trans[hb] && tr_wanted();
    const u32 s = tr.n % 3;
    int use = -1;
    if (see) {
        __atomic_store_n(&tr.frame[s], 0, __ATOMIC_RELEASE);
        memset(fps.storage + OV_STAMP_AT + s * 16, 0, 16);
        tr.at[s][0] = x, tr.at[s][1] = y, tr.at[s][2] = hw, tr.at[s][3] = hh, tr.hb[s] = hb;
        const int u = __atomic_load_n(&tr.pub, __ATOMIC_ACQUIRE);
        if (u >= 0 && tr.uat[u][0] == x && tr.uat[u][1] == y && tr.uat[u][2] == hw && tr.uat[u][3] == hh) use = u;
    }
    ov_begin(), big_wait();
    if (see) {
        big_put(tex, place, (u64)big.tex[BIG_RB + s], image);
        fps.report((u64)fps.cmd, 0, fps.gpu + OV_STAMP_AT + s * 16, 0, 0, 0);
    }
    if (use >= 0) big_put((u64)big.tex[BIG_UPL + use], image, tex, place);
    else
        for (int k = 0; k < hud.nb[hb] && k < BANDS; k++) {
            const s32 y0 = big_px(hud.by[hb][k], up), y1 = big_px(hud.by[hb][k] + hud.bh[hb][k], up);
            const s32 a[6] = {0, hud.by[hb][k], 0, hud.bw[hb][k], hud.bh[hb][k], 1}, b[6] = {x, y + y0, 0, big_px(hud.bw[hb][k], up), y1 - y0, 1};
            big_put((u64)big.tex[BIG_HUD + hb], a, tex, b);
        }
    const u64 h = fps.end((u64)fps.cmd, 0, 0, 0, 0, 0);
    if (!h) return;
    fps.submit(queue, 1, (u64)&h, 0, 0, 0);
    if (see) tr.n++, __atomic_store_n(&tr.frame[s], tr.n ? tr.n : 1, __ATOMIC_RELEASE);
}

static void fps_present(u64 queue, u64 window, u64 index) {
    if (!fps.state) fps_setup();
    if (fps.state != 1 || index >= 8) return;
    const u64 now = armGetSystemTick(), freq = armGetSystemTickFreq();
    // the menu: any of its combinations, held for its time (none: at once)
    const u64 b = ov_buttons();
    static u64 let_go;  // (the buttons of a combination that was whole, until the last of them is let go)
    let_go = combo_in(b) | (b & let_go ? let_go : 0);
    combo_held = let_go != 0;
    for (int k = 0; k < ov_combos; k++) {
        if ((b & ov_combo[k].buttons) != ov_combo[k].buttons) {
            ov_combo[k].held_since = 0, ov_combo[k].armed = 1;
            continue;
        }
        if (!ov_combo[k].armed || fps.want_menu) continue;
        if (!ov_combo[k].held_since) ov_combo[k].held_since = now;
        if (now - ov_combo[k].held_since >= ov_combo[k].wait_ticks) {
            fps.want_menu = 1, ov_opened_by = ov_combo[k].buttons;
            ov_combo[k].armed = 0, ov_combo[k].held_since = 0;
        }
    }
    // the frame rate: the game's own present interval, or 0 (at most 120 a second, paced here)
    if (fps.interval && fps.interval_now != (fps_unlock != 0)) {
        fps.interval(window, fps_unlock ? 0 : (u64)game_interval, 0, 0, 0, 0);
        nx2_log("[overlay] the present interval: %u%s\n", (u64)(fps_unlock ? 0 : game_interval), fps_unlock ? " (as fast as the screen shows)" : " (the game's own)");
        fps.interval_now = fps_unlock != 0;
    }
#ifdef __SWITCH2__
    // "120 (experimental)": the display service asked for 120 Hz as a Switch 2 game asks (svc.c), withdrawn with another mode. The
    // screen changes where the system and the screen allow it (the handheld screen); a TV at 60 Hz stays so.
    if (nx2_vi2_session && fps.asked_120 != (fps_unlock == 2) && (fps_unlock == 2 || fps.asked_120 == 1)) {
        u32 hz;
        int vrr;
        const u32 rc = nx2_vi2_set(fps_unlock == 2 ? 2 : nx2_vi2_compat_allowed, 2, &hz, &vrr);
        fps.asked_120 = fps_unlock == 2;
        screen_hz = hz, screen_vrr = vrr;
        nx2_log("[overlay] the display service %s 120 Hz: result %x; the screen now: %u Hz%s\n", fps.asked_120 ? "asked for" : "told no more of",
                (u64)rc, (u64)hz, vrr ? ", variable refresh" : "");
        fps.recheck_at = now + freq;
    }
    // Variable refresh (the handheld screen has it; a TV at 60 Hz doesn't): allowed or not as a Switch 2 game says it, rate bit 63.
    // ("Unchanged" after a choice, where nnCompat never said its own: nothing to give back; it stays until the game starts again)
    if (nx2_vi2_session && fps.vrr_sent != nx2_vrr && !nx2_vrr && !nx2_vi2_compat_said) fps.vrr_sent = 0;
    if (nx2_vi2_session && fps.vrr_sent != nx2_vrr) {
        const u64 VRR = 1ull << 63;
        u32 hz;
        int vrr;
        const u32 rc = nx2_vi2_set(nx2_vrr == 1 ? VRR : nx2_vrr == 2 ? 0 : nx2_vi2_compat_allowed, VRR, &hz, &vrr);
        fps.vrr_sent = nx2_vrr;
        screen_hz = hz, screen_vrr = vrr;
        nx2_log("[overlay] variable refresh %s: result %x; the screen now: %u Hz%s\n",
                nx2_vrr == 1 ? "allowed" : nx2_vrr == 2 ? "not allowed" : "as the compat code left it", (u64)rc, (u64)hz, vrr ? ", variable refresh" : "");
        fps.recheck_at = now + freq;
    }
    if (fps.recheck_at && now >= fps.recheck_at) {
        int vrr;
        screen_hz = nx2_vi2_refresh(&vrr);
        screen_vrr = vrr;
        fps.recheck_at = 0;
        nx2_log("[overlay] a second later, the screen: %u Hz%s\n", (u64)screen_hz, vrr ? ", variable refresh" : "");
    }
#endif
    // the load boost: always on, or as the game asks (its own calls, below; here a choice in the menu takes effect)
    if (real_boost && boost_sent != (nx2_boost ? boost_used : boost_game)) {
        boost_sent = nx2_boost ? boost_used : boost_game;
        real_boost(boost_sent);
        nx2_log("[overlay] the load boost: %u asked (%s)\n", (u64)boost_sent, nx2_boost ? "always on" : "the game's own");
    }
    if (fps_unlock && fps.last_present) {
        const u64 least = freq / 120, since = now - fps.last_present;
        if (since < least) svcSleepThread((s64)armTicksToNs(least - since));
    }
    fps.last_present = armGetSystemTick();
    // the pictures a second
    fps.frames++;
    if (!fps.since) fps.since = now;
    const u64 ticks = now - fps.since;
    if (ticks >= freq / 2) {
        fps.last_figure = (u32)((fps.frames * freq + ticks / 2) / ticks);
        fps_target_update(fps.last_figure);
        res_on = nx2_renderres && nx2_panel && (nx2_show & SHOW_RES) && nx2_hud_mode != 1;
        res_look(vis_w, vis_h);
        fps.frames = 0, fps.since = now;
    }
    u32 w = 0;
    while (w < fps_wins_count && fps_wins[w].window != window) w++;
    if (w < fps_wins_count && index < fps_wins[w].count) fsr_picture((int)w, queue, window, fps_wins[w].tex[index]);
    gpu_frame_ends(queue);
    if (w == fps_wins_count || index >= fps_wins[w].count) {
        static int said;
        if (!said++) nx2_log("[overlay] the window shown (%x) isn't one whose textures were seen: no panel on it\n", window);
        return;
    }
    s32 v[4];
    ov_visible(window, fps_wins[w].tex[index], v);
    vis_w = v[2], vis_h = v[3];
    const int pf = ov_format(w, fps_wins[w].tex[index]);
    if (pf == OV_NO_FORMAT) return;
    const float up = big_scale(fps_wins[w].tex[index], v);
    if (pf != ov_pf || up != hud_up) {  // (the panel drawn so far is in another layout: the next look draws it anew)
        ov_pf = pf, hud_up = up;
        __atomic_store_n(&hud.shown, -1, __ATOMIC_RELEASE), tr.pub = -1;
    }
    const int hb = __atomic_load_n(&hud.shown, __ATOMIC_ACQUIRE);
    if (!drawn_items() || hb < 0) return;
    const s32 hw = hud.w[hb], hh = hud.h[hb];
    if (hw <= 0 || hh <= 0 || hw > v[2] || hh > v[3] || hud.up[hb] != up) return;
    if (up > 1) {
        hud_larger(queue, fps_wins[w].tex[index], v, hb, up);
        return;
    }
    const s32 x = v[0] + 16, y = v[3] <= hh + 32 ? v[1] : ov_top_first ? v[1] + 16 : v[1] + v[3] - 16 - hh;
    if (hud.trans[hb] && tr_wanted() && hw * hh * 4 <= HUD_BYTES) {
        // see-through: the pixels under the panel read back (and a report once they are), then the newest blend for this place,
        // or the panel as it is while there is none yet
        const u64 tex = fps_wins[w].tex[index];
        const u32 s = tr.n % 3;
        __atomic_store_n(&tr.frame[s], 0, __ATOMIC_RELEASE);
        memset(fps.storage + OV_STAMP_AT + s * 16, 0, 16);
        tr.at[s][0] = x, tr.at[s][1] = y, tr.at[s][2] = hw, tr.at[s][3] = hh, tr.hb[s] = hb;
        const s32 region[6] = {x, y, 0, hw, hh, 1};
        const int u = __atomic_load_n(&tr.pub, __ATOMIC_ACQUIRE);
        const int use = u >= 0 && tr.uat[u][0] == x && tr.uat[u][1] == y && tr.uat[u][2] == hw && tr.uat[u][3] == hh;
        ov_begin();
        fps.to_buffer((u64)fps.cmd, tex, 0, (u64)region, fps.rbgpu + (u64)s * HUD_BYTES, 0);
        fps.report((u64)fps.cmd, 0, fps.gpu + OV_STAMP_AT + s * 16, 0, 0, 0);
        if (use) fps.copy((u64)fps.cmd, fps.gpu + OV_UPL_AT + (u64)u * HUD_BYTES, tex, 0, (u64)region, 0);
        else
            for (int k = 0; k < hud.nb[hb] && k < BANDS; k++) {
                const s32 r[6] = {x, y + hud.by[hb][k], 0, hud.bw[hb][k], hud.bh[hb][k], 1};
                fps.copy((u64)fps.cmd, fps.gpu + OV_HUD_AT + (u64)hb * HUD_BYTES + hud.boff[hb][k], tex, 0, (u64)r, 0);
            }
        const u64 h = fps.end((u64)fps.cmd, 0, 0, 0, 0, 0);
        if (!h) return;
        fps.submit(queue, 1, (u64)&h, 0, 0, 0);
        tr.n++;
        __atomic_store_n(&tr.frame[s], tr.n ? tr.n : 1, __ATOMIC_RELEASE);
        return;
    }
    s32 *at = fps.hud_at[w][index][hb];
    const s32 sig = hud.sig[hb];
    if (!fps.hud_handle[w][index][hb] || at[0] != x || at[1] != y || at[2] != (hw | hh << 16) || at[3] != sig) {
        s32 regions[BANDS][6];
        u64 offsets[BANDS];
        const int nb = hud.nb[hb] < BANDS ? hud.nb[hb] : BANDS;
        for (int k = 0; k < nb; k++) {  // (the image's row r is the texture's row y + r: a band of rows from by, bw wide)
            regions[k][0] = x, regions[k][1] = y + hud.by[hb][k], regions[k][2] = 0, regions[k][3] = hud.bw[hb][k], regions[k][4] = hud.bh[hb][k];
            regions[k][5] = 1;
            offsets[k] = OV_HUD_AT + (u64)hb * HUD_BYTES + hud.boff[hb][k];
        }
        fps.hud_handle[w][index][hb] = ov_record_list(fps_wins[w].tex[index], (const s32 (*)[6])regions, offsets, nb);
        at[0] = x, at[1] = y, at[2] = hw | hh << 16, at[3] = sig;
        if (!fps.hud_handle[w][index][hb]) return;
    }
    fps.submit(queue, 1, (u64)&fps.hud_handle[w][index][hb], 0, 0, 0);
}
static void fps_after_present(u64 queue, u64 window, u64 index, Fn4 present) {
    if (!fps.want_menu) return;
    fps.want_menu = 0;
    menu_run(queue, window, index, present);
}

// ---- 120 (experimental): the game told of a screen that refreshes 120 times a second. A game paces itself on the display's vsync
// event (a thread of one waits on it, counts, and wakes its loop of frames): of two waits on that event, one waits for the real
// vsync, the next comes back half a period after it. A game that counts its time in vsyncs runs too fast with this.
static void *vsync_events[4];
static u32 (*real_get_vsync)(void *, void *);
static void (*real_wait_event)(void *);
static u64 vsync_last[4], vsync_period[4];
static u8 vsync_half[4];
static u32 get_vsync_watched(void *event, void *display) {
    const u32 r = real_get_vsync(event, display);
    if (!r)
        for (int k = 0; k < 4; k++)
            if (!vsync_events[k] || vsync_events[k] == event) {
                vsync_events[k] = event;
                nx2_log("[overlay] the game's vsync event: %p (frame rate 120 makes it come twice as often)\n", event);
                break;
            }
    return r;
}
static void wait_event_watched(void *event) {
    int k = 0;
    if (fps_unlock == 2 && event)
        while (k < 4 && vsync_events[k] != event) k++;
    if (fps_unlock != 2 || !event || k == 4) {
        real_wait_event(event);
        return;
    }
    const u64 freq = armGetSystemTickFreq();
    if (vsync_half[k]) {  // (the made-up vsync, half a period after the real one)
        vsync_half[k] = 0;
        const u64 at = vsync_last[k] + vsync_period[k] / 2, now = armGetSystemTick();
        if (now < at) svcSleepThread((s64)armTicksToNs(at - now));
        return;
    }
    real_wait_event(event);
    const u64 now = armGetSystemTick(), since = now - vsync_last[k];
    vsync_period[k] = vsync_last[k] && since > freq / 240 && since < freq / 30 ? since : freq / 60;
    vsync_last[k] = now;
    // (a screen the display service put at 120 Hz has its own vsyncs that often: none made up then, or the game would be told 240)
    const int real_120 = screen_hz == 120 || (vsync_last[k] && vsync_period[k] < freq / 90);
    vsync_half[k] = !real_120;
    static int said, said_real;
    if (!real_120 && !said++) nx2_log("[overlay] frame rate 120: the vsync waits come twice as often\n");
    if (real_120 && !said_real++) nx2_log("[overlay] frame rate 120: the screen's own vsyncs come 120 times a second; none made up\n");
}

// ---- The console's mode, as the game is told: its own (the console's), handheld or docked. The game asks nn::oe::GetOperationMode
// and GetPerformanceMode, and learns of a change from the system's notification messages (30: the operation mode changed, 31: the
// performance mode), which a thread of it reads with TryPopNotificationMessage once WaitAny says the messages' event is signalled.
// A change made in the menu is two such messages made up here, and that thread woken: its WaitAny on that multiwait comes back every
// 100 ms to look. The game then picks its size again (its docked size on the handheld screen too) and sets its layer's crop.
static int (*real_op_mode)(void), (*real_perf_mode)(void);
static u8 (*real_try_pop)(u32 *);
static void *(*real_notif_event)(void);
static void (*real_holder_init)(void *, void *), (*real_link)(void *, void *);
static void *(*real_wait_any)(void *), *(*real_timed_wait_any)(void *, s64);
static void *notif_event, *notif_holder, *notif_mw;
static u32 notif_pending;  // (bit 0: message 30 to give, bit 1: 31)
static int op_mode_watched(void) { return nx2_mode_forced ? nx2_mode_forced == 2 : real_op_mode(); }
static int perf_mode_watched(void) { return nx2_mode_forced ? nx2_mode_forced == 2 : real_perf_mode(); }
static u8 try_pop_watched(u32 *message) {
    const u32 p = __atomic_load_n(&notif_pending, __ATOMIC_ACQUIRE);
    for (u32 bit = 0; bit < 2; bit++)
        if (p & (1u << bit)) {
            __atomic_fetch_and(&notif_pending, ~(1u << bit), __ATOMIC_ACQ_REL);
            *message = 30 + bit;
            return 1;
        }
    return real_try_pop(message);
}
static void *notif_event_watched(void) {
    void *e = real_notif_event();
    notif_event = e;
    return e;
}
static void holder_init_watched(void *holder, void *event) {
    real_holder_init(holder, event);
    if (event && event == notif_event) notif_holder = holder;
}
static void link_watched(void *mw, void *holder) {
    real_link(mw, holder);
    if (holder && holder == notif_holder && mw != notif_mw) {  // (linked anew on every wait: said once)
        notif_mw = mw;
        nx2_log("[overlay] the game's thread for the system's messages waits on %p: a console mode chosen in the menu reaches it\n", mw);
    }
}
static void *wait_any_watched(void *mw) {
    if (!mw || mw != notif_mw || !real_timed_wait_any) return real_wait_any(mw);
    for (;;) {
        if (__atomic_load_n(&notif_pending, __ATOMIC_ACQUIRE)) return notif_holder;
        void *got = real_timed_wait_any(mw, 100000000ll);
        if (got) return got;
    }
}
// (the game's nn::oe::SetCpuBoostMode: what it asks is kept, and with "always on" the boost it uses is given instead of none)
static void boost_watched(int mode) {
    boost_game = mode;
    if (mode) boost_used = mode;
    boost_sent = nx2_boost ? boost_used : mode;
    real_boost(boost_sent);
}
static void layer_crop_watched(void *layer, int x, int y, int w, int h) {
    crop_layer = layer;
    if (!fsr_holds(0)) real_layer_crop(layer, x, y, w, h);
    layer_crop[0] = x, layer_crop[1] = y, layer_crop[2] = w, layer_crop[3] = h;
    nx2_log("[overlay] the game crops its layer: %d,%d %dx%d\n", (s64)x, (s64)y, (s64)w, (s64)h);
}
// (the menu's row changed: the game told, if it can be)
static void mode_chosen(void) {
    if (!real_op_mode || !notif_mw) {
        nx2_log("[overlay] console mode: the game's thread for the system's messages wasn't seen; the game learns of it when it next asks\n");
        return;
    }
    __atomic_fetch_or(&notif_pending, 3u, __ATOMIC_ACQ_REL);
}

static u64 (*real_hdr)(u64, u64, u64, u64);
static u64 hdr_watched(u64 layer, u64 encoding, u64 c, u64 d) {
    if ((u32)encoding != (u32)ov_hdr) nx2_log("[overlay] the game's layer: HDR encoding %u\n", (u64)(u32)encoding);
    ov_hdr = (int)(u32)encoding;
    return real_hdr(layer, encoding, c, d);
}
// (gl2.c asks, for a game whose graphics are its own SDK's)
void *nx2_nvn_watch(const char *name) {
#define WATCH(sym, real, mine)                         \
    if (nx2_overlay && !strcmp(name, sym)) {           \
        *(void **)&real = nx2_symbol(name);            \
        return real ? (void *)mine : NULL;             \
    }
    if (nx2_overlay) {
        void *input = input_watch(name);
        if (input) return input;
        // (the HDR encoding a game gives its layer: what the overlay's colours are put in. nn::vi::Set...HdrColorEncoding(layer, encoding))
        if (!strncmp(name, "_ZN2nn2vi", 9) && strstr(name, "HdrColorEncodingE") && strstr(name, "PNS0_5LayerE") && !strstr(name, "Linear") && !real_hdr) {
            *(void **)&real_hdr = nx2_symbol(name);
            return real_hdr ? (void *)hdr_watched : NULL;
        }
    }
    WATCH("_ZN2nn2oe16GetOperationModeEv", real_op_mode, op_mode_watched)
    WATCH("_ZN2nn2oe18GetPerformanceModeEv", real_perf_mode, perf_mode_watched)
    WATCH("_ZN2nn2oe25TryPopNotificationMessageEPj", real_try_pop, try_pop_watched)
    WATCH("_ZN2nn2oe27GetNotificationMessageEventEv", real_notif_event, notif_event_watched)
    WATCH("_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_15SystemEventTypeE", real_holder_init, holder_init_watched)
    WATCH("_ZN2nn2os19LinkMultiWaitHolderEPNS0_13MultiWaitTypeEPNS0_19MultiWaitHolderTypeE", real_link, link_watched)
    WATCH("_ZN2nn2vi12SetLayerCropEPNS0_5LayerEiiii", real_layer_crop, layer_crop_watched)
    WATCH("_ZN2nn2oe15SetCpuBoostModeENS0_12CpuBoostModeE", real_boost, boost_watched)
    if (nx2_overlay && !strcmp(name, "_ZN2nn2os7WaitAnyEPNS0_13MultiWaitTypeE")) {
        *(void **)&real_wait_any = nx2_symbol(name);
        *(void **)&real_timed_wait_any = nx2_symbol("_ZN2nn2os12TimedWaitAnyEPNS0_13MultiWaitTypeENS_8TimeSpanE");
        return real_wait_any ? (void *)wait_any_watched : NULL;
    }
#undef WATCH
    if (nx2_overlay && !strcmp(name, "_ZN2nn2vi20GetDisplayVsyncEventEPNS_2os15SystemEventTypeEPNS0_7DisplayE")) {
        real_get_vsync = (u32 (*)(void *, void *))nx2_symbol(name);
        return real_get_vsync ? (void *)get_vsync_watched : NULL;
    }
    if (nx2_overlay && !strcmp(name, "_ZN2nn2os15WaitSystemEventEPNS0_15SystemEventTypeE")) {
        real_wait_event = (void (*)(void *))nx2_symbol(name);
        return real_wait_event ? (void *)wait_event_watched : NULL;
    }
    if (strcmp(name, "nvnBootstrapLoader")) return NULL;
    nogpu = 0;
    FILE *f = fopen(NX2_F("nogpu"), "rb");
    // (the file says which: "submit", "present", or anything else for both)
    if (f) {
        char what[16] = {0};
        fread(what, 1, sizeof what - 1, f);
        fclose(f);
        nogpu = !strncmp(what, "submit", 6) ? 1 : !strncmp(what, "present", 7) ? 2 : 3;
    }
    // (<folder>/nvnnative: the game's driver as its SDK has it, with nothing of this in between. The watching stays the rule: the
    // log's pictures a second, its longest wait between two and the memory for graphics in use come from it, and so does what
    // a report of a game that ended says of its last call. For a game that the watching itself is in the way of; pull request
    // 17, by ptichalouf, after nx2-relink's pull request 27 by cosminneamtiu, which made the native way the rule.)
    if (!nogpu && !nx2_nvnlock) {
        f = fopen(NX2_F("nvnnative"), "rb");
        if (f) {
            static int said;
            fclose(f);
            if (!said++) nx2_log("[nvn] <folder>/nvnnative: the game's driver is not watched, and the log has no line of how fast the game runs\n");
            return NULL;
        }
    }
    return (void *)loader_watched;
}
#endif
