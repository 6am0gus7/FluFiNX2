/*
 * USB-only MTP status shared between the MTP worker thread and the UI.
 * Adapted from OunceMTP / Kai-MTP.
 * SPDX-License-Identifier: ISC
 */
#ifndef NLAUNCHER_MTP_STATUS_H
#define NLAUNCHER_MTP_STATUS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MTP_ST_STARTING = 0,
    MTP_ST_WAITING_CABLE,   /* usb:ds up, host has not configured us     */
    MTP_ST_CONNECTED,       /* configured, no MTP session yet            */
    MTP_ST_SESSION,         /* MTP session open, idle                    */
    MTP_ST_TRANSFER,        /* moving a file                             */
    MTP_ST_ERROR,           /* fatal (e.g. usb:ds unavailable)           */
} mtp_state_t;

typedef enum {
    MTP_DIR_NONE = 0,
    MTP_DIR_TO_PC,
    MTP_DIR_TO_SWITCH,
    MTP_DIR_COPY,
} mtp_dir_t;

#define MTP_STATUS_LOG_LINES 10
#define MTP_STATUS_LINE_LEN  96

typedef struct {
    mtp_state_t state;
    char        error[2 * MTP_STATUS_LINE_LEN];
    uint32_t    usb_speed_mps;          /* 64 / 512 / 1024, 0 when detached */

    /* current transfer */
    mtp_dir_t   dir;
    char        name[MTP_STATUS_LINE_LEN];
    uint64_t    done, total;            /* total == UINT64_MAX: unknown */
    uint64_t    start_ms;

    /* session totals */
    uint64_t    bytes_to_pc, bytes_to_switch;
    uint32_t    files_to_pc, files_to_switch;

    /* recent events, ring buffer */
    char        log[MTP_STATUS_LOG_LINES][MTP_STATUS_LINE_LEN];
    uint32_t    log_head;
} mtp_status_t;

void     mtp_status_init(void);
uint64_t mtp_status_now_ms(void);

void mtp_status_set_state(mtp_state_t s);
void mtp_status_set_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void mtp_status_set_speed(uint32_t mps);
void mtp_status_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

void mtp_status_xfer_begin(mtp_dir_t dir, const char *name, uint64_t total);
void mtp_status_xfer_progress(uint64_t done);
void mtp_status_xfer_end(bool ok);

void mtp_status_snapshot(mtp_status_t *out);

#ifdef __cplusplus
}
#endif

#endif
