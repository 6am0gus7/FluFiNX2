/*
 * USB-only MTP status shared between the MTP worker thread and the UI.
 * Adapted from OunceMTP / Kai-MTP.
 * SPDX-License-Identifier: ISC
 */
#include "status.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef __SWITCH__
#include <switch.h>
static Mutex g_lock;
static bool  g_lock_inited;
#define LOCK()   mutexLock(&g_lock)
#define UNLOCK() mutexUnlock(&g_lock)
uint64_t mtp_status_now_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000ull; }
#else
#include <pthread.h>
#include <time.h>
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK()   pthread_mutex_lock(&g_lock)
#define UNLOCK() pthread_mutex_unlock(&g_lock)
uint64_t mtp_status_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
#endif

static mtp_status_t g_st;

void mtp_status_init(void)
{
#ifdef __SWITCH__
    if (!g_lock_inited) {
        mutexInit(&g_lock);
        g_lock_inited = true;
    }
#endif
    LOCK();
    memset(&g_st, 0, sizeof(g_st));
    UNLOCK();
}

void mtp_status_set_state(mtp_state_t s)
{
    LOCK();
    g_st.state = s;
    UNLOCK();
}

void mtp_status_set_error(const char *fmt, ...)
{
    va_list ap;
    LOCK();
    va_start(ap, fmt);
    vsnprintf(g_st.error, sizeof(g_st.error), fmt, ap);
    va_end(ap);
    g_st.state = MTP_ST_ERROR;
    UNLOCK();
}

void mtp_status_set_speed(uint32_t mps)
{
    LOCK();
    g_st.usb_speed_mps = mps;
    UNLOCK();
}

void mtp_status_log(const char *fmt, ...)
{
    va_list ap;
    LOCK();
    char *line = g_st.log[g_st.log_head % MTP_STATUS_LOG_LINES];
    va_start(ap, fmt);
    vsnprintf(line, MTP_STATUS_LINE_LEN, fmt, ap);
    va_end(ap);
    g_st.log_head++;
    UNLOCK();
}

void mtp_status_xfer_begin(mtp_dir_t dir, const char *name, uint64_t total)
{
    LOCK();
    g_st.state = MTP_ST_TRANSFER;
    g_st.dir = dir;
    snprintf(g_st.name, sizeof(g_st.name), "%s", name ? name : "");
    g_st.done = 0;
    g_st.total = total;
    g_st.start_ms = mtp_status_now_ms();
    UNLOCK();
}

void mtp_status_xfer_progress(uint64_t done)
{
    LOCK();
    g_st.done = done;
    UNLOCK();
}

void mtp_status_xfer_end(bool ok)
{
    LOCK();
    if (ok) {
        if (g_st.dir == MTP_DIR_TO_PC)     { g_st.bytes_to_pc += g_st.done;     g_st.files_to_pc++; }
        if (g_st.dir == MTP_DIR_TO_SWITCH) { g_st.bytes_to_switch += g_st.done; g_st.files_to_switch++; }
    }
    g_st.dir = MTP_DIR_NONE;
    if (g_st.state == MTP_ST_TRANSFER) g_st.state = MTP_ST_SESSION;
    UNLOCK();
}

void mtp_status_snapshot(mtp_status_t *out)
{
    LOCK();
    *out = g_st;
    UNLOCK();
}
