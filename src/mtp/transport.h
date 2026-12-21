/*
 * USB-only MTP transport interface (adapted from OunceMTP / Kai-MTP).
 * SPDX-License-Identifier: ISC
 */
#ifndef NLAUNCHER_MTP_TRANSPORT_H
#define NLAUNCHER_MTP_TRANSPORT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    TP_OK           = 0,
    TP_TIMEOUT      = -1,  /* stall timeout hit, transfer was cancelled  */
    TP_DISCONNECTED = -2,  /* cable pulled / host deconfigured us        */
    TP_STOPPED      = -3,  /* the app asked the worker to stop           */
    TP_ERROR        = -4,  /* service error                              */
};

/* 0 = wait forever (still returns early on stop/disconnect). */
#define TP_NO_TIMEOUT 0u

int      tp_init(void);
void     tp_exit(void);

/* TP_OK once the host has configured the device, TP_TIMEOUT otherwise. */
int      tp_wait_configured(uint32_t timeout_ms);
int      tp_is_configured(void);

/* Bulk max packet size of the current connection (64 FS, 512 HS, 1024 SS). */
uint32_t tp_max_packet(void);

int      tp_read_begin(void *buf, uint32_t size);
int      tp_read_end(uint32_t *transferred, uint32_t timeout_ms);
int      tp_write_begin(const void *buf, uint32_t size);
int      tp_write_end(uint32_t *transferred, uint32_t timeout_ms);

/* Cancel anything in flight (used after errors to resynchronise). */
void     tp_abort(void);

#ifdef __SWITCH__
void        tp_set_stop_flag(volatile int *flag);
void        tp_set_serial(const char *serial);   /* call before tp_init */
uint32_t    tp_last_result(void);                /* libnx Result of the last failure */
const char *tp_last_step(void);                  /* setup step that failed ("" if none) */
#endif

/* Convenience synchronous wrappers. */
static inline int tp_read(void *buf, uint32_t size, uint32_t *n, uint32_t timeout_ms)
{
    int r = tp_read_begin(buf, size);
    return r ? r : tp_read_end(n, timeout_ms);
}

static inline int tp_write(const void *buf, uint32_t size, uint32_t timeout_ms)
{
    uint32_t n;
    int r = tp_write_begin(buf, size);
    return r ? r : tp_write_end(&n, timeout_ms);
}

#ifdef __cplusplus
}
#endif

#endif
