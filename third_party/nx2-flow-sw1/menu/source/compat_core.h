// The extractor's work, apart from the console's screen and buttons (so that it also builds on a PC, for tests against a dump):
// the three modules found among the pieces of a process's code, each made into an NSO as nx2-flow's game loader reads it, kept
// as one Zstandard frame.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;

enum { PERM_R = 1, PERM_W = 2, PERM_X = 4 };

// A piece of the process's code as the kernel's map gives it: where it can be read here, how large, its access.
typedef struct {
    const u8 *at;
    u64 addr, size;
    u32 perm, kind;
} Piece;

// One of the modules, made whole: its image is contiguous at `base` (code, read-only data, data and its zeros), `readable` bytes.
typedef struct {
    const char *name;  // nnCompatTrampoline, nnCompatThin or nnCompat
    const u8 *base;
    u64 addr, readable;
    u64 text_size, ro_off, ro_size, data_off, data_size, bss_size;
    u64 dynstr_off, dynstr_size, dynsym_off, dynsym_size;
    u32 relocated;  // relative relocations whose slot isn't zero: the module has been started, and its data is no longer as loaded
    u8 build_id[32];
} Module;

#define COMPAT_MODULES 3
extern const char *const compat_names[COMPAT_MODULES];  // in the order of compat0, compat1, compat2

// The three modules among `n` pieces (in address order): how many were found (3: all; each found one's `name` set).
// A module that is there but can't be read as one says why in `why` (and its `name` stays NULL).
int compat_find(const Piece *pieces, u32 n, Module out[COMPAT_MODULES], char *why, size_t why_room);

// Its NSO written to `path` as one Zstandard frame, through `path`.tmp, read back and checked, then put in place.
// `progress` is told how far it is (0 to 1000), now and then. 0 when done; else why in `why`.
int compat_write(const Module *m, const char *path, int level, void (*progress)(void *, int), void *arg, char *why, size_t why_room);

// What a file on the card is: 0 when it is a module kept as one Zstandard frame (its build id and size given); 1 when absent;
// 2 when it is something else.
int compat_look(const char *path, u8 build_id[32], u64 *nso_size);

// SHA-256 (the console's own on the console).
typedef struct {
    u8 opaque[256];
} Sha;
void sha_begin(Sha *s);
void sha_add(Sha *s, const void *p, size_t n);
void sha_end(Sha *s, u8 out[32]);
