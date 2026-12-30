#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify pinned nx2-flow v0.8.0 Switch 1 Direct sources and generate reviewed adaptations in build/flow-sw1/."""
from pathlib import Path
import hashlib
import json
import shutil

ROOT = Path(__file__).resolve().parents[1]

REMOTE_STUB = """\
// SPDX-License-Identifier: MIT
// Local-only stub for N Launcher Switch 1 Direct: all game I/O stays on sdmc:/ via local files or split folders.
#include "remote.h"
#include <stddef.h>

int nx2_remote_named(const char *path) { (void)path; return 0; }
void nx2_remote_setup(const char *pc_host, u32 usb_urb, u32 usb_urbs, const char *card_home) {
    (void)pc_host; (void)usb_urb; (void)usb_urbs; (void)card_home;
}
const char *nx2_remote_card_home(void) { return ""; }
int nx2_remote_start(const char *path) { (void)path; return -1; }
void nx2_remote_stop(void) {}
int nx2_remote_net(void) { return 0; }
int nx2_remote_open(const char *path, u64 *size) { (void)path; (void)size; return -1; }
u32 nx2_remote_read(int file, u64 at, void *to, u64 size) { (void)file; (void)at; (void)to; (void)size; return 0x2EE202u; }
int nx2_remote_list(const char *path, void (*each)(const char *name, int is_dir, u64 size, void *context), void *context) {
    (void)path; (void)each; (void)context; return -1;
}
"""


def _patch(path: Path, before: str, after: str) -> None:
    text = path.read_text(encoding="utf-8")
    count = text.count(before)
    if count != 1:
        raise RuntimeError(f"Patch anchor count={count} in {path.name}: {before[:80]!r}")
    path.write_text(text.replace(before, after), encoding="utf-8", newline="\n")


def prepare() -> Path:
    pin = json.loads((ROOT / "config/flow-sw1.json").read_text(encoding="utf-8"))
    source = ROOT / "third_party/nx2-flow-sw1"
    out = ROOT / "build/flow-sw1"
    for rel, expected in pin["files"].items():
        p = source / rel
        if not p.is_file():
            raise RuntimeError(f"Missing pinned Switch 1 runtime source: {rel}")
        if hashlib.sha256(p.read_bytes()).hexdigest() != expected:
            raise RuntimeError(f"Pinned Switch 1 runtime source changed: {rel}")
        target = out / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(p, target)

    rt = out / "loader/runtime"
    # Replace remote.c with local-only stub (no USB/FatFs/socket server dependency).
    (rt / "remote.c").write_text(REMOTE_STUB, encoding="utf-8", newline="\n")

    # 1. nx2.h: N Launcher brand/paths + CLI override hooks.
    _patch(
        rt / "nx2.h",
        '#define NX2_TOOL "nx2-flow"',
        '#define NX2_TOOL "switch/flufinx2"\n'
        "extern const char *nl_sw1_keys_arg;\n"
        "extern const char *nl_sw1_update_arg;\n"
        "extern const char *nl_sw1_compat_dir;\n"
        "extern const char *nl_sw1_lang_arg;\n"
        "extern int nl_sw1_dlc_off;\n"
        "extern int nl_sw1_updates_off;",
    )

    # 2. main.c: parse N Launcher CLI arguments and update branding/next.txt path.
    _patch(
        rt / "main.c",
        "    const char *menu = NULL, *by = NULL;",
        "    const char *menu = NULL, *by = NULL;",
    )
    _patch(
        rt / "main.c",
        "int main(int argc, char **argv) {",
        "const char *nl_sw1_keys_arg;\n"
        "const char *nl_sw1_update_arg;\n"
        "const char *nl_sw1_compat_dir;\n"
        "const char *nl_sw1_lang_arg;\n"
        "const char *nl_sw1_mode_arg;\n"
        "int nl_sw1_dlc_off;\n"
        "int nl_sw1_updates_off;\n\n"
        "int main(int argc, char **argv) {",
    )
    _patch(
        rt / "main.c",
        '        if (!strncmp(argv[k], "usb_urbs=", 9)) usb_urbs = (u32)strtoul(argv[k] + 9, NULL, 0);',
        '        if (!strncmp(argv[k], "usb_urbs=", 9)) usb_urbs = (u32)strtoul(argv[k] + 9, NULL, 0);\n'
        '        if (!strncmp(argv[k], "keys=", 5)) nl_sw1_keys_arg = argv[k] + 5;\n'
        '        if (!strncmp(argv[k], "update=", 7)) nl_sw1_update_arg = argv[k] + 7;\n'
        '        if (!strncmp(argv[k], "compat=", 7)) nl_sw1_compat_dir = argv[k] + 7;\n'
        '        if (!strncmp(argv[k], "lang=", 5)) nl_sw1_lang_arg = argv[k] + 5;\n'
        '        if (!strncmp(argv[k], "mode=", 5)) nl_sw1_mode_arg = argv[k] + 5;\n'
        '        if (!strcmp(argv[k], "dlc=off") || !strcmp(argv[k], "dlc=0")) nl_sw1_dlc_off = 1;\n'
        '        if (!strcmp(argv[k], "updates=off")) nl_sw1_updates_off = 1;',
    )
    _patch(
        rt / "main.c",
        'FILE *next = fopen("sdmc:/nx2-flow/next.txt", "r");',
        'FILE *next = fopen("sdmc:/switch/flufinx2/next.txt", "r");',
    )
    _patch(
        rt / "main.c",
        'nx2_log("[nx2] nx2-flow game loader %s, started by %s\\n"',
        'nx2_log("[nx2] FluFiNX2 SW1 Direct %s, started by %s\\n"',
    )
    _patch(
        rt / "main.c",
        "no NUP file was named: this program is started by nx2-flow's menu",
        "no game file was named: this program is started by FluFiNX2",
    )

    # 3. log.c: ensure sdmc:/switch exists before sdmc:/switch/n-launcher.
    _patch(
        rt / "log.c",
        '    mkdir("sdmc:/" NX2_TOOL, 0777);',
        '    mkdir("sdmc:/switch", 0777);\n    mkdir("sdmc:/" NX2_TOOL, 0777);',
    )

    # 4. rom.c: use /switch/n-launcher/none and disable cross-title fallback to unrelated folders.
    _patch(rt / "rom.c", '#define NX2_HOME "/nx2-flow/none"', '#define NX2_HOME "/switch/flufinx2/none"')

    # 5. nsp.c: support split folders (00, 01, ...) for sibling updates/DLCs, explicit update/DLC args, and path bounds.
    _patch(
        rt / "nsp.c",
        '    if (count < 1) count = 1, snprintf(found[0].path, sizeof found[0].path, "%s", path);',
        "    f->nparts = 0, f->size = 0;\n"
        "    if (count < 1) {\n"
        "        if (strlen(path) >= sizeof found[0].path) return -1;\n"
        "        count = 1;\n"
        "        strcpy(found[0].path, path);\n"
        "    }",
    )
    _patch(
        rt / "nsp.c",
        "static void beside_one(const char *name, int dir, void *ctx) {\n"
        "    (void)ctx;\n"
        "    if (dir || beside.n == BESIDE_MAX || strlen(name) >= sizeof *beside.names || !named_nsp(name)) return;",
        "static void beside_one(const char *name, int dir, void *ctx) {\n"
        "    (void)ctx;\n"
        "    (void)dir;  // Allow split NSP/XCI folders (00, 01, ...) with equal priority to single files.\n"
        "    if (beside.n == BESIDE_MAX || strlen(name) >= sizeof *beside.names || !named_nsp(name)) return;",
    )
    _patch(
        rt / "nsp.c",
        '    snprintf(beside.dir, sizeof beside.dir, "%s", game_path);\n'
        "    char *slash = strrchr(beside.dir, '/');\n"
        "    if (!beside.names) beside.names = malloc(BESIDE_MAX * sizeof *beside.names);\n"
        "    if (!slash || !beside.names) return;\n"
        "    *slash = 0;",
        "    const char *slash = strrchr(game_path, '/');\n"
        "    if (!slash || (size_t)(slash - game_path) >= sizeof beside.dir) return;\n"
        "    memcpy(beside.dir, game_path, (size_t)(slash - game_path));\n"
        "    beside.dir[slash - game_path] = 0;\n"
        "    if (!beside.names) beside.names = malloc(BESIDE_MAX * sizeof *beside.names);\n"
        "    if (!beside.names) return;",
    )
    _patch(
        rt / "nsp.c",
        "    beside_listed(path);\n"
        "    if (!find_update(title, upath, sizeof upath, &u)) {\n"
        "        if (file_open(&files[1], upath) || nsp_open(&files[1], &update, (title & ~0xFFFull) | 0x800) || nsp_sections(&update) || !update.has_romfs ||\n"
        "            !update.romfs.patch) {\n"
        '            nx2_log("[nsp] the update %s couldn\'t be read: the game is opened without it\\n", upath);\n'
        "        } else {\n"
        "            nfiles_open = 2, with_update = 1;\n"
        '            nx2_log("[nsp] its update: %s, version %u\\n", upath, (u64)update.version);\n'
        "        }\n"
        "    }\n"
        "    find_addons(title);",
        "#ifndef NX2_NSP_PC\n"
        "    extern const char *nl_sw1_update_arg;\n"
        "    extern int nl_sw1_updates_off, nl_sw1_dlc_off;\n"
        "#else\n"
        "    const char *nl_sw1_update_arg = NULL;\n"
        "    int nl_sw1_updates_off = 0, nl_sw1_dlc_off = 0;\n"
        "#endif\n"
        "    beside_listed(path);\n"
        "    if (!nl_sw1_updates_off) {\n"
        "        int have_upath = 0;\n"
        "        if (nl_sw1_update_arg && nl_sw1_update_arg[0]) {\n"
        "            if (strlen(nl_sw1_update_arg) < sizeof upath) {\n"
        "                strcpy(upath, nl_sw1_update_arg);\n"
        "                have_upath = 1;\n"
        "            }\n"
        "        } else if (!find_update(title, upath, sizeof upath, &u)) {\n"
        "            have_upath = 1;\n"
        "        }\n"
        "        if (have_upath) {\n"
        "            if (file_open(&files[1], upath) || nsp_open(&files[1], &update, (title & ~0xFFFull) | 0x800) || nsp_sections(&update) || !update.has_romfs ||\n"
        "                !update.romfs.patch) {\n"
        '                nx2_log("[nsp] the update %s couldn\'t be read: the game is opened without it\\n", upath);\n'
        "            } else {\n"
        "                nfiles_open = 2, with_update = 1;\n"
        '                nx2_log("[nsp] its update: %s, version %u\\n", upath, (u64)update.version);\n'
        "            }\n"
        "        }\n"
        "    }\n"
        "    if (!nl_sw1_dlc_off) find_addons(title);",
    )

    # 6. game.c: paths, prod.keys fallback, raw NSO + .nso.zst compat loading, N Launcher mods_enabled, dlc=0, lang= arg.
    _patch(
        rt / "game.c",
        'static char home[40] = "/nx2-flow/unknown";',
        'static char home[64] = "/switch/flufinx2/unknown";',
    )
    _patch(
        rt / "game.c",
        '        if (nx2_nsp_build(path, "sdmc:/switch/prod.keys", &nup.toc, &nup.toc_size, &nup.npackages, &nup.size)) return -1;',
        "        const char *kpath = nl_sw1_keys_arg;\n"
        "        if (!kpath || !kpath[0]) {\n"
        '            FILE *kf = fopen("sdmc:/switch/prod.keys", "rb");\n'
        '            if (kf) fclose(kf), kpath = "sdmc:/switch/prod.keys";\n'
        '            else if ((kf = fopen("sdmc:/switch/flufinx2/prod.keys", "rb"))) fclose(kf), kpath = "sdmc:/switch/flufinx2/prod.keys";\n'
        '            else kpath = "sdmc:/switch/n-launcher/prod.keys";\n'
        "        }\n"
        "        if (nx2_nsp_build(path, kpath, &nup.toc, &nup.toc_size, &nup.npackages, &nup.size)) return -1;",
    )
    # Alternative 1: accept both raw NSO0 (.nso) and Zstandard-compressed (.nso.zst) compat modules.
    _patch(
        rt / "game.c",
        "    const unsigned long long size = got ? ZSTD_getFrameContentSize(packed, (size_t)packed_size) : ZSTD_CONTENTSIZE_ERROR;\n"
        "    u8 *nso = size >= 0x100 && size <= (512ull << 20) ? nx2_big_alloc(size, 0) : NULL;\n"
        "    const int read = nso && ZSTD_decompress(nso, size, packed, (size_t)packed_size) == size ? 0 : -1;\n"
        "    nx2_big_free(packed);\n"
        '    if (read || memcmp(nso, "NSO0", 4)) {\n'
        '        nx2_log("[game] %s: %s isn\'t a module\'s file kept as Zstandard (%u KB)\\n", name, path, (u64)packed_size >> 10);\n'
        "        nx2_big_free(nso);\n"
        "        return -1;\n"
        "    }\n"
        "    return module_load_nso(k, name, nso, size, patches_dir);",
        '    if (got && packed_size >= 0x100 && (u64)packed_size <= (512ull << 20) && !memcmp(packed, "NSO0", 4)) {\n'
        "        return module_load_nso(k, name, packed, (u64)packed_size, patches_dir);\n"
        "    }\n"
        "    const unsigned long long size = got ? ZSTD_getFrameContentSize(packed, (size_t)packed_size) : ZSTD_CONTENTSIZE_ERROR;\n"
        "    u8 *nso = size >= 0x100 && size <= (512ull << 20) ? nx2_big_alloc(size, 0) : NULL;\n"
        "    const int read = nso && ZSTD_decompress(nso, size, packed, (size_t)packed_size) == size ? 0 : -1;\n"
        "    nx2_big_free(packed);\n"
        '    if (read || memcmp(nso, "NSO0", 4)) {\n'
        '        nx2_log("[game] %s: %s isn\'t a valid NSO or Zstandard NSO (%u KB)\\n", name, path, (u64)packed_size >> 10);\n'
        "        nx2_big_free(nso);\n"
        "        return -1;\n"
        "    }\n"
        "    return module_load_nso(k, name, nso, size, patches_dir);",
    )
    # Apply exefs/*.ips / *.ips32 from N Launcher's mods_enabled list.
    _patch(
        rt / "game.c",
        "static int module_load_nso(unsigned k, const char *name, u8 *nso, u64 nso_size, const char *patches_dir) {",
        "static char nl_mod_patch_dirs[16][256];\n"
        "static unsigned nl_mod_patch_count;\n"
        "static int module_load_nso(unsigned k, const char *name, u8 *nso, u64 nso_size, const char *patches_dir) {",
    )
    _patch(
        rt / "game.c",
        "    if (patches_dir && bid_hex[0]) {\n"
        "        nx2_patches_module(build_id);\n"
        "        const Nx2IpsSegment segs[3] = {\n"
        "            {mem[0], size[0]},\n"
        "            {mem[1], size[1]},\n"
        "            {mem[2], size[2]},\n"
        "        };\n"
        "        const IpsLogCtx ctx = {name, bid_hex};\n"
        "        nx2_ips_apply_dir(patches_dir, build_id, img, image_size, segs, 3, ips_log_cb, (void *)&ctx);\n"
        "    }",
        "    if ((patches_dir || nl_mod_patch_count) && bid_hex[0]) {\n"
        "        nx2_patches_module(build_id);\n"
        "        const Nx2IpsSegment segs[3] = {\n"
        "            {mem[0], size[0]},\n"
        "            {mem[1], size[1]},\n"
        "            {mem[2], size[2]},\n"
        "        };\n"
        "        const IpsLogCtx ctx = {name, bid_hex};\n"
        "        if (patches_dir) nx2_ips_apply_dir(patches_dir, build_id, img, image_size, segs, 3, ips_log_cb, (void *)&ctx);\n"
        "        for (unsigned mp = 0; mp < nl_mod_patch_count; mp++)\n"
        "            nx2_ips_apply_dir(nl_mod_patch_dirs[mp], build_id, img, image_size, segs, 3, ips_log_cb, (void *)&ctx);\n"
        "    }",
    )
    _patch(
        rt / "game.c",
        '    strcpy(home, "/nx2-flow/"), strcat(home, nx2_game_id);\n'
        '    mkdir("sdmc:/nx2-flow", 0777);',
        '    strcpy(home, "/switch/flufinx2/"), strcat(home, nx2_game_id);\n'
        '    mkdir("sdmc:/switch", 0777);\n'
        '    mkdir("sdmc:/switch/flufinx2", 0777);',
    )
    _patch(
        rt / "game.c",
        '                "LayeredFS, in place of a title, from nx2-flow\'s menu\\n", (u64)(bits32 & 0xFF));',
        '                "LayeredFS from FluFiNX2\\n", (u64)(bits32 & 0xFF));',
    )
    _patch(
        rt / "game.c",
        '    char patches_dir[96] = "";\n'
        "    {\n"
        "        char candidate[96];\n"
        "        struct stat st;\n"
        '        snprintf(candidate, sizeof candidate, "sdmc:%s/exefs_patches", home);\n'
        "        if (!stat(candidate, &st) && S_ISDIR(st.st_mode)) strcpy(patches_dir, candidate);\n"
        "    }",
        '    char patches_dir[128] = "";\n'
        "    {\n"
        "        char candidate[128];\n"
        "        struct stat st;\n"
        '        snprintf(candidate, sizeof candidate, "sdmc:%s/exefs_patches", home);\n'
        "        if (!stat(candidate, &st) && S_ISDIR(st.st_mode)) strcpy(patches_dir, candidate);\n"
        "    }\n"
        "    nl_mod_patch_count = 0;\n"
        "    {\n"
        "        char mflag[8], msel[512];\n"
        '        setting("mods", mflag, sizeof mflag);\n'
        '        setting("mods_enabled", msel, sizeof msel);\n'
        '        if (strcmp(mflag, "0") && strcmp(mflag, "off") && strcmp(msel, "NONE") && msel[0]) {\n'
        "            const char *p = msel;\n"
        "            while (*p && nl_mod_patch_count < 16) {\n"
        "                const char *bar = strchr(p, '|');\n"
        "                size_t len = bar ? (size_t)(bar - p) : strlen(p);\n"
        "                if (len > 0 && len < 160) {\n"
        "                    char mname[160], exdir[256];\n"
        "                    memcpy(mname, p, len), mname[len] = 0;\n"
        '                    if (!strcmp(mname, ".")) snprintf(exdir, sizeof exdir, "sdmc:%s/mods/exefs", home);\n'
        '                    else snprintf(exdir, sizeof exdir, "sdmc:%s/mods/%s/exefs", home, mname);\n'
        "                    struct stat st;\n"
        "                    if (!stat(exdir, &st) && S_ISDIR(st.st_mode)) strcpy(nl_mod_patch_dirs[nl_mod_patch_count++], exdir);\n"
        "                }\n"
        "                p += len + (bar ? 1 : 0);\n"
        "            }\n"
        "        }\n"
        "    }",
    )
    # Compat module lookup across N Launcher's compat dir (raw .nso first, then .nso.zst) and existing fallback folders.
    _patch(
        rt / "game.c",
        '        static const char *const compat[] = {"compat0", "compat1", "compat2"};\n'
        "        for (u32 j = 0; j < 3; j++) {\n"
        "            char path[96];\n"
        '            snprintf(path, sizeof path, "sdmc:/nx2-flow/compat/%s.nso.zst", compat[j]);\n'
        "            if (nx2_module_count >= MODULES || module_load_card(nx2_module_count, compat[j], path, NULL)) return -1;\n"
        "            nx2_module_count++;\n"
        "        }",
        '        static const char *const compat[] = {"compat0", "compat1", "compat2"};\n'
        '        const char *roots[5] = {nl_sw1_compat_dir, "sdmc:/switch/flufinx2/compat", "sdmc:/switch/n-launcher/compat", "sdmc:/nx2-flow/compat", "sdmc:/switch/nx2-brerun/compat"};\n'
        "        const char *chosen_root = NULL;\n"
        "        for (u32 r = 0; r < 5 && !chosen_root; r++) {\n"
        "            if (!roots[r] || !roots[r][0]) continue;\n"
        "            int ok = 1;\n"
        "            for (u32 j = 0; j < 3 && ok; j++) {\n"
        "                char p1[192], p2[192];\n"
        "                struct stat st;\n"
        '                snprintf(p1, sizeof p1, "%s/%s.nso", roots[r], compat[j]);\n'
        '                snprintf(p2, sizeof p2, "%s/%s.nso.zst", roots[r], compat[j]);\n'
        "                if ((stat(p1, &st) || !S_ISREG(st.st_mode)) && (stat(p2, &st) || !S_ISREG(st.st_mode))) ok = 0;\n"
        "            }\n"
        "            if (ok) chosen_root = roots[r];\n"
        "        }\n"
        "        if (!chosen_root) {\n"
        '            nx2_log("[game] Switch 1 compat modules (compat0..2) not found in sdmc:/switch/flufinx2/compat\\n");\n'
        "            return -1;\n"
        "        }\n"
        '        nx2_log("[game] loading Switch 1 compat modules from %s\\n", chosen_root);\n'
        "        for (u32 j = 0; j < 3; j++) {\n"
        "            char path[192];\n"
        "            struct stat st;\n"
        '            snprintf(path, sizeof path, "%s/%s.nso", chosen_root, compat[j]);\n'
        "            if (stat(path, &st) || !S_ISREG(st.st_mode))\n"
        '                snprintf(path, sizeof path, "%s/%s.nso.zst", chosen_root, compat[j]);\n'
        "            if (nx2_module_count >= MODULES || module_load_card(nx2_module_count, compat[j], path, NULL)) return -1;\n"
        "            nx2_module_count++;\n"
        "        }",
    )
    _patch(
        rt / "game.c",
        'FILE *m = fopen("sdmc:/nx2-flow/menu.cfg", "r");',
        'FILE *m = fopen("sdmc:/switch/flufinx2/menu.cfg", "r");',
    )
    # RomFS mods: honor N Launcher's mods_enabled=<name1>|<name2> (with romfs/ or flat fallback) and mods=0/off.
    _patch(
        rt / "game.c",
        '        setting("modson", several, sizeof several);\n'
        '        setting("mods", said, sizeof said);\n'
        '        const int mods_off = !strcmp(said, "off");',
        "        static char nl_mods_sel[512];\n"
        '        setting("mods_enabled", nl_mods_sel, sizeof nl_mods_sel);\n'
        '        setting("modson", several, sizeof several);\n'
        '        setting("mods", said, sizeof said);\n'
        '        const int mods_off = !strcmp(said, "off") || !strcmp(said, "0") || !strcmp(nl_mods_sel, "NONE");',
    )
    _patch(
        rt / "game.c",
        "        for (char *next = several, *name = modset; !mods_off && name;) {",
        "        if (!mods_off && nl_mods_sel[0]) {\n"
        '            FsFileSystem *const sd = fsdevGetDeviceFileSystem("sdmc");\n'
        "            const char *p = nl_mods_sel;\n"
        "            while (*p) {\n"
        "                const char *bar = strchr(p, '|');\n"
        "                size_t len = bar ? (size_t)(bar - p) : strlen(p);\n"
        "                if (len > 0 && len < 160) {\n"
        "                    char mname[160];\n"
        "                    memcpy(mname, p, len), mname[len] = 0;\n"
        '                    if (!strcmp(mname, ".")) snprintf(folder, sizeof folder, "%s/mods/romfs", home);\n'
        '                    else snprintf(folder, sizeof folder, "%s/mods/%s/romfs", home, mname);\n'
        "                    const u32 r0 = roms[0].replaced, a0 = roms[0].added;\n"
        "                    if (lay_card(&roms[0], sd, folder, 0, 0)) {\n"
        '                        if (!strcmp(mname, ".")) snprintf(folder, sizeof folder, "%s/mods", home);\n'
        '                        else snprintf(folder, sizeof folder, "%s/mods/%s", home, mname);\n'
        "                        if (!lay_card(&roms[0], sd, folder, 0, 0))\n"
        '                            nx2_log("[mods] sdmc:%s: %u files laid over, %u added\\n", folder, (u64)(roms[0].replaced - r0), (u64)(roms[0].added - a0));\n'
        "                    } else {\n"
        '                        nx2_log("[mods] sdmc:%s: %u files laid over, %u added\\n", folder, (u64)(roms[0].replaced - r0), (u64)(roms[0].added - a0));\n'
        "                    }\n"
        "                }\n"
        "                p += len + (bar ? 1 : 0);\n"
        "            }\n"
        "        }\n"
        "        for (char *next = several, *name = modset; !mods_off && !nl_mods_sel[0] && name;) {",
    )
    # DLC off: accept dlc=0, dlc=off, or CLI dlc=off.
    _patch(
        rt / "game.c",
        '        if (aoc_pkg_count && !strcmp(dlc, "off")) {',
        '        if (aoc_pkg_count && (nl_sw1_dlc_off || !strcmp(dlc, "off") || !strcmp(dlc, "0"))) {',
    )
    # Display mode override: per-game game.cfg mode= prevails over global menu.cfg sw1_console_mode= / CLI mode=.
    _patch(
        rt / "game.c",
        '            extern int nx2_mode_forced, nx2_vrr;\n'
        '            setting("mode", rate, sizeof rate);\n'
        '            nx2_mode_forced = !strcmp(rate, "docked") ? 2 : !strcmp(rate, "handheld") ? 1 : 0;\n'
        '            if (nx2_mode_forced) nx2_log("[overlay] game.cfg says mode=%s\\n", rate);',
        '            extern int nx2_mode_forced, nx2_vrr;\n'
        '            extern const char *nl_sw1_mode_arg;\n'
        '            setting("mode", rate, sizeof rate);\n'
        '            if (rate[0]) {\n'
        '                if (!strcmp(rate, "docked")) nx2_mode_forced = 2;\n'
        '                else if (!strcmp(rate, "handheld")) nx2_mode_forced = 1;\n'
        '                else nx2_mode_forced = 0;\n'
        '                nx2_log("[overlay] game.cfg says mode=%s\\n", rate);\n'
        '            } else {\n'
        '                if (nl_sw1_mode_arg && nl_sw1_mode_arg[0]) snprintf(rate, sizeof rate, "%s", nl_sw1_mode_arg);\n'
        '                else setting_in("sdmc:/switch/flufinx2/menu.cfg", "sw1_console_mode", rate, sizeof rate);\n'
        '                nx2_mode_forced = !strcmp(rate, "docked") ? 2 : !strcmp(rate, "handheld") ? 1 : 0;\n'
        '                if (nx2_mode_forced) nx2_log("[overlay] global setting says mode=%s\\n", rate);\n'
        '            }',
    )
    # Language override: CLI lang= first, then game.cfg language=, then menu.cfg game_language=.
    _patch(
        rt / "game.c",
        '        const char *from = "game.cfg";\n'
        '        setting("language", lang, sizeof lang);\n'
        "        if (!lang[0]) {\n"
        '            setting_in("sdmc:/nx2-flow/menu.cfg", "language", lang, sizeof lang);\n'
        '            from = "menu.cfg";\n'
        "        }",
        '        const char *from = "game.cfg";\n'
        "        lang[0] = 0;\n"
        "        if (nl_sw1_lang_arg && nl_sw1_lang_arg[0]) {\n"
        '            snprintf(lang, sizeof lang, "%s", nl_sw1_lang_arg);\n'
        '            from = "launch arg";\n'
        "        } else {\n"
        '            setting("language", lang, sizeof lang);\n'
        "            if (!lang[0]) {\n"
        '                setting_in("sdmc:/switch/flufinx2/menu.cfg", "game_language", lang, sizeof lang);\n'
        '                from = "menu.cfg";\n'
        "            }\n"
        "        }",
    )

    # 7. nvnwatch.c: N Launcher SW1 watermark.
    _patch(
        rt / "nvnwatch.c",
        '    const float tw = text_w("nx2-flow loader", 22);\n'
        '    text(c, W - 64 - tw, 36, 22, "nx2-flow loader", C_DIM, C_BACK);',
        '    const float tw = text_w("FluFiNX2 SW1", 22);\n'
        '    text(c, W - 64 - tw, 36, 22, "FluFiNX2 SW1", C_DIM, C_BACK);',
    )

    # 8. menu/source/compat_core.{h,c}: expose NSO header builder and allow decoder-only Zstd build (Alternative 1).
    compat_h = out / "menu/source/compat_core.h"
    _patch(
        compat_h,
        "int compat_look(const char *path, u8 build_id[32], u64 *nso_size);",
        "void compat_header(const Module *m, u8 h[0x100]);\n"
        "int compat_look(const char *path, u8 build_id[32], u64 *nso_size);",
    )
    compat_c = out / "menu/source/compat_core.c"
    _patch(
        compat_c,
        "static void header(const Module *m, u8 h[0x100]) {",
        "void compat_header(const Module *m, u8 h[0x100]) {",
    )
    _patch(
        compat_c,
        "    header(m, h);",
        "    compat_header(m, h);",
    )
    _patch(
        compat_c,
        "// The file read back through Zstandard's decoder: its NSO's size and SHA-256.",
        "#ifndef NL_COMPAT_NO_ZSTD_COMPRESS\n// The file read back through Zstandard's decoder: its NSO's size and SHA-256.",
    )
    _patch(
        compat_c,
        "int compat_look(const char *path, u8 build_id[32], u64 *nso_size) {",
        "#endif\n\nint compat_look(const char *path, u8 build_id[32], u64 *nso_size) {",
    )
    # Increase compat_look initial read buffer to 144 KiB so a full Zstd block fits before NSO0 header check.
    _patch(
        compat_c,
        "    u8 in[64 << 10];",
        "    u8 in[144 << 10];",
    )

    # Intercept IApplicationFunctions::CreateCacheStorage (command 27) on appletOE so dynamically loaded
    # NROs (e.g. EOSSDK) and overloads that bypass the static PLT hook in gl2.c create SD-backed cache
    # folders instead of failing with 0x2f6c02 against a donor without CacheStorage in its NACP.
    svc_c = out / "loader" / "runtime" / "svc.c"
    _patch(
        svc_c,
        '''    if (kind == 1 && applet_funcs && object == applet_funcs && cmd == 21 && nx2_game_language[0]) {
        u8 code[8] = {0};
        for (u32 k = 0; k < 7 && nx2_game_language[k]; k++) code[k] = (u8)nx2_game_language[k];
        nx2_log("[applet] the game asks its language (command 21): told \\"%s\\" (game.cfg)\\n", nx2_game_language);
        nx2_ipc_answer(m, 0, code, sizeof code, 0);
        return 1;
    }''',
        '''    if (kind == 1 && applet_funcs && object == applet_funcs && cmd == 21 && nx2_game_language[0]) {
        u8 code[8] = {0};
        for (u32 k = 0; k < 7 && nx2_game_language[k]; k++) code[k] = (u8)nx2_game_language[k];
        nx2_log("[applet] the game asks its language (command 21): told \\"%s\\" (game.cfg)\\n", nx2_game_language);
        nx2_ipc_answer(m, 0, code, sizeof code, 0);
        return 1;
    }
    if (kind == 1 && applet_funcs && object == applet_funcs && cmd == 27 && nx2_has_sd_save_fs()) {
        u16 index = 0;
        u64 raw_data = 0, raw_journal = 0;
        if (d + 56 <= m + 0x100) {
            index = (u16)d[32] | (u16)d[33] << 8;
            for (u32 k = 0; k < 8; k++) {
                raw_data |= (u64)d[40 + k] << (8 * k);
                raw_journal |= (u64)d[48 + k] << (8 * k);
            }
        }
        const s64 data_size = (s64)raw_data;
        const s64 journal_size = (s64)raw_journal;
        const u32 rc = nx2_create_cache_storage((s32)index, data_size, journal_size);
        u8 out[16] = {0};
        out[0] = 1;  // StorageTarget::Nand (required_size = 0)
        nx2_log("[applet] CreateCacheStorage(index=%u, size=%u KB, journal=%u KB): answered here (result %x)\\n",
                (u64)index, data_size > 0 ? (u64)data_size >> 10 : 0, journal_size > 0 ? (u64)journal_size >> 10 : 0, (u64)rc);
        nx2_ipc_answer(m, rc, out, sizeof out, 0);
        return 1;
    }''',
    )

    return out


if __name__ == "__main__":
    print(prepare())
