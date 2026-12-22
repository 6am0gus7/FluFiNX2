// SPDX-License-Identifier: GPL-2.0-or-later

#include "compat_extract.h"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <sys/stat.h>
#include <thread>

#include <switch.h>

extern "C" {
#include "compat_core.h"

void sha_begin(Sha* s) {
    sha256ContextCreate(reinterpret_cast<Sha256Context*>(s->opaque));
}
void sha_add(Sha* s, const void* p, size_t n) {
    sha256ContextUpdate(reinterpret_cast<Sha256Context*>(s->opaque), p, n);
}
void sha_end(Sha* s, u8 out[32]) {
    sha256ContextGetHash(reinterpret_cast<Sha256Context*>(s->opaque), out);
}
}
static_assert(sizeof(Sha256Context) <= sizeof(Sha::opaque));

namespace CompatExtract {
namespace {
constexpr const char* kFolder = "sdmc:/nx2-flow/compat";
constexpr int kLevel = 9;
Module g_modules[COMPAT_MODULES];
std::thread g_thread;
std::mutex g_mutex;
State g_state;
std::atomic<int> g_percent;

void Told(void* arg, int permille) {
    const int k = *static_cast<const int*>(arg); // (the third is nearly all of it)
    g_percent = k < 2 ? k : 2 + permille * 97 / 1000;
}

void Run() {
    char why[300] = "";
    bool ok = true;
    mkdir("sdmc:/nx2-flow", 0777);
    mkdir(kFolder, 0777);
    for (int k = 0; k < COMPAT_MODULES && ok; ++k) {
        char path[96];
        std::snprintf(path, sizeof path, "%s/compat%d.nso.zst", kFolder, k);
        ok = compat_write(&g_modules[k], path, kLevel, Told, &k, why, sizeof why) == 0;
    }
    if (ok) { // (which game they came from, and their build ids)
        u64 program = 0;
        svcGetInfo(&program, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
        if (std::FILE* f = std::fopen("sdmc:/nx2-flow/compat/info.txt", "w")) {
            std::fprintf(f, "extracted by nx2-flow over %016lx\n", program);
            for (int k = 0; k < COMPAT_MODULES; ++k) {
                std::fprintf(f, "compat%d %s, build id ", k, compat_names[k]);
                for (const u8 b : g_modules[k].build_id) {
                    std::fprintf(f, "%02x", b);
                }
                std::fputc('\n', f);
            }
            std::fclose(f);
        }
    }
    std::lock_guard lock{g_mutex};
    g_state.running = false;
    g_state.finished = true;
    g_state.error = ok ? std::string{} : std::string{why};
}
} // namespace

bool Start(std::string& error) {
    if (Look().running) {
        return true;
    }
    Clear();
    // (this process's own code, piece by piece, as the kernel's map has it: only read)
    static Piece pieces[256];
    u32 count = 0;
    u64 at = 0;
    for (int rounds = 0; rounds < 100000; ++rounds) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at))) {
            break;
        }
        const u32 type = mi.type & 0xFF;
        if ((type == MemType_CodeStatic || type == MemType_CodeMutable) && count < 256) {
            pieces[count++] = Piece{reinterpret_cast<const u8*>(mi.addr), mi.addr, mi.size, mi.perm & 7u, type};
        }
        const u64 next = mi.addr + mi.size;
        if (next <= at) {
            break;
        }
        at = next;
    }
    char why[200] = "";
    const int found = compat_find(pieces, count, g_modules, why, sizeof why);
    if (found != COMPAT_MODULES) {
        error = found == 0 ? "they aren't in this game's memory" : "only some of them are in this game's memory";
        if (why[0]) {
            error += std::string{" ("} + why + ")";
        }
        return false;
    }
    for (const Module& m : g_modules) {
        if (m.relocated) {
            error = "this game has used them already. Close it (HOME, X) and start it again holding R";
            return false;
        }
    }
    g_percent = 0;
    g_state = {};
    g_state.running = true;
    g_thread = std::thread{Run};
    return true;
}

State Look() {
    std::lock_guard lock{g_mutex};
    State s = g_state;
    s.percent = g_percent;
    return s;
}

void Clear() {
    if (g_thread.joinable()) {
        g_thread.join();
    }
    g_state = {};
}
} // namespace CompatExtract
