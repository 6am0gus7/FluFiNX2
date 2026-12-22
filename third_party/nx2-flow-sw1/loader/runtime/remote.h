// A game's folder on a USB drive or on a PC (remote.c): "usb:/<folder>" or "net:/<folder>", as nx2-flow's menu names them.
#pragma once
#include <switch.h>

// "usb:/..." or "net:/...": a place remote.c reads.
int nx2_remote_named(const char *path);
// What the menu said with the game (main.c): the PC ("address:port"), the USB drive's read form, the game's folder on the card.
void nx2_remote_setup(const char *pc_host, u32 usb_urb, u32 usb_urbs, const char *card_home);
// The game's folder on the card that goes with a remote one ("sdmc:/nx2-flow/usb/<name>"), or "" when none was said.
const char *nx2_remote_card_home(void);
// The drive or the PC opened, and the thread that reads them started: 0, or -1 (the log says why).
int nx2_remote_start(const char *path);
// The drive or the PC let go and the thread ended: before the loader goes back to the menu, which runs in this same process.
void nx2_remote_stop(void);
// 1: the game is read from a PC, so the program's one registration for sockets is the loader's (svc.c).
int nx2_remote_net(void);

// A file there (an image of parts, as romfs.bin may be, is one file): a number for it, or -1. Its size in *size.
int nx2_remote_open(const char *path, u64 *size);
// So many bytes at a place of an opened file: 0, or not 0. From any thread, a game's too (no C library used on it).
u32 nx2_remote_read(int file, u64 at, void *to, u64 size);
// A folder's entries, each(name, is_dir, size, context): their count, or -1. (As the game is opened only: the loader's thread.)
int nx2_remote_list(const char *path, void (*each)(const char *name, int is_dir, u64 size, void *context), void *context);
