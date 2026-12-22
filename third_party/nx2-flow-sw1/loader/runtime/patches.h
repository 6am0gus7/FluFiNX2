// The game's patches for the overlay's menu (patches.c).
#pragma once
#include <switch.h>

enum { NX2_PATCHES = 32 };
typedef struct {
    char folder[128];  // (empty: the files in exefs_patches itself)
    char group[32];    // ("frame rate", "resolution"...: one of them on at a time; empty: none)
    s8 applied;        // what the game runs with: 1 on, 0 off, 2 some of its files
    volatile s8 on;    // what the card has now
    volatile s8 want;  // what was chosen in the menu
    volatile s8 failed;
} Nx2Patch;
extern Nx2Patch nx2_patches[NX2_PATCHES];
extern volatile int nx2_patch_count, nx2_patches_dirty;

void nx2_patches_module(const u8 *build_id);       // as each module is loaded
void nx2_patches_look(const char *patches_dir);    // once, before the game starts
void nx2_patches_step(void);                       // the log's thread: the files of what was chosen
