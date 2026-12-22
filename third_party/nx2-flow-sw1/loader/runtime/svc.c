// The game's system calls. Both consoles run Horizon, so most of them are the host's own and go through as they are: threads, locks,
// events, time, and the messages to the system's services. Answered here are the ones where this program stands between the game and
// the system: the heap (the host's is this program's own), the ends (exit, break), and the debug string. Every number is counted, and
// its first uses logged with where in the game they came from, which is the map of what a game needs.
// Runs on the game's threads: no C library, no thread-local storage (see log.c).
#include <switch.h>

#include "nx2.h"
#include "spinlock.h"
#include "preselected.h"
#include "bcat_offline.h"
#include "remote.h"

static Nx2BcatState bcat_state;

static u8 *heap_base;
static u64 heap_max, heap_now;
#ifdef NX2_LOADER
extern int nx2_compat;
extern u64 nx2_compat_block;
#ifdef NX2_LOADER
u64 nx2_hid_shmem;  // (the game's controllers' shared memory, as its SDK mapped it: nvnwatch.c reads it)
#endif
static inline u64 compat_block(void) { return nx2_compat ? nx2_compat_block : 0; }
#else
static inline u64 compat_block(void) { return 0; }
#endif
static u32 heap_size_called;
void nx2_heap_set(void *base, u64 size) {
    heap_base = base, heap_max = size;
    __atomic_store_n(&heap_size_called, 0, __ATOMIC_RELEASE);
}
// A Switch 2 game's (main.c): no block is set aside. The kernel's heap is the host's part alone, `host` bytes from `base`, and the
// game's SetHeapSize makes it larger by what the game asks: the game's heap is what comes after the host's part. `most` is what
// the game is told it has, and the most it may ask as a heap.
static u64 live_base, live_host;
void nx2_heap_live(u64 base, u64 host, u64 most) {
    live_base = base, live_host = host, heap_max = most;
    __atomic_store_n(&heap_size_called, 0, __ATOMIC_RELEASE);
}
// (<folder>/vam: the pool for the game's address regions comes after the host's part, before the game's heap, and is the host's
// from then on: the game's SetHeapSize makes the kernel's heap the host's part, the pool and what it asks; vam.c)
void nx2_heap_pool(u64 mb) {
    if (!live_base) {
        nx2_log("[vam] <folder>/vam is there, but this game's heap is not the kernel's own: no pool\n");
        return;
    }
    const u64 got = nx2_vam_init(live_base, live_host, mb);
    live_host += got;
    // (The pool comes out of the heap the game is told of: told of the whole, a game that sizes its heap by it asked the kernel
    // for the pool's bytes more than there are, and was refused.)
    heap_max = heap_max > got ? heap_max - got : 0;
    if (got) nx2_log("[vam] the game is told of %u MB of heap now, the pool's %u MB less\n", heap_max >> 20, got >> 20);
}

u64 nx2_heap_left(void) {  // (vam.c)
    const u64 all = heap_max + compat_block(), now = heap_now;
    return all > now ? all - now : 0;
}

static u32 counts[0xC0];

#ifdef NX2_LOADER
// The memory the game has (the overlay's meters): its heap, after the compat code's block; what it had the kernel map besides; and
// the most it was told of. The kernel gives a heap cleared: what isn't zero any more was written by the game. `probe` is 0 when that
// can't be looked at: a heap that didn't start clear, or a game that never asks WaitForAddress, the call the look is made with (one a
// title's description doesn't allow would end the program).
static u64 phys_mapped;
static int heap_unclear;
void nx2_game_memory(u64 *at, u64 *heap, u64 *more, u64 *told, int *probe) {
    extern u64 nx2_vam_mapped(void);
    const u64 block = compat_block(), all = heap_now;
    *at = (live_base ? live_base + live_host : (u64)heap_base) + block;
    *heap = all > block ? all - block : 0;
    *more = __atomic_load_n(&phys_mapped, __ATOMIC_RELAXED) + nx2_vam_mapped();
    *told = heap_max;
    *probe = !heap_unclear && __atomic_load_n(&counts[0x34], __ATOMIC_RELAXED) != 0;
}
// (the part of the heap the kernel just added, looked at before the game has it: 64 places of it)
static void heap_look(u64 from, u64 to) {
    u32 set = 0;
    for (u32 k = 0; k < 64 && from < to; k++) set += *(const volatile u32 *)((from + (to - from) / 64 * k) & ~3ull) != 0;
    if (set > 4) heap_unclear = 1;
    nx2_log("[svc]   the memory added: %u of 64 places looked at aren't zero%s\n", (u64)set, set > 4 ? ": how much of it the game uses won't be known" : "");
}
#endif

static const char *name_of(u32 n) {
    switch (n) {
    case 0x01: return "SetHeapSize";
    case 0x02: return "SetMemoryPermission";
    case 0x03: return "SetMemoryAttribute";
    case 0x04: return "MapMemory";
    case 0x05: return "UnmapMemory";
    case 0x06: return "QueryMemory";
    case 0x07: return "ExitProcess";
    case 0x08: return "CreateThread";
    case 0x09: return "StartThread";
    case 0x0A: return "ExitThread";
    case 0x0B: return "SleepThread";
    case 0x0C: return "GetThreadPriority";
    case 0x0D: return "SetThreadPriority";
    case 0x0E: return "GetThreadCoreMask";
    case 0x0F: return "SetThreadCoreMask";
    case 0x10: return "GetCurrentProcessorNumber";
    case 0x11: return "SignalEvent";
    case 0x12: return "ClearEvent";
    case 0x13: return "MapSharedMemory";
    case 0x14: return "UnmapSharedMemory";
    case 0x15: return "CreateTransferMemory";
    case 0x16: return "CloseHandle";
    case 0x17: return "ResetSignal";
    case 0x18: return "WaitSynchronization";
    case 0x19: return "CancelSynchronization";
    case 0x1A: return "ArbitrateLock";
    case 0x1B: return "ArbitrateUnlock";
    case 0x1C: return "WaitProcessWideKeyAtomic";
    case 0x1D: return "SignalProcessWideKey";
    case 0x1E: return "GetSystemTick";
    case 0x1F: return "ConnectToNamedPort";
    case 0x21: return "SendSyncRequest";
    case 0x22: return "SendSyncRequestWithUserBuffer";
    case 0x24: return "GetProcessId";
    case 0x25: return "GetThreadId";
    case 0x26: return "Break";
    case 0x27: return "OutputDebugString";
    case 0x28: return "ReturnFromException";
    case 0x29: return "GetInfo";
    case 0x2C: return "MapPhysicalMemory";
    case 0x2D: return "UnmapPhysicalMemory";
    case 0x32: return "SetThreadActivity";
    case 0x33: return "GetThreadContext3";
    case 0x34: return "WaitForAddress";
    case 0x35: return "SignalToAddress";
    default: return "?";
    }
}

// where in the game the call is: the thunk that brought it ends in a branch back to the instruction after it (tools/relink.py)
static void site_of(const u64 *regs, const char **module, u64 *offset) {
    *module = "?", *offset = 0;
    const u32 *back = (const u32 *)(regs[19] + 4);  // x30 as nx2_svc_entry was called: in the thunk, before its ldp and its b
    if ((*back & 0xFC000000u) != 0x14000000u) return;
    s64 d = (s64)(*back & 0x03FFFFFFu);
    if (d & 0x02000000) d -= 0x04000000;
    nx2_where((u64)back + (u64)(d * 4) - 4, module, offset);
}

// ---------------------------------------------------------------- the messages to the system's services
// Which service a handle is a session of, as far as the game's own messages say: sm:'s GetService names one, and a session a service
// hands back is named after the one that gave it and the command that asked.
// The table is what the port's own answers go by (the file system's sessions get the game's files and saved data from the card), so a
// name must hold for as long as its handle does. It didn't: with 96 places filled in turn, the 97th session a game opened took the
// place of the oldest, and a game, which opens that many, had its file system session forgotten. Its
// next read of the game's files went to the system as it was, which closed the session, and the SDK ended the game (25a0b; log,
// 2026-11-23). Worse could have followed: a request about saved data sent on without its folder acts on the card's root. So: a
// place is freed when its handle is closed, there are many more of them, and the ones the port answers for are never given up.
#define SESSIONS 1024
static struct {
    u32 handle;
    char name[28];
} sessions[SESSIONS];
static u32 session_next, session_lock;
u32 nx2_threads[96];  // the game's threads' handles, in the order they were made (0: not made, or more than these)
static int verbose;        // every call logged (from nnMain on), while the budget lasts
static int budget = 1500;
void nx2_svc_verbose(int on) { verbose = on; }

static void sessions_take(void) {
    nx2_spin_lock(&session_lock);
}
static void sessions_give(void) { nx2_spin_unlock(&session_lock); }
static const char *session_name(u32 h) {
    for (u32 k = 0; h && k < SESSIONS; k++)
        if (sessions[k].handle == h) return sessions[k].name;
    return "?";
}
// (the sessions the port answers for: the file system's, the applet's, add-on content's, the loader's, bcat's, and sm: itself)
static int session_kept(const char *n) {
    return (n[0] == 'f' && n[1] == 's' && n[2] == 'p') || (n[0] == 'a' && n[1] == 'p' && n[2] == 'p') || (n[0] == 'a' && n[1] == 'o' && n[2] == 'c') ||
           (n[0] == 'l' && n[1] == 'd' && n[2] == 'r') || (n[0] == 'b' && n[1] == 'c' && n[2] == 'a' && n[3] == 't') ||
           (n[0] == 's' && n[1] == 'm' && n[2] == ':') || n[0] == '~';
}
static int made_object(const char *n) {  // ("aoc:u.100": what a service's command 100 gave, not the service)
    while (*n && *n != '.') n++;
    return *n;
}
static void session_forget(u32 h) {  // the handle is being closed: its number may be another session's next
    sessions_take();
    for (u32 k = 0; h && k < SESSIONS; k++)
        if (sessions[k].handle == h) sessions[k].handle = 0, sessions[k].name[0] = 0;
    sessions_give();
}
static void session_set(u32 h, const char *a, const char *b, u32 cmd) {
    char name[28];
    u32 n = 0;
    for (; a && *a && n < 20; a++) name[n++] = *a;
    for (; b && *b && n < 20; b++) name[n++] = *b;
    if (cmd != ~0u) {
        name[n++] = '.';
        if (cmd >= 100) name[n++] = (char)('0' + cmd / 100 % 10);
        if (cmd >= 10) name[n++] = (char)('0' + cmd / 10 % 10);
        name[n++] = (char)('0' + cmd % 10);
    }
    name[n] = 0;
    sessions_take();
    u32 at = SESSIONS;
    for (u32 k = 0; k < SESSIONS && at == SESSIONS; k++)
        if (sessions[k].handle == h) at = k;  // (the same handle again: its new name)
    for (u32 k = 0; k < SESSIONS && at == SESSIONS; k++)
        if (!sessions[k].handle) at = k;
    for (u32 tries = 0; tries < SESSIONS && at == SESSIONS; tries++) {  // full: the oldest that isn't one the port answers for
        const u32 k = session_next++ % SESSIONS;
        if (!session_kept(sessions[k].name)) at = k;
    }
    if (at < SESSIONS) {
        sessions[at].handle = h;
        for (u32 k = 0; k <= n; k++) sessions[at].name[k] = name[k];
    }
    sessions_give();
    if (at == SESSIONS) nx2_log("[ipc] no place left to remember the session %s (handle %x)\n", name, (u64)h);
}
static u8 *tls(void) {
    u8 *p;
    __asm__("mrs %0, tpidrro_el0" : "=r"(p));
    return p;
}
static u32 rd32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
// the data of a message: after "SFCI" (a request: the command) or "SFCO" (an answer: the result). Null: none (a control message, a close)
static const u8 *payload(const u8 *m, const char *magic) {
    for (u32 o = 8; o < 0xF0; o += 4)
        if (m[o] == magic[0] && m[o + 1] == magic[1] && m[o + 2] == magic[2] && m[o + 3] == magic[3]) return m + o;
    return NULL;
}

// How large the screen is (the applet session's GetDefaultDisplayResolution, command 60), told to a Switch game as a Switch would:
// 1920x1080 in the dock, 1280x720 in the hand. The title this is started over is a Switch 2's as often as not, and the system
// then tells the television's own 3840x2160: a game drew its textures for that and ran out of the 1 GB it keeps for them, ended by
// the console ten seconds into its start with no word (2026-12-14); others drew four times the points they were made for.
// (game.cfg screen=full: the system's own answer, for a game that takes it well and is wanted at 4K)
int nx2_screen_full;
static void put32(u8 *p, u32 v);
static void switch1_screen(u8 *m, s32 cmd) {
    static int handheld;
    u8 *o = (u8 *)payload(m, "SFCO");
    if (!o || rd32(o + 8)) return;
    if (cmd == 5) {  // (GetOperationMode, asked by the same part of the SDK at its start and at every change: 0 is handheld)
        if (o[16] <= 1) handheld = !o[16];
        return;
    }
    extern int nx2_mode_forced;  // (nvnwatch.c: 1 handheld, 2 docked, chosen in the overlay's menu)
    const u32 w = rd32(o + 16), h = rd32(o + 20);
    const int small = nx2_mode_forced ? nx2_mode_forced == 1 : handheld;
    const u32 w1 = small ? 1280 : 1920, h1 = small ? 720 : 1080;
    static u32 said;
    if (nx2_screen_full || w < 640 || h < 360 || w > 7680 || h > 4320 || w <= w1) {
        if (said != w) nx2_log("[applet] the game asks how large the screen is: %ux%u%s\n", (u64)w, (u64)h, nx2_screen_full ? " (game.cfg screen=full)" : "");
        said = w;
        return;
    }
    put32(o + 16, w1), put32(o + 20, h1);
    if (said != w1) nx2_log("[applet] the game asks how large the screen is: told %ux%u, as a Switch would, not the system's %ux%u\n", (u64)w1, (u64)h1, (u64)w, (u64)h);
    said = w1;
}
// the first handle an answer carries (a new session), or 0
// (an answer in the system's newer, shorter form has no "SFCO": its result is the first word after the header and its handles)
static u32 short_result(const u8 *m) {
    u32 at = 8;
    if (rd32(m + 4) >> 31) {
        const u32 d = rd32(m + 8);
        at = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1 & 15) + (d >> 5 & 15));
    }
    return at + 4 <= 0x100 ? rd32(m + at) : 0;
}
static u64 rd64(const u8 *p) { return (u64)rd32(p) | (u64)rd32(p + 4) << 32; }
static void wr32(u8 *p, u32 v) { p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24); }
static void wr64(u8 *p, u64 v) { wr32(p, (u32)v), wr32(p + 4, (u32)(v >> 32)); }

// The display service (VI2) session nnCompat opened its display on, and that display's name: seen in its SetRefreshRateCapability
// (send_sync). A Switch 1 game never asks for 120 Hz; a Switch 2 game does it with the same request, rate bit 1 (libounce's
// vi2SetDisplay120HzCapability). It is a wish the display manager weighs when it next picks a mode (the system's own permission
// and the screen's timings too): the screen is asked after, with QueryDisplayRefreshRate (type 370).
u32 nx2_vi2_session;
u64 nx2_vi2_display;
u64 nx2_vi2_compat_allowed;  // (what nnCompat allowed itself, given back when a choice of the menu's is undone)
int nx2_vi2_compat_said;     // (nnCompat sent its own rates: docked it does, handheld it didn't)
// (on the game's thread that presents, between two of its requests: the message is built in that thread's own IPC buffer)
// The rates whose bits are in mask: allowed or not as their bits in allowed (bit 0 60 Hz, bit 1 120 Hz, bit 63 variable refresh).
// Returns the request's result; *hz gets 60 or 120 after it (0: not known), *vrr whether variable refresh is on.
u32 nx2_vi2_set(u64 allowed, u64 mask, u32 *hz, int *vrr) {
    *hz = 0, *vrr = 0;
    if (!nx2_vi2_session) return 0xFFFFFFFF;
    u8 *m = tls();
    for (u32 k = 0; k < 0x40; k++) m[k] = 0;
    wr32(m, 317), wr32(m + 4, 6), wr64(m + 8, nx2_vi2_display), wr64(m + 16, allowed & mask), wr64(m + 24, mask);
    u32 rc = svcSendSyncRequest(nx2_vi2_session);
    const u32 said = rc ? rc : short_result(m);
    for (u32 k = 0; k < 0x40; k++) m[k] = 0;
    wr32(m, 370), wr32(m + 4, 2), wr64(m + 8, nx2_vi2_display);
    rc = svcSendSyncRequest(nx2_vi2_session);
    if (!rc && !(rd32(m + 4) >> 31) && !rd32(m + 8)) {
        const u64 rates = rd64(m + 12);
        *hz = (rates & 1) ? 60 : (rates & 2) ? 120 : 0, *vrr = (int)(rates >> 63);
    }
    return said;
}
// (the refresh rate alone, asked again a while after the wish, once the display manager has weighed it)
u32 nx2_vi2_refresh(int *vrr) {
    *vrr = 0;
    if (!nx2_vi2_session) return 0;
    u8 *m = tls();
    for (u32 k = 0; k < 0x40; k++) m[k] = 0;
    wr32(m, 370), wr32(m + 4, 2), wr64(m + 8, nx2_vi2_display);
    if (svcSendSyncRequest(nx2_vi2_session) || (rd32(m + 4) >> 31) || rd32(m + 8)) return 0;
    const u64 rates = rd64(m + 12);
    *vrr = (int)(rates >> 63);
    return (rates & 1) ? 60 : (rates & 2) ? 120 : 0;
}
// A service the console won't give this program. Which services a program may open is set by its own description (main.npdm), and
// a port is, to the console, the title it was started over: a game that opens a service that title may not is refused it ("not
// allowed", 0x1015), and its SDK ends the program on that (a game ended so at its start under one title and runs under another;
// reports, 2026-11-25). Nothing here can give the service: it is said, and kept for the report.
static char refused_service[9];
static u32 answer_handle(const u8 *m) {
    if (!(rd32(m + 4) >> 31)) return 0;
    const u32 d = rd32(m + 8), count = (d >> 1 & 15) + (d >> 5 & 15);
    return count ? rd32(m + 12 + ((d & 1) ? 8 : 0)) : 0;
}

static u32 held[16], held_count;  // the threads made and not to be started (<folder>/hold)
// (the game's own callers at a system call: its frames, from the frame pointer it came in with. The port's stack at a system call
// is its own, so the walk from here, below, never reaches them)
static void game_callers_said(const u64 *r) {
    const u64 *fp = (const u64 *)r[18];
    const char *module = "?";
    u64 off = r[19] & ((1ull << 39) - 1);
    nx2_where(off, &module, &off);
    nx2_log("[from]   the game's return address: %s+%x\n", module, off);
    for (int k = 0; k < 32 && fp && !((u64)fp & 7) && (u64)fp > 0x10000; k++) {
        const u64 from = fp[1] & ((1ull << 39) - 1);
        module = "?", off = from;
        nx2_where(from, &module, &off);
        nx2_log("[from]   the game's caller %u: %s+%x\n", (u64)k, module, off);
        if (fp[0] <= (u64)fp || fp[0] - (u64)fp > 0x400000) break;
        fp = (const u64 *)fp[0];
    }
}
#ifdef __SWITCH2__
// The applet session, on a Switch 2. The system gives a program one registration as an application (appletOE's OpenApplicationProxy),
// and the host library made it at start: the SDK's own was refused (3e880), and after the host's was closed it ended in a fatal error
// of the system's (2128-0007; logs, 2026-11-22). So the SDK shares the host's: its messages to the session it opened go to the
// host's instead, and the two steps that can't be repeated there are answered here: making the session a domain (it is one), and
// the registration (the host's proxy object is handed over). Everything else is the system's own answer.
static u32 applet_sdk, applet_host, applet_proxy;
#define APPLET_ROOT 1u  // the session's own object, as the SDK is told
static u32 applet_receive;  // the message being sent asks for the system's next message to the program
static u32 applet_state, applet_event;  // ICommonStateGetter's object, and the handle of its event (a message is waiting)
static u32 applet_funcs;                // IApplicationFunctions's object (returned by IApplicationProxy command 20)
static u32 applet_asked, applet_asked_cmd;  // the object and command the request being sent asks of
static int applet_message = 1;          // the first message is still to be given (below)
#ifdef NX2_LOADER
// The Switch 2's code for Switch games (a game folder with compat) opens a session of appletOE of its own, after the SDK's,
// and the console gives a program two at most: the host library's and the SDK's, so it was refused (sm 0x615, out of
// sessions) and the code ended the program (console, 2026-12-12 07:36). The SDK's own session is never used (every message on
// it goes to the host library's), so it is closed then, and the code's session is its own: sent on as it is, not redirected.
extern int nx2_compat;
static int applet_sdk_shut;  // the SDK's own session was closed (its handle is still redirected; closing it again: done)
#endif
#if defined(__SWITCH2__) && defined(NX2_LOADER)
#define COMPAT nx2_compat
#else
#define COMPAT 0
#endif

// the answer to a request sent on: which object is the state getter, application functions, and which handle its event
static void applet_answered(const u8 *m, u32 handle) {
    if (applet_asked == applet_proxy && applet_asked_cmd == 0 && !applet_state && m[0x10] == 1) {  // GetCommonStateGetter
        applet_state = (u32)m[0x30] | (u32)m[0x31] << 8 | (u32)m[0x32] << 16 | (u32)m[0x33] << 24;
        nx2_log("[applet] the state getter is object %u\n", (u64)applet_state);
    } else if (applet_asked == applet_proxy && applet_asked_cmd == 20 && !applet_funcs && m[0x10] == 1) {  // GetApplicationFunctions
        applet_funcs = (u32)m[0x30] | (u32)m[0x31] << 8 | (u32)m[0x32] << 16 | (u32)m[0x33] << 24;
        nx2_log("[applet] the application functions are object %u\n", (u64)applet_funcs);
    } else if (applet_state && applet_asked == applet_state && applet_asked_cmd == 0 && handle && !applet_event) {  // GetEventHandle
        applet_event = handle;
    }
    applet_asked = 0, applet_asked_cmd = 0;
}

static void applet_named(u32 sdk_handle) {
    if (nx2_ownapplet) return;  // (the SDK's session is its own)
    Service *p = appletGetServiceSession_Proxy();
    if (!serviceIsActive(p) || !p->object_id) return;
    applet_host = p->session, applet_proxy = p->object_id, applet_sdk = sdk_handle;
    applet_funcs = 0, applet_asked = 0, applet_asked_cmd = 0;
    nx2_preselected_reset(0);
    nx2_log("[applet] the SDK's applet session (%x) goes to the host library's (%x, proxy object %u)\n", (u64)sdk_handle, (u64)applet_host,
            (u64)applet_proxy);
}
// (for a game whose start ends at the applet session with no word: a message's first bytes, and who sent it, a few frames up)
static void bytes_said(const char *what, const u8 *m) {
    static const char hex[] = "0123456789abcdef";
    char line[3 * 0x50 + 1];
    u32 at = 0;
    for (u32 k = 0; k < 0x50; k++) {
        line[at++] = hex[m[k] >> 4], line[at++] = hex[m[k] & 15];
        if ((k & 3) == 3) line[at++] = ' ';
    }
    line[at] = 0;
    nx2_log("[applet]   %s: %s\n", what, line);
}
static void callers_said(void) {
    const u64 *fp = __builtin_frame_address(0);
    const u64 here = (u64)fp;
    for (int k = 0; k < 24 && fp && !((u64)fp & 7) && (u64)fp >= here && (u64)fp - here < 0x200000; k++) {
        const char *module = "?";
        const u64 from = fp[1] & ((1ull << 39) - 1);  // (a Switch 2 game signs its return addresses: the high bits are the signature)
        u64 off = from;
        nx2_where(from, &module, &off);
        nx2_log("[from]   called from %s+%x\n", module, off);
        if (fp[0] <= (u64)fp) break;
        fp = (const u64 *)fp[0];
    }
}
// 1: answered here. 0: to be sent, to *h
static int applet_ipc(u8 *m, u32 *h, u32 type, u32 cmd) {
    *h = applet_host;
    if (type == 5 || type == 7) {  // a control message
        if (cmd != 0) return 0;
        for (u32 k = 0; k < 0x100; k++) m[k] = 0;  // ConvertCurrentObjectToDomain: done already; the object's id
        m[4] = 8;
        m[0x10] = 'S', m[0x11] = 'F', m[0x12] = 'C', m[0x13] = 'O';
        m[0x20] = APPLET_ROOT;
        return 1;
    }
    u64 buf, size;
    const u8 *d = nx2_ipc_data(m, &buf, &size);
    const u32 kind = d[0], object = (u32)d[4] | (u32)d[5] << 8 | (u32)d[6] << 16 | (u32)d[7] << 24;
    if (kind == 2 && (object == APPLET_ROOT || object == applet_proxy)) {  // closed by the SDK: the host's stay
        nx2_ipc_answer(m, 0, NULL, 0, 0);
        return 1;
    }
    if (kind == 2 && applet_funcs && object == applet_funcs) applet_funcs = 0;
    applet_asked = (kind == 1 && (cmd == 0 || cmd == 20)) ? object : 0;
    applet_asked_cmd = cmd;
    applet_receive = kind == 1 && object == applet_state && cmd == 1;  // (ReceiveMessage: the system's messages to the program)
#ifdef NX2_LOADER
    // GetDisplayVersion (IApplicationFunctions command 23): return the NUP game's display version rather than the donor title's,
    // so games validating saved data or replays against nn::oe::GetDisplayVersion do not see the donor's version string.
    if (kind == 1 && applet_funcs && object == applet_funcs && cmd == 23 && nx2_game_display_version[0]) {
        u8 ver[16] = {0};
        for (u32 k = 0; k < 15 && nx2_game_display_version[k]; k++) ver[k] = (u8)nx2_game_display_version[k];
        nx2_log("[applet] the game asks its display version (command 23): told \"%s\" (from the NUP file)\n", nx2_game_display_version);
        nx2_ipc_answer(m, 0, ver, sizeof ver, 0);
        return 1;
    }
    // GetDesiredLanguage (IApplicationFunctions command 21): the language game.cfg names (language=it), in place of the host's own
    // answer, which is the console's language as far as the HOST game supports it. The answer is a language code: up to 7 characters
    // and a NUL, in 8 bytes.
    if (kind == 1 && applet_funcs && object == applet_funcs && cmd == 21 && nx2_game_language[0]) {
        u8 code[8] = {0};
        for (u32 k = 0; k < 7 && nx2_game_language[k]; k++) code[k] = (u8)nx2_game_language[k];
        nx2_log("[applet] the game asks its language (command 21): told \"%s\" (game.cfg)\n", nx2_game_language);
        nx2_ipc_answer(m, 0, code, sizeof code, 0);
        return 1;
    }
#endif
    // The SDK's start waits for the system's message that the program has the screen (15: the focus changed), and the host library
    // took that message at its own start: the SDK waited for good, a black screen (log, 2026-11-22). It is given once more, here.
    if (kind == 1 && object == applet_state && cmd == 1 && applet_message) {  // ICommonStateGetter's ReceiveMessage
        static const u8 focus[4] = {15, 0, 0, 0};
        applet_message = 0;
        nx2_log("[applet] the SDK is given the message that the program has the screen\n");
        nx2_ipc_answer(m, 0, focus, 4, 0);
        return 1;
    }
    // (A Switch 2 game's SDK registers with command 10, the process's number and handle and eight bytes more: sent on to the
    // system it was never answered, and the console stayed black until restarted, 2026-11-24. It is the same registration.)
    if (kind == 1 && object == APPLET_ROOT && (cmd == 0 || cmd == 10)) {  // OpenApplicationProxy
        nx2_log("[applet] the SDK's registration as an application (command %u): given the host library's\n", (u64)cmd);
        nx2_ipc_answer(m, 0, NULL, 0, applet_proxy);
        return 1;
    }
    // (The Switch 2's code for Switch games opens its own object of the applet service with command 2000:
    // IApplicationProxyServiceForNxCompat's, an INxCompatApplicationFunctions, and ends the program when refused (emulator,
    // 2026-12-12). Civ VII is such a game: the system's to answer, on the host library's session, as the other objects are.)
    if (kind == 1 && object == APPLET_ROOT && cmd == 2000) {
        nx2_log("[applet] command 2000 of the applet session itself (the Switch 2's code for Switch games): sent on to the system\n");
        return 0;
    }
    if (kind == 1 && object == APPLET_ROOT) {  // nothing else of the session's own object is sent to the system
        nx2_log("[applet] command %u of the applet session itself isn't one this port knows: refused\n", (u64)cmd);
        nx2_ipc_answer(m, 0x3E880, NULL, 0, 0);
        return 1;
    }
    return 0;
}
#endif

// SendSyncRequest: made here, so the answer is seen too
// ---------------------------------------------------------------- a service the started-over title may not open: stood in for
// Which services a program may open is its own description's to say, and a port is the title it was started over: a game that
// opens one that title may not is refused (0x1015) and its SDK ends the program, however little the game needs the service (one
// ended at its start for the service that streams the game to another console; report, 2026-11-25). Where the whole family of
// the service is closed to the title (an SDK asks for the fuller forms of a service first and settles for a plainer one: that is
// no refusal to act on), the game is given a session of the port's own, on which every request is answered "done" with nothing
// in the answer: no network, no figures read, no friends. What the game does with the service doesn't work; the game goes on.
// Not for the services a game can't run without (the graphics processor's, the display's, the controllers', its files): there
// the refusal stands, and the report says so.
static int starts(const char *n, const char *with);
char nx2_ipcbytes[12];  // (<folder>/ipcbytes: a service's name, or its beginning: the bytes of what is asked of it and answered are logged)
static u32 bytes_budget = 240;  // (80 until 2026-12-12: a game used them all up before its crash)
#ifdef __SWITCH2__
static void bytes_said(const char *what, const u8 *m);
#else
static void bytes_said(const char *what, const u8 *m) { (void)what, (void)m; }  // (a Switch 2 port's: nothing is refused on a Switch)
#endif
static u8 bytes_kinds[4096];  // (how many of each kind were logged: a TIPC type, or 2048 + a CMIF command)
static int bytes_wanted(const char *who, u32 type, u32 cmd) {
    if (!nx2_ipcbytes[0]) return 0;
    const char *n = who[0] == '~' ? who + 3 : who;
    if (!starts(n, nx2_ipcbytes)) return 0;
    // (at most 8 of each kind: a game's GPU requests, made by the hundred, used up the budget before its display's, 08:49)
    const u32 kind = type >= 16 ? (type & 2047) : 2048 + (cmd & 2047);
    if (bytes_kinds[kind] >= 8) return 0;
    bytes_kinds[kind]++;  // (two threads at once may log a ninth: no harm)
    return __atomic_fetch_sub(&bytes_budget, 1, __ATOMIC_RELAXED) - 1 < 240;
}
char nx2_refuse[200];  // (<folder>/refuse: services to treat as refused, names with spaces between. A try, to see a stand-in at work.)
enum { STOOD = 24 };
static struct {
    char name[9];
    u8 calls[256];  // how often each command was answered (its low byte): the first few answers carry handles, see below
} stood[STOOD];
static u32 stood_count, stood_objects;
static void put32(u8 *p, u32 v) { p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24); }
static int starts(const char *n, const char *with) {
    for (; *with; n++, with++)
        if (*n != *with) return 0;
    return 1;
}
static int listed(const char *list, const char *name) {
    for (const char *c = list; *c;) {
        while (*c == ' ' || *c == '\n' || *c == '\r') c++;
        u32 k = 0;
        while (c[k] && c[k] != ' ' && c[k] != '\n' && c[k] != '\r') k++;
        u32 same = k > 0;
        for (u32 i = 0; i < k && same; i++) same = name[i] == c[i];
        if (same && !name[k]) return 1;
        c += k;
    }
    return 0;
}
// (the ones no stand-in is of use for: with nothing behind them there is no picture, no pad, no file)
static int never_stood(const char *n) {
    static const char *const core[] = {"nv", "vi:", "dispdrv", "gsv", "hid", "fsp", "applet", "aud", "ldr", "sm:", "lm", "apm", "set", "time", "pl:"};
    for (u32 k = 0; k < sizeof core / sizeof *core; k++)
        if (starts(n, core[k])) return 1;
    return 0;
}
// A handle that stands for a session of the port's, or for an event that never comes: a number of the port's own, which the
// kernel never sees (it has a bit set that no handle of the kernel's has). A program of this kind is let make no handle that
// would do: an event's has the kernel end it (2168-0008, "a system call the kernel didn't allow"), and of the stretches of
// memory handed over to nobody ("transfer memory") it may have a dozen at a time; both seen on a console, 2026-11-25. So what the
// game's SDK does with such a handle is answered here: a request on it (above), closing it, waiting on it (nx2_svc, below).
#define STOOD_HANDLE(h) (((u32)(h) & 0xF0000000u) == 0x40000000u)
static u32 stood_handles;
static u32 stood_handle(void) { return 0x40000000u | (1 + (__atomic_fetch_add(&stood_handles, 1, __ATOMIC_RELAXED) & 0x0FFFFFFFu)); }
static void stood_set(u32 h, int domain, u32 index, const char *service) {
    char name[16] = {'~', domain == 2 ? 's' : domain ? 'd' : 'n', (char)('A' + index)};  // (2: a session one of these handed back)
    u32 n = 3;
    for (; *service && n < 12; service++) name[n++] = *service;
    name[n] = 0;
    session_set(h, name, NULL, ~0u);
}
// Where "done, with nothing" is the wrong answer, by the service: what its own answer is when it has nothing to give.
//   bcat (data sent to a game from the network): a file or a folder of it asked for by name isn't there, said with the result
//   the system's own service gives on a console that has none (147a; seen, 2026-11-25). Told "done", a game went on to read the
//   file, got nothing, and ended in what it took for the file's contents.
static u32 stood_result(const char *service, int first, u32 in_bytes, int reads) {
    if (starts(service, "bcat") && !first && in_bytes >= 0x40 && !reads) return 0x147a;
    return 0;
}
// The services that hand back numbers and never an object, and what their numbers are when there is nothing behind them:
//   bsd (sockets): its answers are a call's own result and an error number. What needs no network is "done": registering the
//   program and its watch (0, 0: what the system's own service answers; seen, 2026-11-25), an event to wake a waiting thread with
//   (a number of its own, as a file's; written to, it takes the eight bytes; read, it has nothing yet), a wait for something to
//   arrive (nothing does: it comes back after a moment, as one that ran out of time), closing, and the settings of a socket.
//   Everything that would reach the network is "failed, the network is down" (-1 and 50), which a game with no network is made
//   to take. Told "done" with an object's number where the error number goes, a game took its sockets for broken and ended itself
//   (81b); told the network was down when it asked for the event, its own network code ended it (abort).
//   sfdnsres (names looked up): "no such host" (1).   nsd: nothing.
static int stood_plain(const char *service, u32 cmd, u32 *out0, u32 *out1) {
    *out0 = *out1 = 0;
    if (starts(service, "bsd")) {
        static u32 events;
        switch (cmd) {
        case 0: case 1: case 28: case 32: case 33: case 36:  // the program registered, its watch, its statistics
        case 19: case 20: case 21: case 22: case 23: case 26:  // a socket's settings, shut, closed
            break;
        case 31: *out0 = 100 + (__atomic_fetch_add(&events, 1, __ATOMIC_RELAXED) & 0xFFF); break;  // an event's own number
        case 24: *out0 = 8; break;                                                                // written to
        case 25: *out0 = 0xFFFFFFFFu, *out1 = 35; break;                                          // read: nothing there yet
        case 5: case 6: svcSleepThread(20000000); break;                                          // waited on: nothing arrived
        default: *out0 = 0xFFFFFFFFu, *out1 = 50;                                                 // the network is down
        }
        return 1;
    }
    if (starts(service, "sfdnsres")) {
        *out0 = 1;
        return 1;
    }
    return starts(service, "nsd");
}
// a request on such a session, answered here
static void stood_answer(u64 *r, u8 *m, u32 h, const char *who) {
    const u32 type = rd32(m) & 0xFFFF, index = (u32)(who[2] - 'A') % STOOD;
    const u8 *q = payload(m, "SFCI");
    const int tipc = !q && type >= 16;
    const int domain = !tipc && who[1] == 'd', control = !tipc && (type == 5 || type == 7);
    const u32 cmd = q ? rd32(q + 8) : tipc ? type - 16 : ~0u;
    if (type == 2 || type == 15) {  // the session is closed (CMIF 2 or TIPC 15): what the kernel says of one
        r[0] = 0xF601;
        return;
    }
    // What an answer carries is the command's own to say, and here the command is unknown. A command that hands back a session,
    // or an event to wait on, is asked once or a few times; one asked at every picture hands back numbers. So the first four
    // answers to each command carry a handle of either kind (an SDK that expected none leaves them be), and the later ones none:
    // the kernel has only so many handles to give.
    u32 copy = 0, move = 0, word = 0, object = 0, result = 0, out0 = 0, out1 = 0;
    const int plain = !control && stood_plain(who + 3, cmd, &out0, &out1);
    if (control) {  // the session's own commands: become a domain; a copy of it; how large a buffer it takes
        if (cmd == 0) word = 0x100, stood_set(h, 1, index, who + 3);
        else if (cmd == 1 || cmd == 2 || cmd == 4) move = stood_handle();
        // (how large a buffer the session takes in a message's own bytes: the most there can be. With the 128 bytes one of the
        // system's services says, a game's SDK ended the program before sending a larger one: "pointer buffer too small", 11a0b)
        else if (cmd == 3) word = 0xFFFF;
    } else {
        u8 *calls = &stood[index].calls[cmd & 255];
        // (A request that brings a buffer to be filled is one that reads something: it is answered with nothing read, and no
        // more. Given an object's number where it looks for how much was read, a game took its own empty buffer for a file's
        // contents and ended in them; seen on a console, 2026-11-25.)
        const u32 w0 = rd32(m), w1 = rd32(m + 4);
        const int reads = (w0 >> 24 & 15) || (w0 >> 28 & 15) || (w1 >> 10 & 15);
        // (is this the session sm: gave, or the object it became, and how much the request brings: in a domain both are in
        // the eight bytes before "SFCI"'s sixteen)
        const u8 *dom = domain && q && q - m >= 16 ? q - 16 : NULL;
        const int first = dom ? rd32(dom + 4) == 0x100 : who[1] == 'n';
        const u32 in_bytes = dom ? (u32)dom[2] | (u32)dom[3] << 8 : q ? (w1 & 0x3FF) * 4 - (u32)(q - m - 8) : tipc ? (w1 & 0x3FF) * 4 : 0;
        result = stood_result(who + 3, first, in_bytes, reads);
        // (In a domain a new object is a number, not a handle, and it comes after whatever else the answer has: right after
        // the answer's header for a command that hands back an object and nothing else, as the ones that open an interface do
        // (seen in the system's own answers). So that is where one is put, every time: a number costs nothing, and a game asks
        // some of these commands once for each file it opens. A command that hands back a number instead reads it as that
        // number: one whose low byte is 0, so that a yes-or-no is "no".)
        if (domain && !reads && !result && !plain) object = 0x100 * (2 + (__atomic_fetch_add(&stood_objects, 1, __ATOMIC_RELAXED) & 0x3FFF));
        if (*calls < 4 && !reads && !result && !plain) {
            (*calls)++;
            copy = stood_handle();
            if (!domain) move = stood_handle();
        }
        static u32 said;
        if (said++ < 60 && result) nx2_log("[ipc] the port's stand-in for \"%s\": command %d answered that there is none (%x)\n", stood[index].name, (s64)(s32)cmd, (u64)result);
        else if (said <= 60) nx2_log("[ipc] the port's stand-in for \"%s\": command %d answered with nothing\n", stood[index].name, (s64)(s32)cmd);
    }
    if (move) stood_set(move, control ? domain : 2, index, who + 3);
    for (u32 k = 0; k < 0x100; k++) m[k] = 0;
    u32 o = 8;
    if (copy || move) {
        put32(m + 8, (copy ? 1u : 0) << 1 | (move ? 1u : 0) << 5);
        o = 12;
        if (copy) put32(m + o, copy), o += 4;
        if (move) put32(m + o, move), o += 4;
    }
    if (tipc) {
        // TIPC answers carry no 16-byte alignment padding and no "SFCO" header: Result begins at m + o immediately.
        put32(m + o, result);
        if (plain) put32(m + o + 4, out0), put32(m + o + 8, out1);
    } else {
        u8 *d = m + ((o + 15) & ~15u);
        if (domain && !control) put32(d, object ? 1 : 0), d += 16;  // (a domain's answer begins with how many objects it hands back)
        put32(d, 0x4F434653), put32(d + 8, result), put32(d + 16, control ? word : plain ? out0 : object);  // "SFCO", the result; then the one number, or the new object's
        if (plain) put32(d + 20, out1);
    }
    put32(m + 4, ((copy || move) ? 0x80000000u : 0) | (0xF0 - o) / 4);
    r[0] = 0;
}
// Is any other form of the service given to the title? Asked of sm: itself with the game's own request, the name changed: a
// session that is given is closed again at once.
static int family_given(u8 *m, const u8 *asked, u32 sm, const char *name) {
    static const char *const ends[] = {"", ":u", ":user", ":a", ":s", ":r", ":m", ":su", ":sc", ":c", ":e", ":app", ":u0", ":u1", ":sys", ":t", ":d"};
    const u8 *q = payload(asked, "SFCI");
    const u32 at = q ? (u32)(q - asked) + 16 : 8;
    u32 stem = 0;
    while (name[stem] && name[stem] != ':') stem++;
    int given = 0;
    for (u32 e = 0; e < sizeof ends / sizeof *ends && !given; e++) {
        char other[9] = {0};
        u32 n = 0;
        for (; n < stem; n++) other[n] = name[n];
        const char *end = ends[e];
        for (; *end && n < 9; end++) other[n++] = *end;
        if (n > 8) continue;
        u32 same = 1;
        for (u32 k = 0; k < 9 && same; k++) same = other[k] == name[k];
        if (same) continue;
        for (u32 k = 0; k < 0x100; k++) m[k] = asked[k];
        for (u32 k = 0; k < 8; k++) m[at + k] = (u8)other[k];
        if (R_FAILED(svcSendSyncRequest(sm))) continue;
        const u32 got = answer_handle(m);
        if (got) {
            svcCloseHandle(got);
            given = 1;
            nx2_log("[ipc] sm: of that service's family, \"%s\" is given: the game's SDK is left to ask for it\n", other);
        }
    }
    return given;
}

static void send_sync(u64 *r, const char *module, u64 off, int log) {
    u8 *m = tls();
    u32 h = (u32)r[0];
    const u32 type = rd32(m) & 0xFFFF;
    // (payload() finds an "SFCI" anywhere in the buffer, also one an earlier message left there: a message in the newer, shorter
    // form (TIPC, type 16 and up) was then read as the older one: its command and result read from the leftover, and sent the
    // long way or the short by chance. Seen in a game's log, 2026-12-12, where every answer of the GPU's sessions read
    // "result 0", a refusal too. For a game with compat the type decides; other games as before.)
    const u8 *q = COMPAT && type >= 16 ? NULL : payload(m, "SFCI");
    u32 cmd = q ? rd32(q + 8) : ~0u;
    char text[9] = {0};
    for (u32 k = 0; q && k < 8; k++) text[k] = (q[16 + k] >= 0x20 && q[16 + k] < 0x7F) ? (char)q[16 + k] : 0;
    const char *who = session_name(h);
    if (nx2_bcat_is_prog_handle(h)) {  // (a virtual IDeliveryCacheProgressService session handle; bcat_offline.h)
        Nx2BcatReq breq;
        u32 bkrc = 0;
        if (nx2_bcat_parse_req(m, &breq) && nx2_bcat_handle_progress(&bcat_state, m, &breq, h, &bkrc)) {
            r[0] = bkrc;
            return;
        }
    }
    if (who[0] == '~') {  // (a session of the port's own, in place of a service the started-over title may not open)
        const int said = bytes_wanted(who, type, cmd);
        if (said) nx2_log("[ipc] %s (handle %x), the port's own:\n", who, (u64)h), bytes_said("asked", m);
        if (starts(who + 3, "bcat")) {
            Nx2BcatReq breq;
            u32 bkrc = 0, bid = 0;
            if (nx2_bcat_parse_req(m, &breq)) {
                if (breq.is_domain && nx2_bcat_is_prog_obj(breq.object_id) && nx2_bcat_handle_progress(&bcat_state, m, &breq, 0, &bkrc)) {
                    if (said) bytes_said("answered here", m);
                    r[0] = bkrc;
                    return;
                }
                if (nx2_bcat_try_copy_from_domain(&bcat_state, m, &breq, &bid)) {
                    if (said) bytes_said("answered here", m);
                    r[0] = 0;
                    return;
                }
                if ((breq.type == 4 || breq.type == 6) && breq.has_sfci && nx2_bcat_is_sync_cmd(breq.cmd)) {
                    nx2_bcat_synthesize_sync(&bcat_state, m, &breq, 0x147Au, &bid);
                    nx2_log("[bcat] stood-in %s command %u: returning offline progress (%s %x, result 147a)\n", who, (u64)breq.cmd,
                            breq.is_domain ? "object" : "handle", (u64)bid);
                    if (said) bytes_said("answered here", m);
                    r[0] = 0;
                    return;
                }
            }
        }
        stood_answer(r, m, h, who);
        if (said) bytes_said("answered here", m);
        return;
    }
    const int is_bcat = starts(who, "bcat");
    Nx2BcatReq bcat_req;
    int bcat_req_ok = 0;
    if (is_bcat) {
        bcat_req_ok = nx2_bcat_parse_req(m, &bcat_req);
        if (bcat_req_ok) {
            u32 bkrc = 0, bid = 0;
            if (bcat_req.is_domain && nx2_bcat_is_prog_obj(bcat_req.object_id) &&
                nx2_bcat_handle_progress(&bcat_state, m, &bcat_req, 0, &bkrc)) {
                r[0] = bkrc;
                return;
            }
            if (nx2_bcat_try_copy_from_domain(&bcat_state, m, &bcat_req, &bid)) {
                r[0] = 0;
                return;
            }
        }
    }
    const int is_sm = who[0] == 's' && who[1] == 'm' && who[2] == ':';
    // A later SDK speaks to sm: in the system's newer, shorter form (TIPC: the command is in the message's type, 16 and up, and the
    // data follows the header at once, with no "SFCI"). Its request for a service is type 17, the name at the eighth byte. Not seen
    // as one, every service a game (SDK 16.2) opened was taken for sm: itself, the file system
    // service among them: its files and saved data were then the system's, of the program this was started over (log, 2026-11-22).
    const int tipc = is_sm && !q && type == 17;
#ifdef NX2_GAME_MB
    // (A Switch 2 SDK's messages in the shorter form to anything but sm:, its graphics driver's by the hundred for each picture:
    // none is this port's to answer or to learn a session from. Sent as they are.)
    // (Not for a game with compat: its GPU requests are looked at below (gpu_103), and a refusal is logged.)
    if (!is_sm && !q && type >= 16 && !log && !COMPAT) {
        r[0] = svcSendSyncRequest(h);
        return;
    }
#endif
    if (tipc) {
        cmd = 1;
        for (u32 k = 0; k < 8; k++) text[k] = (m[8 + k] >= 0x20 && m[8 + k] < 0x7F) ? (char)m[8 + k] : 0;
    }
#ifdef __SWITCH2__
    if (q && (type == 4 || type == 6) && who[0] == 'l' && who[1] == 'd' && who[2] == 'r' && who[3] == ':' && who[4] == 'r' && who[5] == 'o' && !who[6] &&
        nx2_ro_ipc(m, q, cmd, module, off)) {  // a module the game loads as it runs (ro.c)
        r[0] = nx2_ro_kernel;
        return;
    }
#endif
    if (who[0] == 'f' && who[1] == 's' && who[2] == 'p' && nx2_rom_ipc(m)) {  // the game's files, from the card (rom.c)
        r[0] = 0;
        return;
    }
    // (its add-on content, likewise. Not what is asked of the objects that service makes, "aoc:u.100" and "aoc:u.101", the event of a
    // purchase: its commands have the same numbers, and an answer without the event left a game waiting on handle 0 for good)
    if (who[0] == 'a' && who[1] == 'o' && who[2] == 'c' && !made_object(who) && nx2_aoc_ipc(m)) {
        r[0] = 0;
        return;
    }
    // Before it aborts, the SDK tells the system why the application ends (the applet session's SetTerminateResult, command 22). The
    // application, to the system, is the installed game this was started over: when the reason was one of the file system's "data is
    // corrupted" results (217202, from a RomFS image this project's own tool had made wrongly), the system marked that game as
    // corrupted, twice, two games (2026-11-22). The report is the port's to keep: it is answered here and never sent.
    if (who[0] == 'a' && who[1] == 'p' && who[2] == 'p' && who[3] == 'l' && who[4] == 'e' && who[5] == 't' && q && cmd == 22 &&
        (type == 4 || type == 6)) {
        u64 b, bs;
        const u8 *d = nx2_ipc_data(m, &b, &bs);
        const u32 reason = d + 36 <= m + 0x100 ? rd32(d + 32) : 0;
        nx2_log("[applet] the SDK reports why the game ends (result %x): kept from the system\n", (u64)reason);
        nx2_ipc_answer(m, 0, NULL, 0, 0);
        r[0] = 0;
        return;
    }
    // Multi-program titles (a game with another one inside) call nn::oe::ExecuteProgram, which sends
    // IApplicationFunctions::ExecuteProgram (command 120, inputs: u32 ProgramSpecifyKind, u64 value). Forwarding it to
    // the system asks Horizon to relaunch the donor title into a program index it does not have, causing Horizon to flag
    // the donor title as corrupted and trigger a corrupt-data check. Keep it from the system and exit cleanly instead.
    if (who[0] == 'a' && who[1] == 'p' && who[2] == 'p' && who[3] == 'l' && who[4] == 'e' && who[5] == 't' && q && cmd == 120 &&
        (type == 4 || type == 6) && !(rd32(m) >> 16)) {
        u64 b, bs;
        const u8 *d = nx2_ipc_data(m, &b, &bs);
        const u32 dom_cmd = d + 16 <= m + 0x100 ? d[0] : 0;
        const u32 obj = d + 16 <= m + 0x100 ? rd32(d + 4) : 0;
#ifdef __SWITCH2__
        const u32 af = applet_funcs ? applet_funcs : nx2_preselected_app_funcs();
#else
        const u32 af = nx2_preselected_app_funcs();
#endif
        // (only of that object: ISelfController's command 120 is another, a picture of the screen kept in the album)
        if (af && dom_cmd == 1 && obj == af) {
            const u32 spec_kind = q + 20 <= m + 0x100 ? rd32(q + 16) : 0;
            const u64 spec_val = q + 32 <= m + 0x100 ? ((u64)rd32(q + 24) | (u64)rd32(q + 28) << 32) : 0;
            nx2_log("[applet] the game asked to switch program (ExecuteProgram, kind %u, value %x): kept from the system so the donor title is not marked corrupted\n",
                    (u64)spec_kind, spec_val);
            nx2_crash("the game asked the console to switch to another program inside a multi-program title (nn::oe::ExecuteProgram, e.g. an arcade minigame or sub-mode). "
                      "The loader does not support multi-program switching yet; the request was kept from the system so the title this was started over is not marked corrupted");
            nx2_exit();
        }
    }
    // How long the game has been played, asked of the system by application id (the applet session's QueryApplicationPlayStatistics,
    // commands 110 and 111). The system answers only an application allowed to ask about that id, and the application is the one
    // this was started over: under one installed game a game was answered, under another it was refused
    // (3e880) and the SDK ended it (log, 2026-11-23). So the answer is the port's: none played, whatever it was started over.
    // (Only a request with a buffer to be filled: another of the session's objects has a command 110 that sets something.)
    if (who[0] == 'a' && who[1] == 'p' && who[2] == 'p' && who[3] == 'l' && who[4] == 'e' && who[5] == 't' && q && (cmd == 110 || cmd == 111) &&
        (type == 4 || type == 6) && (rd32(m) >> 24 & 15)) {
        static const u8 none[4];
        nx2_log("[applet] the game asks how long it has been played (command %u): told of none\n", (u64)cmd);
        nx2_ipc_answer(m, 0, none, 4, 0);
        r[0] = 0;
        return;
    }
    char save_paths[2][0x301];
    u32 save_handle = 0;
    const int save = who[0] == 'f' && who[1] == 's' && who[2] == 'p' ? nx2_save_before(m, save_paths, &save_handle) : 0;  // saved data, on the card (rom.c)
    if (save == 5) h = save_handle;  // (through the host's own session of the file system service)
    if (save == 3) {
        r[0] = 0;
        return;
    }
    const int is_applet = who[0] == 'a' && who[1] == 'p' && who[2] == 'p' && who[3] == 'l' && who[4] == 'e' && who[5] == 't';
    int presel_inflight = NX2_PRESEL_INFLIGHT_NONE;
    if (is_applet) {
#ifdef __SWITCH2__
        const u32 proxy = applet_sdk && (u32)r[0] == applet_sdk ? applet_proxy : 0;
#else
        const u32 proxy = 0;
#endif
        if (nx2_preselected_before(m, proxy, &presel_inflight)) {
            if (log) nx2_log("[ipc] %s type %u command %d: answered here (preselected user), from %s+%x\n", who, (u64)type, (s64)(s32)cmd, module, off);
            r[0] = 0;
            return;
        }
    }
#ifdef __SWITCH2__
    // The SDK asks sm: for audout:u, which a Switch 2 refuses this program: it is given a new session of the audio output manager
    // main.c opened through aud:u instead (the same object). The request sent is "clone this session", to that manager; its answer
    // has the shape of sm:'s (a result, and the session's handle).
    // (The same for audren:u, the audio renderer's manager, which most games use: a game, a game.)
    const int wants_out = text[0] == 'a' && text[1] == 'u' && text[2] == 'd' && text[3] == 'o' && text[4] == 'u' && text[5] == 't' &&
                          text[6] == ':' && text[7] == 'u';
    const int wants_ren = text[0] == 'a' && text[1] == 'u' && text[2] == 'd' && text[3] == 'r' && text[4] == 'e' && text[5] == 'n' &&
                          text[6] == ':' && text[7] == 'u';
    if (is_sm && cmd == 1 && ((wants_out && nx2_audio_master) || (wants_ren && nx2_audren_master))) {
        for (u32 k = 0; k < 0x40; k++) m[k] = 0;
        m[0] = 5, m[4] = 8;  // a control message, 8 words of data
        m[0x10] = 'S', m[0x11] = 'F', m[0x12] = 'C', m[0x13] = 'I';
        m[0x18] = 2;  // CloneCurrentObject
        h = wants_out ? nx2_audio_master : nx2_audren_master;
    }
    static u32 applet_said;
    const int applet_watch = applet_sdk && h == applet_sdk && applet_said < 16;
    if (applet_watch) {
        applet_said++;
        nx2_log("[applet] message %u to the applet session: type %u, command %d\n", (u64)applet_said, (u64)type, (s64)(s32)cmd);
        bytes_said("asked", m);
        callers_said();
    }
    if (applet_sdk && h == applet_sdk && applet_ipc(m, &h, type, cmd)) {
        if (log) nx2_log("[ipc] %s type %u command %d: answered here, from %s+%x\n", who, (u64)type, (s64)(s32)cmd, module, off);
        if (applet_watch) bytes_said("answered here", m);
        r[0] = 0;
        return;
    }
#endif
    const int bytes = bytes_wanted(who, type, cmd);
    if (bytes) nx2_log("[ipc] %s (handle %x) type %u command %d:\n", who, (u64)h, (u64)type, (s64)(s32)cmd), bytes_said("asked", m);
    u8 asked[0x100];
    // (A game read from a PC: the sockets are the loader's, registered for this program, and a second registration from the same
    // program, the game's own nn::socket, had the console's network process end in a fatal error as the game was closed (2162-0002,
    // 2026-12-14; with the stand-in, three closes of three went well). So the game gets the stand-in: the network is down.)
    const int own_net = is_sm && cmd == 1 && nx2_remote_net() && starts(text, "bsd:");
    const int asks_service = is_sm && cmd == 1, forced = asks_service && (own_net || (nx2_refuse[0] && listed(nx2_refuse, text)));
    for (u32 k = 0; asks_service && k < 0x100; k++) asked[k] = m[k];
#if defined(__SWITCH2__) && defined(NX2_LOADER)
    int compat_applet = 0;
    if (asks_service && nx2_compat && applet_sdk && text[0] == 'a' && text[1] == 'p' && text[2] == 'p' && text[3] == 'l' &&
        text[4] == 'e' && text[5] == 't' && text[6] == 'O' && text[7] == 'E' && !text[8]) {
        if (!applet_sdk_shut) {
            const u32 shut = svcCloseHandle(applet_sdk);
            applet_sdk_shut = 1;
            nx2_log("[applet] appletOE asked again (the Switch 2's code for Switch games): the SDK's own unused session (%x) closed "
                    "first (%x), so the system has a place for it\n", (u64)applet_sdk, (u64)shut);
        }
        compat_applet = 1;
    }
    // (Seen on 2026-12-12: the GPU service's worker session refused nnCompat's request 103 (TIPC type 119) for the first
    // 8 KB it made GPU memory of (result 0x2f3, module 243 description 1), and the game crashed right after. 103 is not on
    // Switchbrew's list for that session; 101 (CreateGpuMemory) is, the same two addresses and two bytes, and it is what a Switch 2
    // game's own SDK asks, which the console grants. nnCompat's 103 differs in its last eight bytes: a byte at 0x18 (here 2, the
    // graphics device's number) and at 0x1c the number of an event that the service signals once done. Saved here, so that a
    // refusal can be asked again as 101 below.)
    u8 gpu_asked[0x20];
    // (type 119 is TIPC whatever else the buffer holds: payload() finds an "SFCI" left there by an earlier message, so q is no
    // test of it. With "!q" here this never ran on the console, 08:43)
    const int gpu_103 = nx2_compat && type == 0x77 && (rd32(m + 4) & 0x3FF) == 6 && starts(who, "appletOE.");
    // (104 likewise, the memory given back: (its number, an event's number), as 102 DestroyGpuMemory, which the SDK asks; refused
    // 0x2f3 after a game's first movie, and nnCompat ended the game at once, 09:05. And the events' handles, from the
    // GPU session's 12 CreateEvent(number): 102 signals its event once the memory is given back, so the refusal's signal is
    // taken away first, and nnCompat waits for the right one.)
    const int gpu_104 = nx2_compat && type == 0x78 && (rd32(m + 4) & 0x3FF) == 2 && starts(who, "appletOE.");
    const int gpu_event = nx2_compat && type == 28 && (rd32(m + 4) & 0x3FF) == 1 && starts(who, "appletOE.");
    const u32 gpu_event_number = rd32(m + 8);
    // (the display service's SetRefreshRateCapability (TIPC type 317, six words: the display's name, the rates allowed, the rates
    // asked about), which nnCompat sends once for the display it opened. Its session and the display's name are kept for the
    // overlay's "120 (experimental)", which asks the same of it as a Switch 2 game does: rate bit 1 (120 Hz) allowed.)
    // (Known by its requests, not by the session's name, which isn't always the same (the 120 Hz build of 2026-12-12 looked for
    // "appletOE." and never saw it): the display opened first (OpenDisplay, type 117, three words: its name and a notification's
    // number), then 317 on the same session with the same name.)
    // (nnCompat sends requests of that shape to other services too: the last eight are kept, not one; with one, the display's
    // was gone by the time of its 317, 2026-12-12)
    static u32 vi2_opened_on[8], vi2_opened_next;
    static u64 vi2_opened_name[8];
    if (nx2_compat && type == 117 && (rd32(m + 4) & 0x3FF) == 3 && starts(module, "compat")) {
        const u32 k = __atomic_fetch_add(&vi2_opened_next, 1, __ATOMIC_RELAXED) % 8;
        vi2_opened_on[k] = h, vi2_opened_name[k] = rd64(m + 8);
        // (In handheld nnCompat sends no 317 at all (2026-12-12): the display is known by its name instead, a word of text
        // ("Default", as the SDK's own; the other services' requests of this shape carry numbers): a letter, then letters, digits
        // or nothing.)
        const u8 *nm = m + 8;
        int text_name = (nm[0] >= 'A' && nm[0] <= 'Z') || (nm[0] >= 'a' && nm[0] <= 'z');
        for (u32 j = 1, end = 0; text_name && j < 8; j++) {
            const u8 c = nm[j];
            if (!c) end = 1;
            else if (end || !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) text_name = 0;
        }
        // (Not every display it opens is the screen's: a game's compat code opened "cpyrght" first and "default" after (2026-12-13),
        // and the overlay's 120 Hz and variable refresh sent to the first were taken and did nothing. The one named "default", in
        // any case, is taken over any other; another only while none is known.)
        static int vi2_is_default;
        const int is_default = text_name && (nm[0] | 0x20) == 'd' && (nm[1] | 0x20) == 'e' && (nm[2] | 0x20) == 'f' && (nm[3] | 0x20) == 'a' &&
                               (nm[4] | 0x20) == 'u' && (nm[5] | 0x20) == 'l' && (nm[6] | 0x20) == 't' && !nm[7];
        if (text_name && !nx2_vi2_compat_said && (!nx2_vi2_session || (is_default && !vi2_is_default))) {
            nx2_vi2_session = h, nx2_vi2_display = rd64(m + 8), vi2_is_default = is_default;
            char said[9] = {0};
            for (u32 j = 0; j < 8; j++) said[j] = (char)nm[j];
            nx2_log("[vi2] nnCompat opens the display \"%s\" (session %x, %s): the overlay's 120 Hz and variable refresh go there\n", said, (u64)h,
                    who);
        } else if (text_name) {
            char said[9] = {0};
            for (u32 j = 0; j < 8; j++) said[j] = (char)nm[j];
            static u32 said_other;
            if (__atomic_fetch_add(&said_other, 1, __ATOMIC_RELAXED) < 4)
                nx2_log("[vi2] nnCompat opens the display \"%s\" too (session %x, %s): not the one the overlay uses\n", said, (u64)h, who);
        }
    }
    int vi2_rates = 0;
    if (nx2_compat && type == 317 && (rd32(m + 4) & 0x3FF) == 6) {
        for (u32 k = 0; k < 8; k++)
            if (vi2_opened_on[k] == h && vi2_opened_name[k] == rd64(m + 8)) vi2_rates = 1;
        static u32 said317;
        if (!vi2_rates && __atomic_fetch_add(&said317, 1, __ATOMIC_RELAXED) < 4)
            nx2_log("[vi2] a request 317 of six words, not taken for the display's: %s (handle %x) from %s+%x: %x %x %x\n", who, (u64)h, module,
                    off, rd64(m + 8), rd64(m + 16), rd64(m + 24));
    }
    if (vi2_rates) {
        nx2_vi2_session = h, nx2_vi2_display = rd64(m + 8), nx2_vi2_compat_allowed = rd64(m + 16), nx2_vi2_compat_said = 1;
        nx2_log("[vi2] nnCompat sets the display's refresh rates (session %x, display %x): allowed %x of %x\n", (u64)h, nx2_vi2_display,
                rd64(m + 16), rd64(m + 24));
    }
    for (u32 k = 0; (gpu_103 || gpu_104) && k < 0x20; k++) gpu_asked[k] = m[k];
#endif
    u32 rc = forced ? 0 : svcSendSyncRequest(h);
#if defined(__SWITCH2__) && defined(NX2_LOADER)
    if (vi2_rates) nx2_log("[vi2] ... answered: %x\n", (u64)(rc ? rc : short_result(m)));
    // (the place of the session closed above is the system's again only once the applet service has seen it closed: until then
    // sm still says "out of sessions" (0x615). Asked again for half a second at most.)
    for (int k = 0; compat_applet && !rc && !q && type >= 16 && short_result(m) == 0x615 && k < 50; k++) {
        svcSleepThread(10000000);
        for (u32 j = 0; j < 0x100; j++) m[j] = asked[j];
        rc = svcSendSyncRequest(h);
        if (rc || short_result(m) != 0x615)
            nx2_log("[applet] appletOE given to the Switch 2's code for Switch games after %u more tries (%x, %x)\n", (u64)k + 1, (u64)rc,
                    (u64)(rc ? 0 : short_result(m)));
    }
    // (103 refused: asked again as 101, first with the byte nnCompat sent at 0x18 where the SDK puts its byte (0x1c), then with 0.
    // A grant is handed to nnCompat as its own answer: type 119 again, the result and the memory's number in their places. The
    // event nnCompat then waits for was signalled by the service with the refusal (it went on at once, 08:22). Two refusals leave
    // the first answer as it was.)
    if (gpu_103 && !rc && rd32(m) == 0x77 && rd32(m + 8) == 0x2F3) {
        u8 refused[0x10];
        for (u32 k = 0; k < 0x10; k++) refused[k] = m[k];
        static u32 gpu_said;  // (the first 8 in full; nnCompat makes GPU memory again and again)
        const int tell = __atomic_fetch_add(&gpu_said, 1, __ATOMIC_RELAXED) < 8;
        u64 there = 0, held = 0;
        svcGetInfo(&there, 31, CUR_PROCESS_HANDLE, 0), svcGetInfo(&held, 32, CUR_PROCESS_HANDLE, 0);
        MemoryInfo mi = {0};
        u32 pi = 0;
        const u64 at = (u64)rd32(gpu_asked + 8) | (u64)rd32(gpu_asked + 12) << 32;
        svcQueryMemory(&mi, &pi, at);
        if (tell)
            nx2_log("[gpu] request 103 for GPU memory [%x, %x] (byte %x, event %u) refused: %x. The memory: type %x, attribute %x, access %x, "
                "in a piece at %x of %x bytes; memory for graphics in this program's name: %u MB, %u KB in use\n",
                at, (u64)rd32(gpu_asked + 16) | (u64)rd32(gpu_asked + 20) << 32, (u64)gpu_asked[0x18], (u64)rd32(gpu_asked + 0x1c), (u64)0x2F3,
                (u64)mi.type, (u64)mi.attr, (u64)mi.perm, mi.addr, mi.size, there >> 20, held >> 10);
        int given = 0;
        for (int way = 0; way < 2 && !given; way++) {
            for (u32 k = 0; k < 0x20; k++) m[k] = gpu_asked[k];
            put32(m, 0x75);  // (command 101)
            m[0x18] = m[0x19] = m[0x1A] = m[0x1B] = 0;
            put32(m + 0x1C, way ? 0 : gpu_asked[0x18]);
            const u32 rc2 = svcSendSyncRequest(h);
            const u32 res = rc2 ? rc2 : rd32(m + 8);
            given = !rc2 && rd32(m) == 0x75 && !res;
            if (given && tell)
                nx2_log("[gpu]   asked again as 101 (CreateGpuMemory), its byte %x: granted, the memory's number %x\n",
                        (u64)(way ? 0 : gpu_asked[0x18]), (u64)rd32(m + 12));
            else if (!given && tell)
                nx2_log("[gpu]   asked again as 101 (CreateGpuMemory), its byte %x: %x\n", (u64)(way ? 0 : gpu_asked[0x18]), (u64)res);
        }
        if (given) put32(m, 0x77);
        else
            for (u32 k = 0; k < 0x10; k++) m[k] = refused[k];
    }
    static u32 gpu_events[64];  // (the handle of each event number, as the GPU session's 12 gave it)
    if (gpu_event && !rc) {
        const u32 e = answer_handle(m);
        if (e) gpu_events[gpu_event_number & 63] = e;
    }
    if (gpu_104 && !rc && rd32(m) == 0x78 && rd32(m + 8) == 0x2F3) {
        u8 refused[0x10];
        for (u32 k = 0; k < 0x10; k++) refused[k] = m[k];
        static u32 back_said;
        const int tell = __atomic_fetch_add(&back_said, 1, __ATOMIC_RELAXED) < 8;
        const u32 memory = rd32(gpu_asked + 8), event = rd32(gpu_asked + 12), e = gpu_events[event & 63];
        const u32 cleared = e ? svcResetSignal(e) : ~0u;  // (0: the refusal had signalled it; otherwise it hadn't)
        for (u32 k = 0; k < 0x10; k++) m[k] = gpu_asked[k];
        put32(m, 0x76);  // (command 102)
        const u32 rc2 = svcSendSyncRequest(h);
        const u32 res = rc2 ? rc2 : rd32(m + 8);
        const int given = !rc2 && rd32(m) == 0x76 && !res;
        if (tell || !given)
            nx2_log("[gpu] request 104 giving back GPU memory %x (event %u) refused: 2f3. Its event's signal taken away: %x (handle %x). "
                    "Asked again as 102 (DestroyGpuMemory): %x%s\n", (u64)memory, (u64)event, (u64)cleared, (u64)e, (u64)res,
                    given ? ", granted" : "");
        if (given) put32(m, 0x78);
        else
            for (u32 k = 0; k < 0x10; k++) m[k] = refused[k];
    }
#endif
    if (forced) {  // (<folder>/refuse: as if sm: had said "not allowed")
        for (u32 k = 0; k < 0x100; k++) m[k] = 0;
        if (q) put32(m + 4, 8), put32(m + 16, 0x4F434653), put32(m + 24, 0x1015);
        else put32(m + 4, 1), put32(m + 8, 0x1015);
    }
    if (bytes) bytes_said("the system answered", m);
#ifdef __SWITCH2__
    if (applet_watch) bytes_said("the system answered", m);
    // (the system's message that the program is to close, 4: the user closed the game. A run that ends after it is not one that
    // ended badly; log.c)
    if (applet_sdk && h == applet_sdk && applet_receive && !rc) {
        const u8 *o = payload(m, "SFCO");
        if (o && !rd32(o + 8) && rd32(o + 16) == 4) {
            nx2_log("[applet] the system tells the game to close\n");
            nx2_closing();
        }
    }
#endif
    if ((save == 1 || save == 5) && !rc) nx2_save_after(m, save);
    if (nx2_compat && is_applet && !rc && (cmd == 5 || cmd == 60)) switch1_screen(m, cmd);
    if (is_applet && !rc && presel_inflight) {
        const u32 prev_af = nx2_preselected_app_funcs();
        const u32 synth = nx2_preselected_after(m, presel_inflight);
        if (presel_inflight == NX2_PRESEL_INFLIGHT_GET_APP_FUNCS) {
            const u32 cur_af = nx2_preselected_app_funcs();
            if (cur_af && cur_af != prev_af) nx2_log("[applet] application functions is object %u\n", (u64)cur_af);
        } else if (synth) {
            nx2_log("[applet] PopLaunchParameter(PreselectedUser) returned 0x480: synthesized virtual IStorage object %x\n", (u64)synth);
        }
    }
#ifdef __SWITCH2__
    // (the answer to "clone this session", for an SDK that asked in the newer form: the result where that form has it, after the handle)
    if (tipc && h != (u32)r[0] && !rc) {
        const u8 *o = payload(m, "SFCO");
        const u32 res = o ? rd32(o + 8) : 0xE401;
        m[0x10] = (u8)res, m[0x11] = (u8)(res >> 8), m[0x12] = (u8)(res >> 16), m[0x13] = (u8)(res >> 24);
        m[4] = 1, m[5] = 0;  // one word of data (the handle's descriptor is kept)
    }
#endif
    const u8 *a = q ? payload(m, "SFCO") : NULL;
    u32 result = a ? rd32(a + 8) : (!q && type >= 16 ? short_result(m) : 0), got = rc ? 0 : answer_handle(m);
    if (is_bcat && !rc && bcat_req_ok && (bcat_req.type == 4 || bcat_req.type == 6) && bcat_req.has_sfci) {
        if (nx2_bcat_is_sync_cmd(bcat_req.cmd) && nx2_bcat_is_offline_donor_error(result)) {
            u32 bid = 0;
            nx2_bcat_synthesize_sync(&bcat_state, m, &bcat_req, result, &bid);
            nx2_log("[bcat] %s command %u returned %x (no donor BCAT storage): returning offline progress (%s %x, result %x)\n", who,
                    (u64)bcat_req.cmd, (u64)result, bcat_req.is_domain ? "object" : "handle", (u64)bid, (u64)result);
            result = 0, got = 0;
        } else if (nx2_bcat_is_cancel_cmd(bcat_req.cmd) && nx2_bcat_is_offline_donor_error(result)) {
            nx2_bcat_reply_ok(m, bcat_req.is_domain);
            nx2_log("[bcat] %s command %u returned %x: answered done\n", who, (u64)bcat_req.cmd, (u64)result);
            result = 0, got = 0;
        }
    }
    if (is_sm && cmd == 1 && !rc && !got) {
        const u32 said = q ? result : short_result(m);
        if (said == 0x1015) {
            // (said plainly and no louder: an SDK asks for the fuller forms of a service first and settles for the plain one, so
            // most of these are nothing; the one a game ends on is named in its report, below)
            nx2_log("[ipc] sm: the service \"%s\" isn't given to the title this was started over (result 1015, not allowed)%s\n", text,
                    own_net ? ": the loader reads the game through it" : forced ? ": made so by <folder>/refuse" : "");
            u32 mine = 0;
            u8 refusal[0x100];  // (sm:'s own answer, kept: the looks at the service's family write over it)
            for (u32 k = 0; k < 0x100; k++) refusal[k] = m[k];
            if (never_stood(text))
                nx2_log("[ipc]   and the port can't stand in for that one: a game that needs it needs another game to be started over\n");
            else if (__atomic_load_n(&stood_count, __ATOMIC_RELAXED) < STOOD && (forced || !family_given(m, asked, h, text))) {
                u32 index = __atomic_load_n(&stood_count, __ATOMIC_RELAXED);
                int claimed = 0;
                while (index < STOOD) {
                    if (__atomic_compare_exchange_n(&stood_count, &index, index + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                        claimed = 1;
                        break;
                    }
                }
                if (claimed && (mine = stood_handle()) != 0) {
                    for (u32 k = 0; k < 9; k++) stood[index].name[k] = text[k];
                    stood_set(mine, 0, index, text);
                    nx2_log("[ipc]   THE PORT STANDS IN FOR \"%s\": the game is given a session that answers every request with nothing. What the game "
                            "does with that service won't work; the game itself goes on\n", text);
                }
            }
            if (mine) {  // the answer sm: would have given, in the form the game's SDK asked in: a handle, and "done"
                for (u32 k = 0; k < 0x100; k++) m[k] = 0;
                put32(m + 8, 1u << 5), put32(m + 12, mine);
                if (q) put32(m + 4, 0x80000000u | 8), put32(m + 16, 0x4F434653);
                else put32(m + 4, 0x80000000u | 1);
                result = 0, got = 0;  // (named above already: not to be named again as sm:'s own)
            } else {
                for (u32 k = 0; k < 9; k++) refused_service[k] = text[k];
                // (the answer as sm: gave it, byte for byte. Written anew here, in the form it was thought to have, a later SDK
                // read "done" and a handle of 0 in it, and ended on the handle; seen on a console, 2026-11-25.)
                for (u32 k = 0; k < 0x100; k++) m[k] = refusal[k];
            }
        } else if (said && tipc)
            nx2_log("[ipc] sm: the service \"%s\" isn't given: result %x\n", text, (u64)said);
    }
#ifdef __SWITCH2__
    if (applet_sdk && (u32)r[0] == applet_sdk && !rc && !result) applet_answered(m, got);
#endif
    if (got && !result) {
        if (is_sm && cmd == 1) {
            session_set(got, text, NULL, ~0u);
#ifdef __SWITCH2__
#ifdef NX2_LOADER
            if (compat_applet)
                nx2_log("[applet] the Switch 2's code for Switch games has its own appletOE session (%x): not redirected\n", (u64)got);
            else
#endif
            if (text[0] == 'a' && text[1] == 'p' && text[2] == 'p' && text[3] == 'l' && text[4] == 'e' && text[5] == 't') applet_named(got);
#endif
        }
        else session_set(got, who, NULL, cmd);
    }
    // (a request that failed is always said, a few hundred times at most: it is what a game is most often ended for, and the log's
    // budget of ordinary lines is long spent by then)
    static int failures = 300;
    const int failed = (rc && !(rc == 0xF601 && type == 2)) || result;
    if (log || (failed && __atomic_fetch_sub(&failures, 1, __ATOMIC_RELAXED) > 0))
        nx2_log("[ipc] %s (handle %x) type %u command %d%s%s: kernel %x, result %x%s%s, from %s+%x%s", who, (u64)h, (u64)type, (s64)(s32)cmd,
                is_sm && cmd == 1 ? " " : "", is_sm && cmd == 1 ? text : "", (u64)rc, (u64)result, got ? ", a session: " : "",
                got ? session_name(got) : "", module, off, "\n");
    r[0] = rc;
}

void nx2_vsync_tick(void);  // gl2.c (a Switch 2's)
#ifdef __SWITCH2__
// cores=wide (game.cfg, the overlay's "More CPU cores"): a Switch game's cores 0 to 2 are the Switch 2's; its core 0 is the main
// thread's alone, the others are given core 3 for it, and a thread free to move among two or more of them may go to cores 4 and 5
// too. What the game asked for each thread is kept, so that the switch can be turned off and on as the game runs. Were the kernel
// to refuse the wide one, what the game asked is done.
extern u32 nx2_threads[96];
static s8 wide_core[96];
static u8 wide_asked[96], wide_known[96];
static int wide_used;
static int wide_index(u32 h) {
    for (int k = 0; k < 96; k++)
        if (nx2_threads[k] == h) return k;
    return -1;
}
static void wide_note(int k, s32 core, u64 mask) {
    if (k < 0 || k >= 96) return;
    wide_core[k] = (s8)core, wide_asked[k] = (u8)mask, wide_known[k] = 1;
}
static u32 wide_set(Handle h, s32 core, u64 mask) {
    u64 tid = 0;
    if (nx2_wide && mask && !(mask & ~7ull) && !svcGetThreadId(&tid, h) && tid != nx2_wide_main) {
        u64 m = (mask & 6) | ((mask & 1) << 3);
        if (__builtin_popcountll(mask) >= 2) m |= 0x30;
        s32 c = core == 0 ? 3 : core;
        if (c == -3) {  // ("keep the ideal core": kept only if it is still among the cores)
            s32 was = -9;
            u64 had = 0;
            if (!svcGetThreadCoreMask(&was, &had, h) && (was < 0 || !(m >> was & 1))) c = __builtin_ctzll(m);
        }
        if (!svcSetThreadCoreMask(h, c, m)) return 0;
    }
    return svcSetThreadCoreMask(h, core, mask);
}
void nx2_wide_switch(int on) {  // (the overlay's menu, on a thread of the game's: system calls and the log only)
    if (!nx2_wide_ok) return;
    nx2_wide = on != 0;
    if (on) wide_used = 1;
    u32 moved = 0, refused = 0;
    for (int k = 0; k < 96; k++) {
        if (!nx2_threads[k] || !wide_known[k]) continue;
        const s32 core = wide_core[k] == -3 ? -1 : wide_core[k];  // ("keep": as the moment it is turned, any of its cores)
        if (wide_set(nx2_threads[k], core, wide_asked[k])) refused++;
        else moved++;
    }
    nx2_log("[svc] cores=wide %s as the game runs: %u threads moved, %u refused (gone, most likely)\n", on ? "on" : "off", (u64)moved, (u64)refused);
}
#else
void nx2_wide_switch(int on) { (void)on; }
#endif
int nx2_svc(u64 *r, u32 n) {
#ifdef __SWITCH2__
    if (n == 0x0b) nx2_vsync_tick();  // (SleepThread)
#endif
#ifdef NX2_GAME_MB
    // (How much of its stack a thread has left when it makes a system call: the call costs it nothing on its console, and here the
    // registers are kept on its stack, 192 bytes below where it was. A thread of 4 KB may not have them. Each new least is said.)
    if (nx2_stackwatch) {
        static u64 least = ~0ull;
        MemoryInfo mi;
        u32 pi;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)r))) {
            const u64 left = (u64)r - mi.addr, was = __atomic_load_n(&least, __ATOMIC_RELAXED);
            if (left < was && left < 0x1000) {
                __atomic_store_n(&least, left, __ATOMIC_RELAXED);
                const char *module;
                u64 off;
                site_of(r, &module, &off);
                nx2_log("[stack] system call %x from %s+%x: %u bytes of the thread's stack left below the port's 192 (the stack's memory: %x bytes at %x, kind %u)\n",
                        (u64)n, module, off, left, mi.size, mi.addr, (u64)mi.type);
            }
        }
    }
#endif
    const u32 seen = n < 0xC0 ? __atomic_fetch_add(&counts[n], 1, __ATOMIC_RELAXED) : 0;
#ifdef NX2_GAME_MB
    // (The first use of each system call, always said: one the kernel doesn't allow this process, which is an installed Switch
    // game's, ends the program at once and with no word, as a try of this port's own showed; 2026-11-24.)
    if (!seen) {
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        nx2_log("[svc] the first use of system call %x %s (%x, %x, %x, %x), from %s+%x\n", (u64)n, name_of(n), r[0], r[1], r[2], r[3], module, off);
    }
#endif
    // (from nnMain on, every call but the locks' and the clock's, which come by the thousand)
    const int quiet = n == 0x1A || n == 0x1B || n == 0x1C || n == 0x1D || n == 0x1E || n == 0x10 || n == 0x34 || n == 0x35;
    const int more = verbose && nx2_debug && !quiet && __atomic_fetch_sub(&budget, 1, __ATOMIC_RELAXED) > 0;
#ifdef __SWITCH2__
    {  // (who asks what memory an address inside the program is in, or what is at the program's start: a few times)
        static u32 asked;
        if (n == 0x06 && verbose && ((r[2] & 0xFFF) || r[2] == 0x8000000) && r[2] < 0x10000000 && __atomic_fetch_add(&asked, 1, __ATOMIC_RELAXED) < 6) {
            nx2_log("[svc] QueryMemory of %x, asked by:\n", r[2]);
            callers_said();
        }
    }
#endif
#ifdef __SWITCH2__
    if (n == 0x80) {  // (a call a Switch 2's SDK makes on memory its graphics driver uses: made here, so that what the kernel says is seen)
        typedef struct {
            u64 x0, x1;
        } Two;
        extern const u32 nx2_svc_stubs[];  // (svc_entry.s: "svc n; ret", 8 bytes each)
        const u64 a = r[0], b = r[1], c = r[2], d = r[3];
        const Two out = ((Two (*)(u64, u64, u64, u64, u64, u64, u64, u64))(nx2_svc_stubs + 2 * 0x80))(a, b, c, d, r[4], r[5], r[6], r[7]);
        r[0] = out.x0, r[1] = out.x1;
        static u32 said;
        if (out.x0 || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 12)
            nx2_log("[svc] 80 (%x, %x, %x, %x): the kernel says %x (then %x)\n", a, b, c, d, out.x0, out.x1);
        return 1;
    }
#endif
    if (n == 0x21) {
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        send_sync(r, module, off, seen < 3 || more || nx2_ipclog);
        return 1;
    }
    if (n == 0x1F) {  // ConnectToNamedPort(out handle, name): sm: is where every service is asked for
        const char *name = (const char *)r[1];
        Handle h = 0;
        u32 rc = svcConnectToNamedPort(&h, name);
        nx2_log("[svc] 1f ConnectToNamedPort %s: %x, handle %x\n", name, (u64)rc, (u64)(rc ? 0 : h));
        // Refused on a Switch (10801: the process's limit of sessions reached; log, 2026-11-22), where the host library has one to
        // sm: already: the SDK is given that one.
        if (rc && name[0] == 's' && name[1] == 'm' && name[2] == ':' && !name[3] && serviceIsActive(smGetServiceSession())) {
            h = smGetServiceSession()->session, rc = 0;
            nx2_log("[svc] ... the SDK gets the host library's session to sm: (handle %x)\n", (u64)h);
        }
        if (!rc) session_set(h, name, NULL, ~0u);
        r[0] = rc, r[1] = h;
        return 1;
    }
    if (seen < 3 || more) {
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        nx2_log("[svc] %2x %s (%x, %x, %x, %x) from %s+%x%s\n", (u64)n, name_of(n), r[0], r[1], r[2], r[3], module, off,
                seen == 2 && !verbose ? " (its later uses aren't logged)" : "");
    }
    if (n == 0x16) {
        session_forget((u32)r[0]);  // CloseHandle
#if defined(__SWITCH2__) && defined(NX2_LOADER)
        if (applet_sdk_shut && (u32)r[0] == applet_sdk) {  // (closed already, above)
            r[0] = 0;
            return 1;
        }
#endif
        if (nx2_bcat_is_prog_handle((u32)r[0])) {
            nx2_bcat_close_prog_handle(&bcat_state, (u32)r[0]);
            r[0] = 0;
            return 1;
        }
        if (nx2_bcat_is_event_handle((u32)r[0])) {
            nx2_bcat_close_event_handle(&bcat_state, (u32)r[0]);
            r[0] = 0;
            return 1;
        }
    }
    if ((n == 0x17 || n == 0x12) && nx2_bcat_is_event_handle((u32)r[0])) {
        nx2_bcat_clear_event(&bcat_state, (u32)r[0]);
        r[0] = 0;
        return 1;
    }
    // (a handle of the port's own, standing for a service the started-over title may not open: closed, reset, waited on here)
    if ((n == 0x16 || n == 0x17 || n == 0x12) && STOOD_HANDLE(r[0])) {
        r[0] = 0;
        return 1;
    }
    if (n == 0x18 && r[1] && r[2] >= 1 && r[2] <= 64) {  // WaitSynchronization(out index, handles, count, timeout)
        const u32 *all = (const u32 *)r[1];
#ifdef __SWITCH2__
        // The applet's event, with the focus message still to give: handle both single-handle and multi-handle waits
        if (applet_message && applet_event) {
            for (u32 k = 0; k < (u32)r[2]; k++)
                if (all[k] == applet_event) {
                    r[0] = 0, r[1] = k;
                    return 1;
                }
        }
#endif
        u32 real[64], place[64], count = 0, mine = 0;
        for (u32 k = 0; k < (u32)r[2]; k++) {
            if (nx2_bcat_event_is_signaled(&bcat_state, all[k])) {
                r[0] = 0, r[1] = k;
                return 1;
            }
            if (STOOD_HANDLE(all[k])) mine++;
            else real[count] = all[k], place[count++] = k;
        }
        if (mine) {  // the wait goes on for the kernel's own handles alone (with none, until its time is up): the port's never signal
            s32 index = -1;
            const u32 rc = svcWaitSynchronization(&index, real, (s32)count, r[3]);
            r[0] = rc, r[1] = !rc && index >= 0 && (u32)index < count ? place[index] : (u64)(s64)index;
            return 1;
        }
    }
    switch (n) {
#ifdef __SWITCH2__
    case 0x10:  // GetCurrentProcessorNumber: with cores=wide, cores 3 to 5 told as 0 to 2, the only ones a Switch game knows
        // (once on: a thread may still be on one of them a moment after it is turned off. And on from game.cfg too: only the
        // overlay's switch said so once, and a game that indexes its own per-core data by this number read past it and ended at
        // its start, a data abort each time, 2026-12-13)
        if (!wide_used && !nx2_wide) return 0;
        r[0] = (u64)svcGetCurrentProcessorNumber();
        if (r[0] >= 3 && r[0] < 6) r[0] -= 3;
        return 1;
#endif
    case 0x29: {  // GetInfo(out, type, handle, sub)
        // The host initially held almost all process memory in its heap. Report a configured
        // total to the game and update its used amount as the kernel's free memory changes.
        const u32 type = (u32)r[1];
#ifdef NX2_GAME_MB
        // Keep the configured total plus 128 MiB for the program. Report used memory so
        // total minus used follows the kernel's live free memory within that budget.
        if ((type == 6 || type == 7 || type == 21 || type == 22) && heap_max && !nx2_vam) {
            const u64 reported_total = (128ull << 20) + heap_max + compat_block();
            // Before the game's first SetHeapSize call, preserve the startup answer used
            // to size its initial heap. Later queries follow the kernel's live free memory.
            if (!__atomic_load_n(&heap_size_called, __ATOMIC_ACQUIRE)) {
                r[0] = 0;
                r[1] = type == 6 || type == 21 ? reported_total : 128ull << 20;
                return 1;
            }
            r[0] = 0, r[1] = type == 6 || type == 21 ? reported_total : (128ull << 20);
            if (type == 7 || type == 22) {
                u64 total = 0, used = 0;
                if (R_SUCCEEDED(svcGetInfo(&total, type == 7 ? 6 : 21, (Handle)r[2], 0)) &&
                    R_SUCCEEDED(svcGetInfo(&used, type, (Handle)r[2], 0))) {
                    const u64 free = total > used ? total - used : 0;
                    u64 room = heap_max;
#ifdef NX2_LOADER
                    // (With the Switch 2's code for Switch games, its start sets a heap of its own before the game's main, and the
                    // game then grows it by what it is told is free: told the kernel's free memory, all of the heap it was told
                    // of, it asked for more than that and was refused, and the SDK ended the program (2026-12-12). What is free is
                    // what is left of that heap and the compat code's block.)
                    if (nx2_compat) room = heap_max + compat_block() > heap_now ? heap_max + compat_block() - heap_now : 0;
#endif
                    r[1] = reported_total - (free < room ? free : room);
                }
            }
            return 1;
        }
        // Started over a title with no system resource, with the pool of vam.c taken (and only then: nothing changes for a game
        // started over a title that has some):
        if ((type == 6 || type == 7 || type == 21 || type == 22) && heap_max) {
            // (The program, as told: its modules and 2 MB, 128 MB at the most. A Switch game's HeapDef has a "Program" heap of
            // 87040 KB (85 MB) and modules of 70 MB: told of 128 MB it ended itself at the check, and told of its modules and
            // 16 MB (86 MB) as well; logs and its HeapDef, 2026-11-26.)
            static u64 program;
            if (!program) {
                u64 bytes = 2ull << 20;
                for (unsigned k = 0; k < nx2_module_count; k++) bytes += nx2_modules[k].end;
                bytes = (bytes + 0xFFFFF) & ~0xFFFFFull;
                program = bytes < (128ull << 20) ? bytes : (128ull << 20);
                nx2_log("[nx2] the game is told its program is %u MB of the memory in use (its modules, and 2 MB)\n", program >> 20);
            }
            // (Memory in use counts the heap the game has set, as on its console: nn::os::QueryMemoryInfo takes the heap from it
            // to find the program's size, and with the program alone said to be in use after the game had set a heap of 7242 MB,
            // that came out below nothing and the same game ended itself at the same check; log, 2026-11-26.)
            // (With the Switch 2's code for Switch games, that heap has the code's own block in it, set before the game's main: without
            // the block in the total, a game was told that much less was free than there is; 2026-12-14.)
            r[0] = 0, r[1] = program + (type == 6 || type == 21 ? heap_max + compat_block() : heap_now);
            return 1;
        }
#endif
        if ((type == 7 || type == 22) && heap_max) {
            u64 total = 0;
            if (R_SUCCEEDED(svcGetInfo(&total, type == 7 ? 6 : 21, (Handle)r[2], 0)) && total > heap_max) {
                r[0] = 0, r[1] = total - heap_max;
                return 1;
            }
        }
        return 0;
    }
    case 0x02:    // SetMemoryPermission(address, size, permission)
    case 0x03: {  // SetMemoryAttribute(address, size, mask, value)
        // A later SDK makes part of each module's data read-only once the modules are put together, and locks it so (the table
        // of the functions a module calls is in that part). The port gives a slot of that table the function itself after the
        // slot's first call is said in the log (loader.c's nx2_plt_called), which is a write there: left read-only, the write
        // ended the game at its first call (seen on a console, 2026-11-25). A module's own data is left writable, then, as it
        // is for a game of an earlier SDK; any other memory the game asks this of is the kernel's to answer.
        const char *module = "?";
        u64 off = r[0];
        const int lock = n == 0x02 ? (u32)r[2] == 1 : ((u32)r[2] & 0x10) && ((u32)r[3] & 0x10);
        if (!nx2_noplt && lock && nx2_where(r[0], &module, &off)) {
            static u32 said;
            if (said++ < 12) nx2_log("[svc] %s of %s+%x, %x bytes, read-only: left writable (the port writes its table of calls)\n", name_of(n), module, off, r[1]);
            r[0] = 0;
            return 1;
        }
        return 0;
    }
    case 0x04: {  // MapMemory(to, from, size): done here, so that a refusal is seen (a thread's stack is mapped so by the SDK)
        const u32 rc = svcMapMemory((void *)r[0], (void *)r[1], r[2]);
        static u32 maps;
        const u32 count = __atomic_add_fetch(&maps, 1, __ATOMIC_RELAXED);
        if (rc || (nx2_debug && r[2] > 0x100000)) nx2_log("[svc] MapMemory %u: %x bytes of %p to %p: %x%s\n", (u64)count, r[2], r[1], r[0], (u64)rc, rc ? " (REFUSED)" : "");
        r[0] = rc;
        return 1;
    }
    case 0x08: {  // CreateThread(out handle, entry, argument, stack top, priority, core): done here, so that what the kernel says is seen
        static u32 made;
        if (nx2_debug) {
            const char *em = "?";
            u64 eo = r[1] & ((1ull << 39) - 1);
            nx2_where(eo, &em, &eo);
            nx2_log("[svc] a thread is asked for: its function %s+%x, given %p, stack top %p" "\n", em, eo, r[2], r[3]);
        }
        Handle h = 0;
        const u32 rc = svcCreateThread(&h, (ThreadFunc)r[1], (void *)r[2], (void *)r[3], (int)r[4], (int)r[5]);
        const u32 count = __atomic_add_fetch(&made, 1, __ATOMIC_RELAXED);
        if (!rc && count <= sizeof nx2_threads / sizeof *nx2_threads) nx2_threads[count - 1] = h;  // (for the watcher, loader.c)
#ifdef __SWITCH2__
        // (A thread the game asks no core for, "the default one": the system here has that be core 0 alone for every such thread,
        // and a game whose threads were made to share three cores had them all take turns on one. A game makes 46
        // threads so; measured, 2026-11-24. Each is given the first three cores to move among, one of them to prefer, in turn.
        // (No file is looked for here to turn it off: this runs as the game, where the C library isn't to be used.)
        if (!rc && (s32)r[5] == -2) {
            static int asked, spread;
            if (!asked) {
                asked = 1;
                u64 allowed = 0;
                svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
                spread = (allowed & 7) == 7 && !nx2_onecore;
                if (nx2_wide && (allowed & 0x3f) != 0x3f) nx2_wide = 0;  // (cores=wide needs the six)
                nx2_log("[svc] the game's threads that ask for no core: %s (the system allows cores %x)\n",
                        !spread ? "left on the default core" : nx2_wide ? "given cores 1 to 5 to move among (cores=wide)" : "given cores 0 to 2 to move among", allowed);
            }
            if (spread && !nx2_pin) {
                wide_note((int)count - 1, (s32)(count % 3), 7);  // (as it is without cores=wide: cores 0 to 2, one preferred)
                svcSetThreadCoreMask(h, nx2_wide ? (s32)(1 + count % 5) : (s32)(count % 3), nx2_wide ? 0x3e : 7);
            }
        } else if (!rc && (s32)r[5] >= 0 && (s32)r[5] < 3 && !nx2_pin) {  // (a core asked: kept, or moved by cores=wide)
            wide_note((int)count - 1, (s32)r[5], 1u << r[5]);
            if (nx2_wide) wide_set(h, (s32)r[5], 1u << r[5]);
        }
        // (<folder>/pin: a thread never changes core. A try for a Switch 2 game's code, which signs its return addresses with a key
        // of the processor's: were the key not the same on every core for this process, a thread moved between a function's start
        // and its return would return to nowhere.)
        if (!rc && nx2_pin) {
            const s32 core = (s32)r[5] >= 0 ? (s32)r[5] : (s32)(count % 3);
            svcSetThreadCoreMask(h, core, 1u << core);
        }
#endif
#ifdef NX2_GAME_MB
        if (!rc) {
            s32 now = -9;
            u64 mask_now = 0;
            svcGetThreadCoreMask(&now, &mask_now, h);
            nx2_log("[svc] thread %u of the game's (handle %x): priority %d, core %d asked; it has core %d, cores %x\n", (u64)count, (u64)h, (s64)(s32)r[4],
                    (s64)(s32)r[5], (s64)now, mask_now);
        }
#endif
        if (rc || nx2_debug) nx2_log("[svc] thread %u of the game's: priority %d, core %d: %x%s\n", (u64)count, (s64)(s32)r[4], (s64)(s32)r[5], (u64)rc, rc ? " (REFUSED)" : "");
        if (!rc && nx2_hold_from && (int)count >= nx2_hold_from && (int)count <= nx2_hold_to && held_count < 16) held[held_count++] = h;
        r[0] = rc, r[1] = h;
        return 1;
    }
    case 0x09:  // StartThread(handle): not done for a thread that is held (<folder>/hold)
        for (u32 k = 0; k < held_count; k++)
            if (held[k] == (u32)r[0]) {
                nx2_log("[svc] thread %x is held: not started (<folder>/hold)" "\n", r[0]);
                r[0] = 0;
                return 1;
            }
        return 0;
    case 0x2C:
    case 0x2D: {  // MapPhysicalMemory, UnmapPhysicalMemory(address, size): done here, so that what the kernel says is seen
        const u32 rc = n == 0x2C ? svcMapPhysicalMemory((void *)r[0], r[1]) : svcUnmapPhysicalMemory((void *)r[0], r[1]);
#ifndef NX2_LOADER
        static u64 phys_mapped;
#endif
        static u32 said;
        u64 now;
        if (rc) {
            now = __atomic_load_n(&phys_mapped, __ATOMIC_RELAXED);
        } else if (n == 0x2C) {
            now = __atomic_add_fetch(&phys_mapped, r[1], __ATOMIC_RELAXED);
        } else {
            u64 cur = __atomic_load_n(&phys_mapped, __ATOMIC_RELAXED);
            do {
                now = cur > r[1] ? cur - r[1] : 0;
            } while (!__atomic_compare_exchange_n(&phys_mapped, &cur, now, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
        }
        const u32 k = __atomic_add_fetch(&said, 1, __ATOMIC_RELAXED);
        // (A refusal is said the first sixteen times and then at each power of two, not every time: a line's caller waits until
        // the card has the line, log.c, and a game that has taken all the memory there is and asks for more at every picture, sixty
        // times a second, was held up by its own refusals' lines: it stopped for a moment every few seconds; 2026-11-26.)
        static u32 refusals;
        const u32 nth = rc ? __atomic_add_fetch(&refusals, 1, __ATOMIC_RELAXED) : 0;
        if ((rc && (nth <= 16 || (nth & (nth - 1)) == 0)) || (!rc && (k <= 8 || (k & (k - 1)) == 0))) {
            u64 total = 0, used = 0;
            svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
            svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
            nx2_log("[svc] %s of %x bytes at %x: %x%s (call %u; %u KB mapped so; the process has %u KB free)\n", n == 0x2C ? "MapPhysicalMemory" : "UnmapPhysicalMemory",
                    r[1], r[0], (u64)rc, rc ? " (REFUSED)" : "", (u64)k, now >> 10, (total > used ? total - used : 0) >> 10);
#ifdef __SWITCH2__
            // (What the graphics server holds in this process's name, "remote memory": the two figures the SDK itself asks for when
            // a mapping of the game's is refused for lack of it; nn::os::GetRemoteMemoryUsage, report of 2026-11-25.)
            u64 remote_a = 0, remote_b = 0;
            const u32 ra = svcGetInfo(&remote_a, 31, CUR_PROCESS_HANDLE, 0), rb = svcGetInfo(&remote_b, 32, CUR_PROCESS_HANDLE, 0);
            nx2_log("[svc]   remote memory: figure 31 is %u KB (%x), figure 32 is %u KB (%x)\n", remote_a >> 10, (u64)ra, remote_b >> 10, (u64)rb);
#endif
        }
#ifdef NX2_LOADER
        // (for lack of memory: out of memory, out of resource, a limit reached, as the kernel says them)
        if (n == 0x2C && (rc == 0xD001 || rc == 0xCE01 || rc == 0x10801 || rc == 0xFA01)) nx2_told_ran_short(rc);
#endif
        r[0] = rc;
        return 1;
    }
    case 0x45: {  // CreateEvent(out writable handle, out readable handle): done here, so that what the kernel says is seen
        Handle w = 0, rd = 0;
        const u32 rc = svcCreateEvent(&w, &rd);
        static u32 made;
        const u32 k = __atomic_add_fetch(&made, 1, __ATOMIC_RELAXED);
        if (rc || (k & (k - 1)) == 0) nx2_log("[svc] CreateEvent %u: %x%s (handles %x, %x)\n", (u64)k, (u64)rc, rc ? " (REFUSED)" : "", (u64)w, (u64)rd);
        r[0] = rc, r[1] = w, r[2] = rd;
        return 1;
    }
    case 0x15: {  // CreateTransferMemory(out handle, address, size, access): done here, so that what the kernel says is seen
        Handle h = 0;
        const u32 rc = svcCreateTransferMemory(&h, (void *)r[1], r[2], (u32)r[3]);
        static u32 said;
        if (rc || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 16)
            nx2_log("[svc] CreateTransferMemory of %x bytes at %x, access %u: %x%s\n", r[2], r[1], r[3], (u64)rc, rc ? " (REFUSED)" : "");
        r[0] = rc, r[1] = h;
        return 1;
    }
#ifdef NX2_LOADER
    case 0x14: {  // UnmapSharedMemory(handle, address, size): the controllers' memory no longer read once the game gives it up
        if (r[1] == nx2_hid_shmem) nx2_hid_shmem = 0;
        r[0] = svcUnmapSharedMemory((Handle)r[0], (void *)r[1], r[2]);
        return 1;
    }
#endif
    case 0x13: {  // MapSharedMemory(handle, address, size, access)
        const u32 rc = svcMapSharedMemory((Handle)r[0], (void *)r[1], r[2], (u32)r[3]);
#ifdef NX2_LOADER
        // (hid's is 0x40000 bytes: the overlay of nvnwatch.c reads the game's controllers there, read only)
        if (!rc && r[2] == 0x40000 && !nx2_hid_shmem) {
            nx2_hid_shmem = r[1];
            nx2_log("[svc] the controllers' shared memory is at %x (the overlay reads its buttons there)\n", r[1]);
        }
#endif
        static u32 said;
        if (rc || __atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 16)
            nx2_log("[svc] MapSharedMemory of %x bytes at %x, access %u: %x%s\n", r[2], r[1], r[3], (u64)rc, rc ? " (REFUSED)" : "");
        r[0] = rc;
        return 1;
    }
#ifdef __SWITCH2__
    case 0x0F: {  // SetThreadCoreMask(thread, core, mask)
        if (!nx2_pin) {
#ifdef NX2_GAME_MB
            // (a Switch 2 game's own: done here, so that what was asked and what the kernel said are seen, every time)
            // (cores=wide: a Switch game's cores 0 to 2 are the Switch 2's; its core 0 is the main thread's alone, the others are
            // given core 3 for it, and a thread free to move among two or more of them may go to cores 4 and 5 too. Were the kernel
            // to refuse that, what the game asked is done.)
            const u32 h = (u32)r[0];
            if (r[2] && !(r[2] & ~7ull)) wide_note(wide_index(h), (s32)r[1], r[2]);
            const u32 rc = wide_set((Handle)h, (s32)r[1], r[2]);
            s32 now = -9;
            u64 mask_now = 0;
            svcGetThreadCoreMask(&now, &mask_now, (Handle)h);
            // (the first of them, and any that is refused: a game that moves its threads between cores as it runs filled the log's
            // end with these lines, in place of what it did last; report, 2026-11-25)
            static u32 moves;
            if (rc || __atomic_fetch_add(&moves, 1, __ATOMIC_RELAXED) < 80)
                nx2_log("[svc] SetThreadCoreMask of thread %x: core %d, cores %x asked: %x%s; it has core %d, cores %x now\n", (u64)h, (s64)(s32)r[1], r[2],
                        (u64)rc, rc ? " (REFUSED)" : "", (s64)now, mask_now);
            r[0] = rc;
            return 1;
#else
            return 0;
#endif
        }
        const u64 mask = r[2] & 0x3F;
        s32 core = (s32)r[1];
        if (!mask) return 0;  // (no change of the mask asked: the kernel's own)
        if (core < 0 || !(mask >> core & 1)) core = __builtin_ctzll(mask);
        r[0] = svcSetThreadCoreMask((Handle)r[0], core, 1u << core);
        return 1;
    }
#endif
    case 0x01: {  // SetHeapSize(out address, size): the host's heap is this program's; the game's is a block of it
        const u64 size = r[1];
        if (live_base) {  // (a Switch 2 game's: the kernel's own heap, made larger after the host's part)
            void *at = NULL;
            // (More than the game was told of: refused with the kernel's own word for it, "limit reached". The SDK turns that
            // and "out of memory" into a result its caller may get, and ends the program on any other: a game that grows its heap
            // until it is refused was ended by the 0xD201 this used to give, which is "out of handles"; reports, 2026-11-25.)
            const u64 most = heap_max + compat_block();  // (with the compat code, its own block as well: game.c)
            const u32 rc = size > most ? 0x10801 : svcSetHeapSize(&at, live_host + size);
            nx2_log("[svc] SetHeapSize %x (%u MB): the kernel's heap made the host's %u MB and that: %x%s\n", size, size >> 20, live_host >> 20, (u64)rc,
                    size > most ? " (more than the game was told of)" : rc ? " (REFUSED)" : "");
#ifdef NX2_LOADER
            if (!rc && size > heap_now) heap_look(live_base + live_host + heap_now, live_base + live_host + size);
#endif
            if (!rc) heap_now = size;
            __atomic_store_n(&heap_size_called, 1, __ATOMIC_RELEASE);
            r[0] = rc;
            r[1] = live_base + live_host;
            return 1;
        }
        if (!heap_base || size > heap_max) {
            nx2_log("[svc] SetHeapSize %x: more than the %x set aside\n", size, heap_max);
            __atomic_store_n(&heap_size_called, 1, __ATOMIC_RELEASE);
            r[0] = 0x10801;  // (the kernel's "limit reached": what its SDK takes as no more memory)
            return 1;
        }
        heap_now = size;
        __atomic_store_n(&heap_size_called, 1, __ATOMIC_RELEASE);
        r[0] = 0;
        r[1] = (u64)heap_base;
        return 1;
    }
#ifdef __SWITCH2__
    case 0x06: {  // QueryMemory(out MemoryInfo in x0, out PageInfo in w1, address in x2)
        // Hide the host's own homebrew code segments (nx2-game.nro mapped by hbl as ModuleCodeStatic,
        // and hbl itself mapped as CodeStatic) from SDK module scanners (nn::diag::GetAllModuleInfo /
        // nn::ro::detail::FindModuleHeader). Under --whole, every game module is mapped via ldr:ro
        // outside the host image; homebrew NROs begin with `b +0x80` (0x14000020) and "HOMEBREW" at +8,
        // which Switch 2 SDK 20 treats as a ModuleVersion offset and data-aborts dereferencing
        // `base + 0x454D4F48`.
        if (!nx2_whole) return 0;
        extern char _start[];
        const u64 host_base = (u64)_start;
        static u64 host_code_end;
        u64 end = __atomic_load_n(&host_code_end, __ATOMIC_ACQUIRE);
        if (!end) {
            u64 at = host_base;
            for (int k = 0; k < 8; k++) {
                MemoryInfo hi;
                u32 hpi = 0;
                if (R_FAILED(svcQueryMemory(&hi, &hpi, at)) || hi.addr + hi.size <= at) break;
                const u32 ht = hi.type & 0xFFu;
                if (ht != MemType_CodeStatic && ht != MemType_ModuleCodeStatic) break;
                at = hi.addr + hi.size;
            }
            end = at;
            __atomic_store_n(&host_code_end, end, __ATOMIC_RELEASE);
        }
        MemoryInfo mi;
        u32 pi = 0;
        const u32 rc = svcQueryMemory(&mi, &pi, r[2]);
        if (R_SUCCEEDED(rc)) {
            const u32 type = mi.type & 0xFFu;
            if (type == MemType_CodeStatic ||
                (type == MemType_ModuleCodeStatic && mi.addr >= host_base && mi.addr < end)) {
                static u32 hid;
                if (__atomic_fetch_add(&hid, 1, __ATOMIC_RELAXED) < 4)
                    nx2_log("[svc] QueryMemory: hid host segment %x..%x (type %u -> normal)\n", mi.addr, mi.addr + mi.size, (u64)type);
                mi.type = (mi.type & ~0xFFu) | MemType_Normal;
            }
#ifdef NX2_LOADER
            // (With the Switch 2's code for Switch games: for an older game nnCompat finds the module that called it by the code
            // memory the caller is in, whose start must be that module's base, as rtld's record has it. A module kept whole has a
            // page of the port's before its code (the NRO header and the system calls' thunks), mapped as code with it: the
            // kernel's answer begins a page early, and nnCompat found no module and ended the program, 2026-12-12. The answer is
            // said to begin at the module's base.)
            // (Modules made into one image share one stretch of code memory: the answer is the part of the module that has the address,
            // up to the next one's base. It began at the first module's for all of them: nnCompat's nnosInitialize, which asks for the
            // next module's after its caller's, was given itself and called itself until the stack ended, 2026-12-14.)
            if (nx2_compat) {
                u64 base = 0, next = mi.addr + mi.size;
                unsigned of = 0;
                for (unsigned k = 0; k < nx2_module_count; k++) {
                    const u64 at = (u64)nx2_modules[k].text;
                    if (at <= mi.addr || at >= mi.addr + mi.size) continue;
                    if (at <= r[2] && at > base) base = at, of = k;
                    if (at > r[2] && at < next) next = at;
                }
                if (base) {
                    static u32 said;
                    if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 8)
                        nx2_log("[compat] QueryMemory of %x: the code memory said to begin at %s's base %x, not %x\n", r[2], nx2_modules[of].name, base,
                                mi.addr);
                    mi.size = next - base;
                    mi.addr = base;
                }
            }
#endif
            if (r[0]) *(MemoryInfo *)r[0] = mi;
        }
        r[0] = rc;
        r[1] = pi;
        return 1;
    }
#endif
    case 0x07:  // ExitProcess
        nx2_log("[svc] the game exits\n");
        for (u32 k = 0; k < 0xC0; k++)
            if (counts[k]) nx2_log("[svc] %2x %s: %u calls\n", (u64)k, name_of(k), (u64)counts[k]);
        nx2_exit();
    case 0x26: {  // Break(reason, address, size)
        const char *module;
        u64 off;
        site_of(r, &module, &off);
        nx2_log("[svc] Break: reason %x, %x, %x, from %s+%x\n", r[0], r[1], r[2], module, off);
        game_callers_said(r);
        if (r[1] && r[2] == 4) nx2_log("[svc] Break: the result given is %x\n", (u64) * (const u32 *)r[1]);
        if (r[0] & 0x80000000u) {  // a notification only: the game goes on
            r[0] = 0;
            return 1;
        }
        {
            const u32 given = r[1] && r[2] == 4 ? *(const u32 *)r[1] : 0;
            static char why[640];
            if (given == 0x1015 && refused_service[0]) {
                // (put together by hand: this runs as the game's thread, where the C library isn't to be used)
                const char *parts[3] = {"the game's SDK ended the program: the console refuses the service \"", refused_service,
                                        "\" to the game the homebrew menu was started over, and this game needs it. Start the homebrew menu over "
                                        "another game (the game itself, if you can) and run the port again"};
                u32 n = 0;
                for (int k = 0; k < 3; k++)
                    for (const char *c = parts[k]; *c && n + 1 < sizeof why; c++) why[n++] = *c;
                why[n] = 0;
                nx2_crash(why);
            } else if ((given & 0x1FF) == 2 && (given >> 9) >= 4000 && (given >> 9) < 5000)
                nx2_crash("the game's SDK ended the program: it read the game's files and found them damaged (a file system result of the \"data is "
                          "corrupted\" kind). Install the port again, the game's files with it, and see that the card has room for them");
            else if (refused_service[0] && never_stood(refused_service)) {
                // (a service of the kind the port can't stand in for was refused earlier: said with the end, as what may be behind it)
                // ("nvdrv": a game of the older kind, which draws as a Switch game does. Its own words, since it is the commonest.)
                const int older = refused_service[0] == 'n' && refused_service[1] == 'v' && refused_service[2] == 'd' && refused_service[3] == 'r' &&
                                  refused_service[4] == 'v' && !refused_service[5];
                const char *parts[3] = {"the game's SDK ended the program itself (an abort). Before it, the console refused the service \"", refused_service,
                                        older ? "\" to the game the homebrew menu was started over. This game is of the older kind: its program draws "
                                                "through that service, as a Switch game does, and nothing in a port can give it. It runs only when the "
                                                "homebrew menu is started over a game of that same kind: the surest is this same game (hold R as it starts)"
                                              : "\" to the game the homebrew menu was started over, and the port can't stand in for that one (graphics, "
                                                "display, controllers, files): if this game needs it, start the homebrew menu over another game, one of the "
                                                "same kind"};
                u32 n = 0;
                for (int k = 0; k < 3; k++)
                    for (const char *c = parts[k]; *c && n + 1 < sizeof why; c++) why[n++] = *c;
                why[n] = 0;
                nx2_crash(why);
            } else {
                // (a game that ends itself with memory left that it wasn't told of may have ended for lack of it: an allocator of
                // its own, sized by what it was told, that ran out; two reports, 2026-11-25. Said with the end, as a thing to try.)
                u64 total = 0, used = 0;
                svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0), svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
                if (heap_max && heap_max < (8992ull << 20) && total > used + (256ull << 20))
                    nx2_crash("the game's SDK ended the program itself (an abort: the lines before \"Break\" at the log's end say what it had just asked "
                              "for). The console still had memory the game wasn't told of: if the game ended for lack of memory, a larger figure "
                              "may let it run (Advanced options, memory: 8992)");
                else
                    nx2_crash("the game's SDK ended the program itself (an abort: the lines before \"Break\" at the log's end say what it had just asked for)");
            }
        }
        nx2_exit();
    }
    case 0x27: {  // OutputDebugString(text, size)
        char text[200];
        const u64 len = r[1] < sizeof text - 1 ? r[1] : sizeof text - 1;
        for (u64 k = 0; k < len; k++) text[k] = ((const char *)r[0])[k];
        text[len] = 0;
        nx2_log("[game] %s%s", text, len && text[len - 1] == '\n' ? "" : "\n");
        r[0] = 0;
        return 1;
    }
    default: return 0;
    }
}
