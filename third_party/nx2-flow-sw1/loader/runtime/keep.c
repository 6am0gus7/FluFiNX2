// What is changed in the overlay is kept in the game's game.cfg.
//
// The overlay's choices are plain numbers, changed on a thread of the game's or by a touch on the panel. Here the loader's log thread
// looks at them twice a second, as the text game.cfg has for each (docs/layout.md of nx2-flow: the default leaves the key out). One that
// differs from what the file has is written once it stood still for a moment: only the keys that changed, every other line as it was.
#include "nx2.h"

#ifdef NX2_LOADER
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "hhboost.h"
#include "keep.h"

int nx2_compat_mb_was, nx2_compat_mb_want;
const char *nx2_file(const char *name);  // (game.c)

enum { FRAMERATE, MODE, VRR, BOOST, HANDHELD, CORES, FSR, COMPAT, FPS, SHOW, PANEL, SHOWN, BACK, OPACITY, KEYS };
static const char *const keys[KEYS] = {"framerate", "mode", "vrr", "boost", "handheldboost", "cores", "fsr", "compat_memory",
                                       "fps", "show", "panel", "panelshown", "panelback", "opacity"};
typedef char Values[KEYS][32];
static Values kept, seen;
static int started;

static void values(Values v) {
    extern int fps_unlock, nx2_mode_forced, nx2_vrr, nx2_boost, nx2_wide, nx2_fsr, nx2_fps_view, nx2_show, nx2_hud_mode, nx2_panel, nx2_hud_back, nx2_hud_alpha;
    static const char *const items[5] = {"cpu", "gpu", "ram", "res", "mode"};
    static const char *const modes[4] = {"fps", "compact", "full", "graphs"};
    memset(v, 0, sizeof(Values));
    strcpy(v[FRAMERATE], fps_unlock == 2 ? "120" : fps_unlock ? "unlocked" : "");
    strcpy(v[MODE], nx2_mode_forced == 2 ? "docked" : nx2_mode_forced ? "handheld" : "");
    strcpy(v[VRR], nx2_vrr == 1 ? "on" : nx2_vrr ? "off" : "");
    strcpy(v[BOOST], nx2_boost ? "always" : "");
    strcpy(v[HANDHELD], nx2_hhboost ? "on" : "");
    strcpy(v[CORES], nx2_wide ? "wide" : "");
    strcpy(v[FSR], nx2_fsr == 2 ? "sharper" : nx2_fsr ? "on" : "");
    if (nx2_compat_mb_want) snprintf(v[COMPAT], sizeof v[COMPAT], "%d", nx2_compat_mb_want);
    strcpy(v[FPS], nx2_fps_view ? "on" : "");
    for (int k = 0; k < 5; k++)
        if (nx2_show & 2 << k) strcat(strcat(v[SHOW], *v[SHOW] ? "," : ""), items[k]);
    const int m = nx2_hud_mode;
    strcpy(v[PANEL], m >= 0 && m < 4 ? modes[m] : "");
    if (m == 4 && nx2_show & 64) strcat(strcat(v[SHOW], *v[SHOW] ? "," : ""), "graphs");
    strcpy(v[SHOWN], nx2_panel ? "" : "off");
    strcpy(v[BACK], nx2_hud_back ? "lines" : "");
    if (nx2_hud_alpha < 100) snprintf(v[OPACITY], sizeof v[OPACITY], "%d", nx2_hud_alpha);
}

// (the file is written beside the old one, which goes only once the new one is whole: what a stop in between left is put right here)
void nx2_keep_start(void) {
    struct stat st;
    if (stat(nx2_file("game.cfg"), &st)) rename(nx2_file("game.cfg.new"), nx2_file("game.cfg"));
    values(kept);
    memcpy(seen, kept, sizeof seen);
    started = 1;
}

static int write_changed(Values now) {
    enum { MOST = 64 << 10 };
    char *text = NULL;
    size_t n = 0;
    FILE *f = fopen(nx2_file("game.cfg"), "rb");
    if (f) {
        text = malloc(MOST + 1);
        n = text ? fread(text, 1, MOST + 1, f) : 0;
        const int bad = !text || ferror(f) || n > MOST;
        fclose(f);
        if (bad) {
            free(text);
            return -1;
        }
        text[n] = 0;
    } else {
        struct stat st;
        if (!stat(nx2_file("game.cfg"), &st)) return -1;  // (there, and not read: left alone)
    }
    f = fopen(nx2_file("game.cfg.new"), "wb");
    if (!f) {
        free(text);
        return -1;
    }
    char last = '\n';
    for (size_t at = 0; at < n;) {  // (the lines of what changed left out, the rest as it is)
        size_t end = at;
        while (end < n && text[end] != '\n') end++;
        if (end < n) end++;
        int out = 0;
        for (int k = 0; k < KEYS && !out; k++) {
            const size_t len = strlen(keys[k]);
            out = strcmp(now[k], kept[k]) && end - at > len && !memcmp(text + at, keys[k], len) && text[at + len] == '=';
        }
        if (!out) fwrite(text + at, 1, end - at, f), last = text[end - 1];
        at = end;
    }
    free(text);
    if (last != '\n') fputc('\n', f);
    for (int k = 0; k < KEYS; k++)
        if (strcmp(now[k], kept[k]) && *now[k]) fprintf(f, "%s=%s\n", keys[k], now[k]);
    const int bad = ferror(f);
    if (fclose(f) || bad) {
        remove(nx2_file("game.cfg.new"));
        return -1;
    }
    remove(nx2_file("game.cfg"));  // (the card's file system doesn't rename over a file)
    return rename(nx2_file("game.cfg.new"), nx2_file("game.cfg"));
}

void nx2_keep_step(void) {
    static u64 looked;
    static int failed;
    const u64 tick = armGetSystemTick();
    if (!started || failed || (looked && armTicksToNs(tick - looked) < 500000000ull)) return;
    looked = tick;
    static Values now;
    values(now);
    if (memcmp(now, seen, sizeof now)) {  // (still being changed: at the next look)
        memcpy(seen, now, sizeof seen);
        return;
    }
    if (!memcmp(now, kept, sizeof now)) return;
    if (write_changed(now)) {
        if (++failed) nx2_log("[overlay] game.cfg couldn't be written: what is changed here is for this run only\n");
        return;
    }
    for (int k = 0; k < KEYS; k++)
        if (strcmp(now[k], kept[k])) nx2_log("[overlay] kept in game.cfg: %s=%s\n", keys[k], now[k]);
    memcpy(kept, now, sizeof kept);
}
#endif
