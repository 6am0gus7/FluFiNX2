/*
 * Open-file backend for MTP SD writes (native Switch 2 FsFile pre-allocation
 * on __SWITCH__, POSIX fd on host tests). Adapted from OunceMTP / Kai-MTP.
 * SPDX-License-Identifier: ISC
 */
#ifndef NLAUNCHER_MTP_SHARED_FILE_H
#define NLAUNCHER_MTP_SHARED_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SF_MAX_SLOTS 4
#define SF_PATH_MAX  1024

void sf_init(void);
void sf_close_all(void);

int  sf_open(const char *path, uint64_t expected_total, bool read_only, uint64_t *out_size);
int  sf_write_at(int slot, uint64_t offset, const uint8_t *data, uint32_t len);
int  sf_read_at(int slot, uint64_t offset, uint8_t *dst, uint32_t len, uint32_t *out_got);
bool sf_commit_slot(int slot, uint64_t *out_bytes, char *name_out, size_t name_sz);
bool sf_abort_slot(int slot);

#endif
