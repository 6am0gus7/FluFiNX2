// The game's patches (exefs_patches) as the overlay lists them.
//
// A patch is applied as the game is loaded, so a choice made while it runs is for the next start: here its files are only renamed
// (<build id>.ips, on; <build id>.ips.off, off), as nx2-flow's menu does it. The overlay's menu runs on a thread of the game's, where
// the C library can't be used: it only says what it wants (`want`), and the loader's log thread does it.
#define _GNU_SOURCE  // (strcasestr)
#include "nx2.h"

#ifdef NX2_LOADER
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ips.h"
#include "patches.h"

Nx2Patch nx2_patches[NX2_PATCHES];
volatile int nx2_patch_count;
volatile int nx2_patches_dirty;

static char dir_at[96];
static u8 ids[16][NX2_IPS_BUILD_ID_SIZE];
static u32 ids_count;

void nx2_patches_module(const u8 *build_id) {
    if (ids_count < sizeof ids / sizeof *ids) memcpy(ids[ids_count++], build_id, NX2_IPS_BUILD_ID_SIZE);
}

// 1: a patch file for one of this game's modules, on; 2: one that is off; 0: anything else
static int patch_file(const char *name) {
    char stem[160];
    const size_t n = strlen(name);
    if (n >= sizeof stem) return 0;
    memcpy(stem, name, n + 1);
    const int off = n > 4 && !strcasecmp(stem + n - 4, ".off");
    if (off) stem[n - 4] = 0;
    for (u32 k = 0; k < ids_count; k++)
        if (nx2_ips_filename_matches(stem, ids[k])) return off ? 2 : 1;
    return 0;
}
static int there(const char *path) {
    struct stat st;
    return !stat(path, &st);
}
static void folder_of(const Nx2Patch *p, char *to, size_t size) {
    if (*p->folder) snprintf(to, size, "%s/%s", dir_at, p->folder);
    else snprintf(to, size, "%s", dir_at);
}
// What the folder has now: 1 all on, 0 all off, 2 some of each, -1 no patch for this game
static int look(const Nx2Patch *p) {
    char dir[400], path[600];
    folder_of(p, dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d) return -1;
    int on = 0, off = 0;
    for (struct dirent *e; (e = readdir(d));) {
        const int k = patch_file(e->d_name);
        if (k == 2) {  // (an old copy, off, beside the same file on: the one on is what counts)
            snprintf(path, sizeof path, "%s/%.*s", dir, (int)strlen(e->d_name) - 4, e->d_name);
            if (!there(path)) off++;
        } else if (k == 1)
            on++;
    }
    closedir(d);
    return on && off ? 2 : on ? 1 : off ? 0 : -1;
}
// One patch of its kind at a time (menu/source/library.cpp, PatchGroup: the same rule): the folder's group.txt, else its name's words
static void group_of(Nx2Patch *p) {
    char path[400], line[sizeof p->group] = "";
    snprintf(path, sizeof path, "%s/%s/group.txt", dir_at, p->folder);
    FILE *f = fopen(path, "rb");
    if (f) {
        if (!fgets(line, sizeof line, f)) line[0] = 0;
        fclose(f);
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        if (n) {
            if (strcasecmp(line, "none")) strcpy(p->group, line);
            return;
        }
    }
    const char *s = p->folder;
    if (strcasestr(s, "fps") || strcasestr(s, "framerate") || strcasestr(s, "frame-rate")) strcpy(p->group, "frame rate");
    else if (strcasestr(s, "4k")) strcpy(p->group, "resolution");
    else
        for (size_t at = 0; s[at]; at++) {
            size_t end = at;
            while (s[end] >= '0' && s[end] <= '9') end++;
            if (end - at >= 3 && end - at <= 4 && (s[end] == 'p' || s[end] == 'P')) {
                strcpy(p->group, "resolution");
                break;
            }
            if (end > at) at = end - 1;
        }
}
static int by_name(const void *a, const void *b) { return strcasecmp(((const Nx2Patch *)a)->folder, ((const Nx2Patch *)b)->folder); }
static void add(const char *folder) {
    if (nx2_patch_count >= NX2_PATCHES || strlen(folder) >= sizeof nx2_patches->folder) return;
    Nx2Patch *p = &nx2_patches[nx2_patch_count];
    memset(p, 0, sizeof *p);
    strcpy(p->folder, folder);
    const int now = look(p);
    if (now < 0) return;  // (nothing in it for this version of the game)
    p->applied = p->on = p->want = (s8)now;
    if (*folder) group_of(p);
    nx2_patch_count++;
}
// Before the game starts, with its modules loaded (their patches are applied, and their build ids are known).
void nx2_patches_look(const char *patches_dir) {
    snprintf(dir_at, sizeof dir_at, "%s", patches_dir);
    add("");
    DIR *d = opendir(dir_at);
    if (!d) return;
    char path[400];
    struct stat st;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", dir_at, e->d_name);
        if (!stat(path, &st) && S_ISDIR(st.st_mode)) add(e->d_name);
    }
    closedir(d);
    qsort(nx2_patches, (size_t)nx2_patch_count, sizeof *nx2_patches, by_name);
    nx2_log("[patch] %u patch folders for this version of the game, for the overlay's menu\n", (u64)nx2_patch_count);
}

// The files renamed, one at a time (a folder changed while it is listed could be listed wrongly).
static int switch_files(const Nx2Patch *p, int on) {
    char dir[400], from[600], to[600], aside[620];
    folder_of(p, dir, sizeof dir);
    for (int files = 0; files < 64; files++) {
        DIR *d = opendir(dir);
        if (!d) return -1;
        int found = 0;
        for (struct dirent *e; !found && (e = readdir(d));) {
            const int k = patch_file(e->d_name);
            if (k != (on ? 2 : 1)) continue;
            snprintf(from, sizeof from, "%s/%s", dir, e->d_name);
            if (on) snprintf(to, sizeof to, "%s/%.*s", dir, (int)strlen(e->d_name) - 4, e->d_name);
            else snprintf(to, sizeof to, "%s/%s.off", dir, e->d_name);
            if (on && there(to)) continue;  // (on already: an old copy)
            found = 1;
        }
        closedir(d);
        if (!found) return 0;
        if (there(to)) {  // (an old copy, off, in the way: kept, renamed aside, as the menu does)
            snprintf(aside, sizeof aside, "%s.prev", to);
            for (int n = 2; there(aside) && n < 100; n++) snprintf(aside, sizeof aside, "%s.prev%d", to, n);
            if (rename(to, aside)) return -1;
        }
        if (rename(from, to)) return -1;
    }
    return -1;
}

void nx2_patches_step(void) {
    if (!__atomic_exchange_n(&nx2_patches_dirty, 0, __ATOMIC_ACQ_REL)) return;
    // (those turned off first: one of a kind at a time, at every moment)
    for (int on = 0; on < 2; on++)
        for (int k = 0; k < nx2_patch_count; k++) {
            Nx2Patch *p = &nx2_patches[k];
            const int want = p->want;
            if (want == p->on || want != on) continue;
            const int rc = switch_files(p, on);
            const int now = look(p);
            p->on = (s8)(now < 0 ? 0 : now);
            p->failed = rc != 0;
            if (rc) p->want = p->on;
            nx2_log("[patch] %s: %s for the next start%s\n", *p->folder ? p->folder : "the loose patches", on ? "on" : "off", rc ? ", but its files couldn't be renamed" : "");
        }
}
#endif
