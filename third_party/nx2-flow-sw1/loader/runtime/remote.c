// A game's folder on a USB drive or on a PC, read by the game loader itself: nx2-flow's menu lists such games (Settings > Games
// from) and, for the game loader, names the folder as "usb:/<folder>" or "net:/<folder>" (main.c's argument), with "pc=" the PC.
//
// - USB: the menu's own reader of a drive (menu/source/usb: usb:hs, SCSI, FatFs read-only; GPL-2.0-or-later, from the nx2
//   fork of kaiHEN), built into the loader from there. The drive is the loader's for as long as the game runs.
// - PC: the protocol of the nx2-flow companion (and of the kaiHEN fork's net_image_server.py): "NXN1", an operation (1 open,
//   2 read, 3 list), an offset and a size, then the path; the reply "NXN1", a status and a size, then the bytes. One file is
//   open at a time on a connection: a read of another opens it again first.
//
// Everything is done on a thread of its own (the drive's session, the socket, the C library): a game's thread that reads its
// files (nsp.c, nx2_nsp_read) only hands it the job and waits for its end, with no C library used on the game's side.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <switch.h>

#include "remote.h"
#include "spinlock.h"
#include "usbms.h"

void nx2_log(const char *fmt, ...);

enum { NONE_THERE, USB, NET };
static int kind;
static char pc_host[64], card_home[512];
static u32 urb = 0x1000, urbs = 4;

#define FILES 160  // (a game's file, its update's and its add-on content's: nsp.c's AOC_MAX)
static struct {
    char path[512];
    u64 size;
    UsbmsImage *image;
} rf[FILES];
static int nrf;

int nx2_remote_named(const char *path) { return !strncmp(path, "usb:/", 5) || !strncmp(path, "net:/", 5); }

void nx2_remote_setup(const char *host, u32 usb_urb, u32 usb_urbs, const char *home) {
    if (host) snprintf(pc_host, sizeof pc_host, "%s", host);
    if (usb_urb) urb = usb_urb;
    if (usb_urbs) urbs = usb_urbs;
    if (home) snprintf(card_home, sizeof card_home, "%s%s", strchr(home, ':') ? "" : "sdmc:", home);
}
const char *nx2_remote_card_home(void) { return card_home; }

// ---------------------------------------------------------------- the PC
#define PC_PORT 28380
#define PIECE 0x40000u
enum { OP_OPEN = 1, OP_READ = 2, OP_LIST = 3 };
typedef struct {
    char magic[4];
    u32 operation;
    u64 offset;
    u32 size, zero;
} NetRequest;
typedef struct {
    char magic[4];
    u32 status;
    u64 size;
} NetReply;
static int sock = -1, net_file = -1;  // (net_file: the file the PC has open for this connection)
static struct sockaddr_in pc_at;

static int send_all(const void *b, size_t n) {
    const char *p = b;
    while (n) {
        const ssize_t k = send(sock, p, n, 0);
        if (k <= 0) return -1;
        p += k, n -= (size_t)k;
    }
    return 0;
}
static int recv_all(void *b, size_t n) {
    char *p = b;
    while (n) {
        const ssize_t k = recv(sock, p, n, 0);
        if (k <= 0) return -1;
        p += k, n -= (size_t)k;
    }
    return 0;
}
static void net_drop(void) {
    if (sock >= 0) close(sock);
    sock = -1, net_file = -1;
}
static int net_connect(void) {
    net_drop();
    // (HEN's sockets: a connect may fail at first; tried a few times)
    for (int tries = 0; tries < 5; tries++) {
        sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) return -1;
        struct timeval wait = {10, 0};
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
        int on = 1;
        setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
        if (!connect(sock, (struct sockaddr *)&pc_at, sizeof pc_at)) return 0;
        net_drop();
        svcSleepThread(500000000ll);
    }
    return -1;
}
// one request and its reply's head: 0, or -1 (the connection dropped when it broke)
static int net_exchange(u32 op, u64 offset, u32 size, const char *path, NetReply *reply) {
    if (sock < 0) return -1;
    const NetRequest q = {{'N', 'X', 'N', '1'}, op, offset, size, 0};
    if (send_all(&q, sizeof q) || (path && send_all(path, strlen(path))) || recv_all(reply, sizeof *reply) || memcmp(reply->magic, "NXN1", 4)) {
        net_drop();
        return -1;
    }
    return reply->status ? -1 : 0;
}
static int net_open(int file) {
    NetReply r;
    if (net_exchange(OP_OPEN, 0, (u32)strlen(rf[file].path), rf[file].path, &r)) return -1;
    rf[file].size = r.size, net_file = file;
    return 0;
}
static int net_read_once(int file, u64 at, u8 *to, u64 size) {
    if (sock < 0 && net_connect()) return -1;
    if (net_file != file && net_open(file)) return -1;
    while (size) {
        const u32 n = size > PIECE ? PIECE : (u32)size;
        NetReply r;
        if (net_exchange(OP_READ, at, n, NULL, &r) || r.size != n || recv_all(to, n)) {
            net_drop();
            return -1;
        }
        at += n, to += n, size -= n;
    }
    return 0;
}

// ---------------------------------------------------------------- the jobs, on the thread
enum { JOB_OPEN, JOB_READ, JOB_LIST, JOB_END };
typedef struct {
    char name[256];
    u8 is_dir;
    u64 size;
} Entry;
static struct {
    int op, file;
    u64 at, size;
    void *to;
    const char *path;
    Entry *entries;
    int nentries, room;
    int rc;
} job;
// (how many jobs were handed over, and how many are done: each waited on by the other side as it stands, WaitForAddress. Not two
// kernel events, as it was: the call that makes one, CreateEvent, isn't given to this program, and the console ends a program at
// once for a call it isn't given; seen on a console, 2026-12-14.)
static u32 jobs_given, jobs_done;
static void one_more(u32 *count) {
    __atomic_add_fetch(count, 1, __ATOMIC_SEQ_CST);
    svcSignalToAddress(count, SignalType_Signal, 0, INT32_MAX);
}
static void wait_past(u32 *count, u32 was) {
    while (__atomic_load_n(count, __ATOMIC_SEQ_CST) == was) svcWaitForAddress(count, ArbitrationType_WaitIfEqual, was, 10000000000ll);
}
static u32 job_lock;
static Thread worker;
static int worker_up;
static u64 reads, read_bytes, failures;

static void usb_entry(const char *name, int is_dir, u64 size, void *ctx) {
    (void)ctx;
    if (job.nentries >= job.room) return;
    Entry *e = &job.entries[job.nentries++];
    snprintf(e->name, sizeof e->name, "%s", name);
    e->is_dir = (u8)is_dir, e->size = size;
}
static void net_list(void) {
    NetReply r;
    if ((sock < 0 && net_connect()) || net_exchange(OP_LIST, 0, (u32)strlen(job.path), job.path, &r) || r.size > (4u << 20)) {
        job.rc = -1;
        return;
    }
    char *text = malloc(r.size + 1);
    if (!text || (r.size && recv_all(text, r.size))) {
        free(text);
        net_drop();
        job.rc = -1;
        return;
    }
    text[r.size] = 0;
    // a line an entry: "D name", or "F size name"
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (line[0] == 'D' && line[1] == ' ' && line[2]) usb_entry(line + 2, 1, 0, NULL);
        else if (line[0] == 'F' && line[1] == ' ') {
            char *space = strchr(line + 2, ' ');
            if (space && space[1]) usb_entry(space + 1, 0, strtoull(line + 2, NULL, 10), NULL);
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    net_file = -1;  // (the PC's open file stays as it was; said again before the next read, to be sure)
    job.rc = 0;
}
static void do_job(void) {
    job.rc = -1;
    if (job.op == JOB_OPEN) {
        if (nrf >= FILES) return;
        const int k = nrf;
        snprintf(rf[k].path, sizeof rf[k].path, "%s", job.path);
        if (kind == USB) {
            rf[k].image = usbms_image_open(rf[k].path, &rf[k].size);
            if (!rf[k].image) return;
        } else {
            if (sock < 0 && net_connect()) return;
            if (net_open(k)) return;
        }
        nrf++;
        job.file = k, job.rc = 0;
    } else if (job.op == JOB_READ) {
        if (job.file < 0 || job.file >= nrf) return;
        if (kind == USB) job.rc = usbms_image_read(rf[job.file].image, job.at, job.to, job.size) ? -1 : 0;
        else {
            job.rc = net_read_once(job.file, job.at, job.to, job.size);
            if (job.rc) {  // (once more on a new connection: a PC's network may drop one now and then)
                svcSleepThread(200000000ll);
                job.rc = net_read_once(job.file, job.at, job.to, job.size);
            }
        }
        reads++;
        if (job.rc) failures++;
        else read_bytes += job.size;
        if (job.rc && failures <= 20)
            nx2_log("[remote] a read of %s failed: %x bytes at %x (%s)\n", rf[job.file].path, job.size, job.at, kind == USB ? usbms_error() : "the PC");
    } else if (job.op == JOB_LIST) {
        if (kind == USB) job.rc = usbms_list(job.path, usb_entry, NULL) < 0 ? -1 : 0;
        else net_list();
    }
}
static void work(void *arg) {
    (void)arg;
    for (u32 done = 0;; done++) {
        wait_past(&jobs_given, done);
        if (job.op == JOB_END) return;
        do_job();
        one_more(&jobs_done);
    }
}
// a job handed to the thread and waited for: no C library on the caller's side (a game's thread may be the caller)
static int run_job(void) {
    const u32 was = __atomic_load_n(&jobs_done, __ATOMIC_SEQ_CST);
    one_more(&jobs_given);
    wait_past(&jobs_done, was);  // (a slow drive or PC: waited for as long as it takes; its own reads time out)
    return job.rc;
}

// ---------------------------------------------------------------- the calls
static Result open_usb_hs(Service *out) { return smGetService(out, "usb:hs"); }
static void usb_log(const char *line) { nx2_log("[usb] %s\n", line); }

int nx2_remote_start(const char *path) {
    if (worker_up) return 0;
    if (!strncmp(path, "usb:/", 5)) {
        kind = USB;
        if (usbms_open(open_usb_hs, usb_log, 3000)) {
            nx2_log("[remote] the USB drive can't be opened: %s\n", usbms_error());
            return -1;
        }
        int attach = usbms_attach(urb, urbs);
        if (attach && (urb != 0x1000 || urbs != 4)) {  // (the form the menu measured refused here: the one known to work)
            nx2_log("[remote] the USB drive refused reads of %u x %u KB (%s): 4 x 4 KB, then\n", (u64)urbs, (u64)(urb >> 10), usbms_error());
            attach = usbms_attach(urb = 0x1000, urbs = 4);
        }
        if (attach || usbms_mount()) {
            nx2_log("[remote] %s\n", attach == USBMS_NO_DRIVE ? "no USB drive is in the console" : usbms_error());
            usbms_close();
            return -1;
        }
        const UsbmsInfo *i = usbms_info();
        nx2_log("[remote] the USB drive: %s %s, %u MB, reads of %u x %u KB\n", i->vendor, i->product,
                (u64)i->block_count * i->block_size >> 20, (u64)urbs, (u64)(urb >> 10));
    } else if (!strncmp(path, "net:/", 5)) {
        kind = NET;
        const char *colon = strchr(pc_host, ':');
        char ip[48];
        snprintf(ip, sizeof ip, "%.*s", colon ? (int)(colon - pc_host) : (int)strlen(pc_host), pc_host);
        memset(&pc_at, 0, sizeof pc_at);
        pc_at.sin_family = AF_INET;
        pc_at.sin_port = htons(colon ? (u16)atoi(colon + 1) : PC_PORT);
        const u32 a = inet_aton(ip, &pc_at.sin_addr) ? ntohl(pc_at.sin_addr.s_addr) : 0;
        // (a PC of the local network only, as the menu allows)
        if (!a || !(a >> 24 == 10 || (a >> 24 == 192 && (a >> 16 & 0xff) == 168) || (a >> 24 == 172 && (a >> 16 & 0xff) >= 16 && (a >> 16 & 0xff) <= 31))) {
            nx2_log("[remote] the PC \"%s\" isn't an address of a local network: the menu says it with pc=<address:port>\n", pc_host);
            return -1;
        }
        SocketInitConfig config = *socketGetDefaultInitConfig();
        config.tcp_rx_buf_size = 0x40000, config.tcp_rx_buf_max_size = 0x200000;
        if (R_FAILED(socketInitialize(&config)) && R_FAILED(socketInitializeDefault())) {
            nx2_log("[remote] the console's network can't be used from here\n");
            return -1;
        }
        if (net_connect()) {
            nx2_log("[remote] the PC at %s doesn't answer: is the companion serving games, on the console's network?\n", pc_host);
            return -1;
        }
        nx2_log("[remote] the PC at %s answers\n", pc_host);
    } else {
        return -1;
    }
    // (the priority the loader's other threads of its own have, known to be allowed: it waits for the drive or the PC itself)
    if (R_FAILED(threadCreate(&worker, work, NULL, NULL, 0x10000, 0x2B, -2)) || R_FAILED(threadStart(&worker))) {
        nx2_log("[remote] the reading thread can't be started\n");
        return -1;
    }
    svcSetThreadCoreMask(worker.handle, 2, 7);  // (off the core the game's main thread has)
    worker_up = 1;
    return 0;
}

void nx2_remote_stop(void) {
    if (worker_up) {
        nx2_spin_lock(&job_lock);
        job.op = JOB_END;
        one_more(&jobs_given);
        threadWaitForExit(&worker), threadClose(&worker);
        worker_up = 0;
        nx2_spin_unlock(&job_lock);
    }
    if (kind == USB) usbms_close();
    if (kind == NET) net_drop(), socketExit();
    kind = NONE_THERE;
}

int nx2_remote_net(void) { return worker_up && kind == NET; }

static const char *inner(const char *path) { return nx2_remote_named(path) ? path + 4 : path; }

int nx2_remote_open(const char *path, u64 *size) {
    if (!worker_up) return -1;
    nx2_spin_lock(&job_lock);
    job.op = JOB_OPEN, job.path = inner(path);
    const int rc = run_job(), file = job.file;
    nx2_spin_unlock(&job_lock);
    if (rc) return -1;
    *size = rf[file].size;
    return file;
}

u32 nx2_remote_read(int file, u64 at, void *to, u64 size) {
    if (!worker_up) return 0x2EE202u;
    if (!size) return 0;
    nx2_spin_lock(&job_lock);
    job.op = JOB_READ, job.file = file, job.at = at, job.to = to, job.size = size;
    const int rc = run_job();
    nx2_spin_unlock(&job_lock);
    return rc ? 0x2EE202u : 0;
}

int nx2_remote_list(const char *path, void (*each)(const char *name, int is_dir, u64 size, void *context), void *context) {
    if (!worker_up) return -1;
    Entry *entries = malloc(256 * sizeof *entries);
    if (!entries) return -1;
    nx2_spin_lock(&job_lock);
    job.op = JOB_LIST, job.path = inner(path), job.entries = entries, job.nentries = 0, job.room = 256;
    const int rc = run_job(), n = job.nentries;
    nx2_spin_unlock(&job_lock);
    if (!rc)
        for (int k = 0; k < n; k++) each(entries[k].name, entries[k].is_dir, entries[k].size, context);
    free(entries);
    return rc ? -1 : n;
}
