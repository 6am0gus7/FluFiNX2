// What is changed in the overlay is kept in the game's game.cfg, as nx2-flow's menu writes it there (keep.c).
#pragma once
extern int nx2_compat_mb_was, nx2_compat_mb_want;  // (game.cfg's compat_memory, MB: as the game started, and as chosen since; 0 automatic)
void nx2_keep_start(void);  // once game.cfg was read
void nx2_keep_step(void);   // the log's thread: writes what changed since
