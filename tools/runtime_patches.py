# SPDX-License-Identifier: MIT
"""Reviewed runtime adaptations over config/flow.json (nx2-flow 0.2.6 / loader 0.1.7).

Upstream 0.2.6 already includes PR #44 priority-lock backoff (spinlock.h), HeapDef.byml
fixed-heaps detection, large NSO BSS allocation in nx2_big_at, IFileSystem cmd 16
(GetFileSystemAttribute), AOC (kind=2), SD-backed cache storage, cross-title read-only
save migration, bcat_offline, and preselected user capture.

This module applies only N Launcher's own reviewed integration points:
- Brand/paths (/switch/n-launcher/...)
- Shared split-NUP Input backend (nl_input_open / nl_input_size / nl_input_read)
- >64 MiB SD-backed RomFS cache (kind=3 via nl_cache_open / nl_cache_read)
- 1536 MiB initial loader room (returned to kernel after open) for >1 GiB static BSS titles
"""
def patch_runtime(out):
    def patch(file,before,after):
        p=out/'loader/runtime'/file;s=p.read_text(encoding='utf-8')
        if s.count(before)!=1:raise RuntimeError(f'Runtime patch no longer applies: {file}: {before[:70]}')
        p.write_text(s.replace(before,after),encoding='utf-8',newline='\n')
    patch('nx2.h','#define NX2_TOOL "nx2-flow"','#define NX2_TOOL "switch/flufinx2"\nextern u64 nl_game_lang;')
    patch('game.c','#include "nx2.h"','#include "nx2.h"\nint nl_input_open(const char*);\nu64 nl_input_size(void);\nu32 nl_input_read(u64,void*,u64);\nint nl_cache_open(const u8*,u64);\nu32 nl_cache_read(u32,u64,void*,u64);')
    p=out/'loader/runtime/game.c';s=p.read_text(encoding='utf-8')
    a=s.index('    return nx2_fs_read_parts',s.index('static u32 nup_read'));b=s.index('\n}\n',a)
    s=s[:a]+'    return nl_input_read(at,to,size);'+s[b:]
    a=s.index('    FsFileSystem *sd =',s.index('static int nup_open'));b=s.index('    u8 head[0x80];',a)
    s=s[:a]+'''    nup.sd = fsdevGetDeviceFileSystem("sdmc");
    if (nl_input_open(path)) {
        nx2_log("[nlauncher] NUP/split validation or native open failed\\n");
        return -1;
    }
    nup.size = nl_input_size();
    nup.nparts = 1;
'''+s[b:]
    # The optional single-file benchmark bypasses the shared reader; do not enable it in our loader.
    a=s.index('static void read_test(void)');b=s.index('// How far the loader',a)
    s=s[:a]+'static void read_test(void) {} // diagnostic benchmark omitted; all payload reads go through Input.\n\n'+s[b:]
    s=s.replace('"/nx2-flow/unknown"','"/switch/flufinx2/unknown"').replace('strcpy(home, "/nx2-flow/")','strcpy(home, "/switch/flufinx2/")').replace('mkdir("sdmc:/nx2-flow", 0777);','mkdir("sdmc:/switch/flufinx2", 0777);')
    # Cached main-RomFS files (>64 MiB compressed) become kind 3 and never pass through the whole-file RAM unpacker.
    before='    {  // (files kept packed: the thread that unpacks them as they are read, across the game and its add-ons)'
    if s.count(before)!=1:raise RuntimeError('Runtime patch no longer applies: game.c unpacker anchor')
    s=s.replace(before,'''    for (u32 k=0;k<roms[0].nfiles;k++) {
        Ent *e=&roms[0].files[k];
        if(e->kind!=1 || e->size<=(64ull<<20))continue;
        const u8 *sha=NULL;
        for(u64 f=0;f<nup.nfiles;f++)if(nup_file(f).at==e->at){sha=nup.files+0x50*f+32;break;}
        const int cached=sha?nl_cache_open(sha,e->size):-1;
        if(cached<0){nx2_log("[flufinx2] large-file cache missing/invalid; prepare this NUP in FluFiNX2 first\\n");return -1;}
        e->kind=3;e->at=(u64)cached;
    }
'''+before)
    read_anchor='                } else if (e->kind == 2) {'
    if s.count(read_anchor)!=1:raise RuntimeError('Runtime patch no longer applies: game.c kind==2 anchor')
    s=s.replace(read_anchor,'                } else if (e->kind == 3) {\n                    rc = nl_cache_read((u32)e->at,in-e->data,to,take);\n                } else if (e->kind == 2) {',1)
    p.write_text(s,encoding='utf-8',newline='\n')
    # Copy MIT lz4b.h (streaming 64 KiB block-compressed LZ4, NUP codec 2) into loader/runtime.
    from pathlib import Path as _Path
    _lz4b_src = _Path(__file__).resolve().parent.parent / 'include/nx2link/lz4b.h'
    (out / 'loader/runtime/lz4b.h').write_text(_lz4b_src.read_text(encoding='utf-8'), encoding='utf-8', newline='\n')
    patch('game.c', '#include "spinlock.h"', '#include "spinlock.h"\n#include "lz4b.h"')
    patch('game.c',
          'static u32 nup_read(u64 at, void *to, u64 size) {\n    return nl_input_read(at,to,size);\n}',
          'static u32 nup_read(u64 at, void *to, u64 size) {\n    return nl_input_read(at,to,size);\n}\nstatic Nx2Lz4bCache lz4b_cache;\nstatic u32 lz4b_nup_read(void *ctx, u64 at, void *to, u64 size) { (void)ctx; return nup_read(at, to, size); }')
    patch('game.c',
          '    } else if (nso && !f.codec) {\n        read = nup_read(f.at, nso, f.size) ? -1 : 0;',
          '    } else if (nso && f.codec == 2) {\n        u8 *scratch = nx2_big_alloc(NX2_LZ4B_MAX_BLOCK, 0);\n        if (scratch) read = nx2_lz4b_read_whole(lz4b_nup_read, NULL, f.at, f.kept, nso, f.size, scratch) ? -1 : 0;\n        nx2_big_free(scratch);\n    } else if (nso && !f.codec) {\n        read = nup_read(f.at, nso, f.size) ? -1 : 0;')
    patch('game.c',
          '            if (f.codec > 1) {\n                static u32 said;\n                if (said++ < 4) nx2_log("[game] a file of the NUP file is kept in a way this doesn\'t read (%u): left out\\n", (u64)f.codec);\n                continue;\n            }\n            if (file_put(r, to, f.name, f.name_len, f.codec, f.size, f.at, f.kept)) return -1;',
          '            if (f.codec > 2) {\n                static u32 said;\n                if (said++ < 4) nx2_log("[game] a file of the NUP file is kept in a way this doesn\'t read (%u): left out\\n", (u64)f.codec);\n                continue;\n            }\n            const u8 kind = f.codec == 2 ? 4 : f.codec;\n            if (file_put(r, to, f.name, f.name_len, kind, f.size, f.at, f.kept)) return -1;')
    patch('game.c',
          '                } else if (e->kind == 3) {\n                    rc = nl_cache_read((u32)e->at,in-e->data,to,take);\n                } else if (e->kind == 2) {',
          '                } else if (e->kind == 3) {\n                    rc = nl_cache_read((u32)e->at,in-e->data,to,take);\n                } else if (e->kind == 4) {\n                    rc = nx2_lz4b_read(&lz4b_cache, e->at, e->at2, e->size, in - e->data, to, take);\n                } else if (e->kind == 2) {')
    patch('game.c',
          '    if (!rc && e->kind == 0) rc = nup_read(e->at, out, e->size);\n    else if (!rc && e->kind == 2) rc = loose_read(e->at, 0, out, e->size);',
          '    if (!rc && e->kind == 0) rc = nup_read(e->at, out, e->size);\n    else if (!rc && e->kind == 2) rc = loose_read(e->at, 0, out, e->size);\n    else if (!rc && e->kind == 4) rc = nx2_lz4b_read(&lz4b_cache, e->at, e->at2, e->size, 0, out, e->size);')
    patch('game.c',
          '                    if (!base_title && !update_title) npdm_pid = nx2_npdm_program_id(raw, (size_t)f.size);\n                }\n                nx2_big_free(raw), nx2_big_free(packed);\n            }',
          '                    if (!base_title && !update_title) npdm_pid = nx2_npdm_program_id(raw, (size_t)f.size);\n                }\n                nx2_big_free(raw), nx2_big_free(packed);\n            } else if (f.codec == 2 && f.size >= sizeof head && f.size <= (1u << 20) && f.kept && f.kept <= (2u << 20)) {\n                u8 *scratch = nx2_big_alloc(NX2_LZ4B_MAX_BLOCK, 0), *raw = nx2_big_alloc(f.size, 0);\n                if (scratch && raw && !nx2_lz4b_read_whole(lz4b_nup_read, NULL, f.at, f.kept, raw, f.size, scratch)) {\n                    memcpy(head, raw, sizeof head), got_head = 1;\n                    if (!base_title && !update_title) npdm_pid = nx2_npdm_program_id(raw, (size_t)f.size);\n                }\n                nx2_big_free(raw), nx2_big_free(scratch);\n            }')
    patch('game.c',
          '        u32 packed = 0;\n        for (u32 i = 0; i < rom_count; i++)\n            for (u32 k = 0; k < roms[i].nfiles; k++) packed += roms[i].files[k].kind == 1;\n        for (int k = 0; k < UNPACKED; k++) unpacked[k].rom = 0, unpacked[k].file = NONE;\n        if (packed && R_SUCCEEDED(threadCreate(&unpacker, unpacker_main, NULL, NULL, 0x40000, 0x2C, -2)) && R_SUCCEEDED(threadStart(&unpacker))) unpacker_up = 1;\n        if (packed) nx2_log("[game] %u of them are kept packed in the NUP file: each is unpacked whole when it is first read%s\\n", (u64)packed,\n                            unpacker_up ? "" : " (the thread for it couldn\'t be started: they can\'t be read)");',
          '        u32 packed = 0, lz4b_files = 0;\n        for (u32 i = 0; i < rom_count; i++)\n            for (u32 k = 0; k < roms[i].nfiles; k++) {\n                if (roms[i].files[k].kind == 1) packed++;\n                else if (roms[i].files[k].kind == 4) lz4b_files++;\n            }\n        for (int k = 0; k < UNPACKED; k++) unpacked[k].rom = 0, unpacked[k].file = NONE;\n        if (packed && R_SUCCEEDED(threadCreate(&unpacker, unpacker_main, NULL, NULL, 0x40000, 0x2C, -2)) && R_SUCCEEDED(threadStart(&unpacker))) unpacker_up = 1;\n        if (packed) nx2_log("[game] %u of them are kept packed in the NUP file: each is unpacked whole when it is first read%s\\n", (u64)packed,\n                            unpacker_up ? "" : " (the thread for it couldn\'t be started: they can\'t be read)");\n        if (lz4b_files) {\n            const u64 pool_sz = nx2_lz4b_pool_size();\n            u8 *pool = nx2_big_alloc(pool_sz, 1);\n            if (!pool) {\n                nx2_log("[game] %u LZ4B block-compressed files in NUP, but no memory for %u KB streaming cache\\n", (u64)lz4b_files, pool_sz >> 10);\n                return -1;\n            }\n            nx2_lz4b_init(&lz4b_cache, pool, lz4b_nup_read, NULL);\n            nx2_log("[game] %u of them are kept block-compressed (LZ4B): streaming with %u KB cache\\n", (u64)lz4b_files, pool_sz >> 10);\n        }')
    # Apply exefs/*.ips / *.ips32 patches from each enabled mod folder in mods_enabled (Issue #13).
    patch('game.c',
          'static int module_load(unsigned k, const char *name, u64 file, const char *patches_dir) {',
          '''static char mod_patch_dirs[16][256];
static char mod_patch_names[16][160];
static unsigned mod_patch_hit[16];
static unsigned mod_patch_count;
static int module_load(unsigned k, const char *name, u64 file, const char *patches_dir) {''')
    patch('game.c',
          '''    if (patches_dir && bid_hex[0]) {
        const Nx2IpsSegment segs[3] = {
            {mem[0], size[0]},
            {mem[1], size[1]},
            {mem[2], size[2]},
        };
        const IpsLogCtx ctx = {name, bid_hex};
        nx2_ips_apply_dir(patches_dir, build_id, img, image_size, segs, 3, ips_log_cb, (void *)&ctx);
    }''',
          '''    if ((patches_dir || mod_patch_count) && bid_hex[0]) {
        const Nx2IpsSegment segs[3] = {
            {mem[0], size[0]},
            {mem[1], size[1]},
            {mem[2], size[2]},
        };
        const IpsLogCtx ctx = {name, bid_hex};
        if (patches_dir) nx2_ips_apply_dir(patches_dir, build_id, img, image_size, segs, 3, ips_log_cb, (void *)&ctx);
        for (unsigned mp = 0; mp < mod_patch_count; mp++) {
            mod_patch_hit[mp] += nx2_ips_apply_dir(mod_patch_dirs[mp], build_id, img, image_size, segs, 3, ips_log_cb, (void *)&ctx);
        }
    }
    // Built-in NVN graphics pool reduction (-512 MiB) for Hyrule Warriors: Age of Imprisonment v196608
    // (04003f40232de000, build ID 659CB288B5C5B2B49853ADD616C0D5BF4EA4E1BA), based on Kupie's pool analysis
    // in Olmectron/nx2-flow #46. Runs after user exefs_patches/mods and checks original instructions so any
    // user-provided IPS32 override is respected automatically.
    if (!strcmp(name, "main") && !strcmp(bid_hex, "659CB288B5C5B2B49853ADD616C0D5BF4EA4E1BA") &&
        0x01AF1AFCu + 4u <= image_size &&
        r32(img + 0x019EB098u) == 0xD2A45E0Cu && r32(img + 0x01AF1AFCu) == 0xF2A77409u) {
        const u32 p0 = 0xD2A05E0Cu;  // movz x12, #0x02F0, lsl #16 (4655 -> 4143 MiB NVN child)
        const u32 p1 = 0xF2A37409u;  // movk x9,  #0x1BA0, lsl #16 (5050 -> 4538 MiB backing pool)
        memcpy(img + 0x019EB098u, &p0, 4);
        memcpy(img + 0x01AF1AFCu, &p1, 4);
        nx2_log("[patch] Hyrule Warriors: Age of Imprisonment (%s): built-in -512 MiB NVN pool fix applied (4655->4143 / 5050->4538 MiB)\\n", bid_hex);
    }
    // Built-in graphics init fix for ELDEN RING Tarnished Edition v1.0.1 (v131072)
    // (0400f5802371e000, build ID AE47A0F46AFA8322153BC8541855A9083CE9AADB, Issue #35).
    // Runs after user exefs_patches/mods and checks the original instruction so any
    // user-provided IPS32 override is respected automatically.
    if (!strcmp(name, "main") && !strcmp(bid_hex, "AE47A0F46AFA8322153BC8541855A9083CE9AADB") &&
        0x02EF5E90u + 4u <= image_size &&
        r32(img + 0x02EF5E90u) == 0xB94092C8u) {
        const u32 p0 = 0x52A08008u;  // movz w8, #0x0400, lsl #16 (64 MiB; replaces ldr w8, [x22, #0x90])
        memcpy(img + 0x02EF5E90u, &p0, 4);
        nx2_log("[patch] ELDEN RING Tarnished Edition (%s): built-in graphics init fix applied (0x02EF5E90 -> 64 MiB)\\n", bid_hex);
    }
    // Built-in startup heap reduction (-280 MiB) for The Legend of Zelda: Breath of the Wild – Switch 2 Edition v1.9.0
    // (04007ef00011e001, build ID 417ADA05F4C747CD9A2B408FF581A526). The game requests 8920 MiB in nninitStartup
    // (SetHeapSize) and 8856 MiB in nnMain (RootHeap), exceeding typical Switch 2 donor free heap (~8714 MiB -> 0x10801).
    // Runs after user exefs_patches/mods and checks both original instructions so any user IPS32 override is respected.
    if (!strcmp(name, "main") && !strcmp(bid_hex, "417ADA05F4C747CD9A2B408FF581A526") &&
        0x008F9194u + 4u <= image_size &&
        r32(img + 0x00001220u) == 0xD2A5B000u && r32(img + 0x008F9194u) == 0xD2A53008u) {
        const u32 p0 = 0xD2A38000u;  // movz x0, #0x1C00, lsl #16 (8920 -> 8640 MiB SetHeapSize)
        const u32 p1 = 0xD2A30008u;  // movz x8, #0x1800, lsl #16 (8856 -> 8576 MiB RootHeap)
        memcpy(img + 0x00001220u, &p0, 4);
        memcpy(img + 0x008F9194u, &p1, 4);
        nx2_log("[patch] Breath of the Wild SW2 Edition (%s): built-in -280 MiB heap fix applied (8920->8640 / 8856->8576 MiB)\\n", bid_hex);
    }''')
    patch('game.c',
          '''    char patches_dir[96] = "";
    {
        char candidate[96];
        struct stat st;
        snprintf(candidate, sizeof candidate, "sdmc:%s/exefs_patches", home);
        if (!stat(candidate, &st) && S_ISDIR(st.st_mode)) strcpy(patches_dir, candidate);
    }
    static const char *const order[] = {"main", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "subsdk4", "subsdk5", "subsdk6", "subsdk7", "subsdk8", "subsdk9", "sdk"};
    for (u32 k = 0; k < sizeof order / sizeof *order; k++) {
        const s64 file = nup_find(with_code.exefs, order[k]);
        if (file < 0) continue;
        if (nx2_module_count >= MODULES || module_load(nx2_module_count, order[k], (u64)file, patches_dir[0] ? patches_dir : NULL)) return -1;
        nx2_module_count++;
    }''',
          '''    char patches_dir[96] = "";
    {
        char candidate[96];
        struct stat st;
        snprintf(candidate, sizeof candidate, "sdmc:%s/exefs_patches", home);
        if (!stat(candidate, &st) && S_ISDIR(st.st_mode)) strcpy(patches_dir, candidate);
    }
    mod_patch_count = 0;
    {
        char mods_flag[8], mods_sel[512];
        setting("mods", mods_flag, sizeof mods_flag);
        setting("mods_enabled", mods_sel, sizeof mods_sel);
        if (!(mods_flag[0] == '0' && mods_flag[1] == 0) && strcmp(mods_sel, "NONE") != 0 && mods_sel[0]) {
            const char *p = mods_sel;
            while (*p && mod_patch_count < 16) {
                const char *bar = strchr(p, '|');
                size_t len = bar ? (size_t)(bar - p) : strlen(p);
                if (len > 0 && len < sizeof mod_patch_names[0]) {
                    char mname[160], exdir[256];
                    memcpy(mname, p, len);
                    mname[len] = 0;
                    if (!strcmp(mname, ".")) snprintf(exdir, sizeof exdir, "sdmc:%s/mods/exefs", home);
                    else snprintf(exdir, sizeof exdir, "sdmc:%s/mods/%s/exefs", home, mname);
                    struct stat st;
                    if (!stat(exdir, &st) && S_ISDIR(st.st_mode)) {
                        strcpy(mod_patch_dirs[mod_patch_count], exdir);
                        strcpy(mod_patch_names[mod_patch_count], !strcmp(mname, ".") ? "mods" : mname);
                        mod_patch_hit[mod_patch_count] = 0;
                        mod_patch_count++;
                    }
                }
                p += len + (bar ? 1 : 0);
            }
        }
    }
    static const char *const order[] = {"main", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "subsdk4", "subsdk5", "subsdk6", "subsdk7", "subsdk8", "subsdk9", "sdk"};
    for (u32 k = 0; k < sizeof order / sizeof *order; k++) {
        const s64 file = nup_find(with_code.exefs, order[k]);
        if (file < 0) continue;
        if (nx2_module_count >= MODULES || module_load(nx2_module_count, order[k], (u64)file, patches_dir[0] ? patches_dir : NULL)) return -1;
        nx2_module_count++;
    }
    for (unsigned mp = 0; mp < mod_patch_count; mp++) {
        if (mod_patch_hit[mp]) continue;
        DIR *d = opendir(mod_patch_dirs[mp]);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d)) != NULL;) {
            const char *nm = e->d_name;
            const size_t nlen = strlen(nm);
            const int is_ips = (nlen > 4 && nm[nlen - 4] == '.' && (nm[nlen - 3] | 32) == 'i' && (nm[nlen - 2] | 32) == 'p' && (nm[nlen - 1] | 32) == 's') ||
                               (nlen > 6 && nm[nlen - 6] == '.' && (nm[nlen - 5] | 32) == 'i' && (nm[nlen - 4] | 32) == 'p' && (nm[nlen - 3] | 32) == 's' && nm[nlen - 2] == '3' && nm[nlen - 1] == '2');
            if (is_ips) nx2_log("[patch] %s: %s skipped (build ID doesn't match this game version)\\n", mod_patch_names[mp], nm);
        }
        closedir(d);
    }''')
    # Support multi-mod selection via mods_enabled=<name1>|<name2> (with auto /romfs detection) and mods=0 / mods_enabled=NONE.
    patch('game.c',
          '    setting("modset", modset, sizeof modset);\n    {\n        char folder[FS_MAX_PATH];\n        if (modset[0]) snprintf(folder, sizeof folder, "%s/modsets/%s", home, modset);\n        else snprintf(folder, sizeof folder, "%s/mods", home);\n        roms[0].replaced = roms[0].added = 0;\n        if (!lay_card(&roms[0], fsdevGetDeviceFileSystem("sdmc"), folder, 0, 0))\n            nx2_log("[mods] sdmc:%s: %u files laid over the game\'s own, %u more that the game hasn\'t\\n", folder, (u64)roms[0].replaced, (u64)roms[0].added);\n    }',
          '''    {
        char mods_flag[8], mods_sel[512];
        setting("mods", mods_flag, sizeof mods_flag);
        setting("mods_enabled", mods_sel, sizeof mods_sel);
        setting("modset", modset, sizeof modset);
        FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
        if ((mods_flag[0] == '0' && mods_flag[1] == 0) || !strcmp(mods_sel, "NONE")) {
            nx2_log("[mods] disabled by game.cfg\\n");
        } else if (mods_sel[0]) {
            const char *p = mods_sel;
            while (*p) {
                const char *bar = strchr(p, '|');
                size_t len = bar ? (size_t)(bar - p) : strlen(p);
                if (len > 0 && len < 160) {
                    char mname[160], folder[FS_MAX_PATH];
                    memcpy(mname, p, len);
                    mname[len] = 0;
                    if (!strcmp(mname, ".")) snprintf(folder, sizeof folder, "%s/mods/romfs", home);
                    else snprintf(folder, sizeof folder, "%s/mods/%s/romfs", home, mname);
                    roms[0].replaced = roms[0].added = 0;
                    if (lay_card(&roms[0], sd, folder, 0, 0)) {
                        if (!strcmp(mname, ".")) snprintf(folder, sizeof folder, "%s/mods", home);
                        else snprintf(folder, sizeof folder, "%s/mods/%s", home, mname);
                        roms[0].replaced = roms[0].added = 0;
                        if (!lay_card(&roms[0], sd, folder, 0, 0))
                            nx2_log("[mods] sdmc:%s: %u files laid over, %u added\\n", folder, (u64)roms[0].replaced, (u64)roms[0].added);
                    } else {
                        nx2_log("[mods] sdmc:%s: %u files laid over, %u added\\n", folder, (u64)roms[0].replaced, (u64)roms[0].added);
                    }
                }
                p += len + (bar ? 1 : 0);
            }
        } else {
            char folder[FS_MAX_PATH];
            if (modset[0]) snprintf(folder, sizeof folder, "%s/modsets/%s", home, modset);
            else snprintf(folder, sizeof folder, "%s/mods", home);
            roms[0].replaced = roms[0].added = 0;
            if (!lay_card(&roms[0], sd, folder, 0, 0))
                nx2_log("[mods] sdmc:%s: %u files laid over the game's own, %u more that the game hasn't\\n", folder, (u64)roms[0].replaced, (u64)roms[0].added);
        }
    }''')
    # Multi-base / multi-program Switch 2 Edition NUPs (e.g. Xenoblade Chronicles DE Switch 2 Edition,
    # 0400ff500e34a001 + 0400ff500e34a000 or 0100ff500e34a000) carry both a Switch 1 compatibility program
    # (01... or 04...000) and a Switch 2 Edition program (04...001, program index 1).
    # Order layers by (is_sw2, prog_idx, kind, version) so Switch 2 Edition (04..., higher program index)
    # always layers over Program 0 / Switch 1 for ExeFS selection, main.npdm, control.nacp/display version,
    # and RomFS overlays, and prefer higher (is_sw2, prog_idx) for title IDs.
    patch('game.c',
'''        if (p.kind <= 1) {
            if (count >= 16) continue;
            u32 at = count++;
            for (; at; at--) {  // (kept in order: the game first, an update after any of an earlier version)
                const Package before = nup_package(layers[at - 1]);
                if (before.kind < p.kind || (before.kind == p.kind && before.version <= p.version)) break;
                layers[at] = layers[at - 1];
            }
            layers[at] = k;
            if (!p.kind && !base_title && p.title) base_title = p.title;
            else if (p.kind == 1 && p.title && (!update_title || p.version >= update_title_ver)) update_title = p.title, update_title_ver = p.version;
        }''',
'''        if (p.kind <= 1) {
            if (count >= 16) continue;
            const u32 p_rank = (u32)(((p.title >> 56) == 0x04) << 4) | (p.title ? (u32)(p.title & 0xFu) : 0u);
            u32 at = count++;
            for (; at; at--) {  // (kept in order: SW1/prog0 before SW2/prog1, base before update, older version before newer)
                const Package before = nup_package(layers[at - 1]);
                const u32 b_rank = (u32)(((before.title >> 56) == 0x04) << 4) | (before.title ? (u32)(before.title & 0xFu) : 0u);
                if (b_rank < p_rank || (b_rank == p_rank && (before.kind < p.kind || (before.kind == p.kind && before.version <= p.version)))) break;
                layers[at] = layers[at - 1];
            }
            layers[at] = k;
            if (!p.kind && p.title) {
                const u32 bt_rank = (u32)(((base_title >> 56) == 0x04) << 4) | (base_title ? (u32)(base_title & 0xFu) : 0u);
                if (!base_title || p_rank > bt_rank) base_title = p.title;
            } else if (p.kind == 1 && p.title) {
                const u32 ut_rank = (u32)(((update_title >> 56) == 0x04) << 4) | (update_title ? (u32)(update_title & 0xFu) : 0u);
                if (!update_title || (p_rank != ut_rank ? p_rank > ut_rank : p.version >= update_title_ver))
                    update_title = p.title, update_title_ver = p.version;
            }
        }''')
    patch('game.c',
'''    if (aoc_pkg_count)
        nx2_log("[game] %s: the game %s, of %u package(s) and %u add-on content package(s); its folder is sdmc:%s\\n", path, nx2_game_id, (u64)count,
                (u64)aoc_pkg_count, home);
    else
        nx2_log("[game] %s: the game %s, of %u package(s); its folder is sdmc:%s\\n", path, nx2_game_id, (u64)count, home);''',
'''    if (aoc_pkg_count)
        nx2_log("[game] %s: the game %s, of %u package(s) and %u add-on content package(s); its folder is sdmc:%s\\n", path, nx2_game_id, (u64)count,
                (u64)aoc_pkg_count, home);
    else
        nx2_log("[game] %s: the game %s, of %u package(s); its folder is sdmc:%s\\n", path, nx2_game_id, (u64)count, home);
    if (count > 1) {
        for (u32 k = 0; k < count; k++) {
            const Package lp = nup_package(layers[k]);
            nx2_log("[game] layer %u: pkg %u title %x kind %u ver %u%s\\n", (u64)k, (u64)layers[k], lp.title, (u64)lp.kind, (u64)lp.version,
                    (s64)k == code ? " (program)" : "");
        }
    }''')
    # Support modules with >165 system calls (e.g. ELDEN RING Tarnished Edition main with 1045 Break SVCs, Issue #25)
    # by scaling the pre-image NRO thunk shift per module (page-aligned, up to 256 KiB) instead of a fixed 4 KiB page.
    patch('game.c',
'''    for (u64 a = 0; a + 4 <= size[0]; a += 4) {
        const u32 w = r32(img + a);
        if ((w & 0xFFE0001Fu) == 0xD4000001u) svcs[2 * count] = (u32)a, svcs[2 * count + 1] = w >> 5 & 0xFFFF, count++;
    }
    strncpy(module_names[k], name, sizeof module_names[k] - 1);''',
'''    for (u64 a = 0; a + 4 <= size[0]; a += 4) {
        const u32 w = r32(img + a);
        if ((w & 0xFFE0001Fu) == 0xD4000001u) svcs[2 * count] = (u32)a, svcs[2 * count + 1] = w >> 5 & 0xFFFF, count++;
    }
    const u64 thunks_end = 0x80 + (u64)count * 24ull + 8;
    if (thunks_end > 0x1000 && thunks_end <= 0x40000) {
        const u64 shift = (thunks_end + 0xFFFull) & ~0xFFFull;
        u8 *nb = nx2_big_alloc(shift + ((image_size + 0xFFFull) & ~0xFFFull), 1);
        if (nb) {
            memcpy(nb + shift, img, image_size);
            nx2_big_free(block);
            block = nb, img = nb + shift;
        }
    }
    strncpy(module_names[k], name, sizeof module_names[k] - 1);''')
    patch('whole.c',
'''    const u64 page = 0x1000, shift = page;''',
'''    const u64 page = 0x1000;''')
    patch('whole.c',
'''        const u64 nro_size = shift + rw_end;
        const u64 bss_size = (m->end > rw_end ? m->end - rw_end : 0) + page;  // (and a page of zeros: the program's arguments' place)
        const u64 thunks_end = 0x80 + im->nsvcs * 24ull + 8;
        if (thunks_end > shift || (im->ro_off & (page - 1)) || (m->data_off & (page - 1))) {''',
'''        const u64 thunks_end = 0x80 + im->nsvcs * 24ull + 8;
        const u64 shift = thunks_end > page ? ((thunks_end + page - 1) & ~(page - 1)) : page;
        const u64 nro_size = shift + rw_end;
        const u64 bss_size = (m->end > rw_end ? m->end - rw_end : 0) + page;  // (and a page of zeros: the program's arguments' place)
        if (shift > 0x40000 || (im->ro_off & (page - 1)) || (m->data_off & (page - 1))) {''')
    # Isolate aoc:u (add-on content) for games without DLC so host title DLCs never leak into the running game (from nx2-flow v0.7.1).
    # Restrict interception to the root "aoc:u" session (not child sub-sessions like "aoc:u.<cmd>" IPurchaseEventManager
    # opened by nn::ec::InitializePurchasedEvent, whose cmd 2 is NOT CountAddOnContent — fixes Star Fox #22).
    patch('svc.c',
          '    if (who[0] == \'a\' && who[1] == \'o\' && who[2] == \'c\' && nx2_aoc_ipc(m)) {  // its add-on content, likewise',
          '    if (who[0] == \'a\' && who[1] == \'o\' && who[2] == \'c\' && who[3] == \':\' && who[4] == \'u\' && !who[5] && nx2_aoc_ipc(m)) {  // its add-on content, likewise')
    patch('rom.c',
          '    if (image_count < 2 || (type != 4 && type != 6)) return 0;',
          '    if ((!images[0].ok && image_count < 2) || (type != 4 && type != 6)) return 0;')
    patch('rom.c',
          '    const u32 cmd = rd32(q + 8), count = image_count - 1;',
          '    const u32 cmd = rd32(q + 8), count = image_count > 1 ? image_count - 1 : 0;')
    patch('rom.c',
          '    } else if (cmd != 6 && cmd != 7 && cmd != 11 && cmd != 12 && cmd != 50) {',
          '    } else if (count == 0 || (cmd != 6 && cmd != 7 && cmd != 11 && cmd != 12 && cmd != 50)) {')
    # When <folder>/debug is present, log all [save] commands and non-zero host fsp-srv replies (helps diagnose save issues like #19).
    patch('rom.c',
          '        if (save_logged < 24) save_logged++, nx2_log("[save] command %u, %s\\n", (u64)cmd, to);',
          '        if (nx2_debug || save_logged < 24) { if (save_logged < 24) save_logged++; nx2_log("[save] command %u, %s\\n", (u64)cmd, to); }')
    patch('rom.c',
          '    if (how == 5) {  // from the host\'s session: an object it hands back (a file, a folder) gets a number of the port\'s',
          '    if (how == 5) {  // from the host\'s session: an object it hands back (a file, a folder) gets a number of the port\'s\n        if (nx2_debug && d + 28 <= m + 0x100 && rd32(d + 16) == 0x4F434653 && rd32(d + 24)) nx2_log("[save] host reply error: %x\\n", (u64)rd32(d + 24));')
    # When a NUP has no control.nacp (nx2_game_save_data_size == 0), falling through to the host title's
    # GetSaveDataSize returns the host's tiny journal_size (e.g. <= 1 MiB), causing games like Kirby Air Riders
    # (0x46781b8 dirty-byte journal check) to skip flushing >1 MiB save files (savedata.bin, Reserved/buffer.bin)
    # and corrupting the save on every boot (Issue #19 / nx2-flow #61). For SD-backed saves, guarantee >= 256 MiB.
    patch('rom.c',
          '    return real ? real(out_data, out_journal, uid) : 0x2EE202;',
          '''    if (nx2_has_sd_save_fs()) {
        s64 d = 0, j = 0;
        const u32 rc = real ? real(&d, &j, uid) : 0;
        const s64 floor = 256ll << 20;
        if (rc || d < floor) d = floor;
        if (rc || j < floor) j = floor;
        if (out_data) *out_data = d;
        if (out_journal) *out_journal = j;
        static u32 logged_floor;
        if (!__atomic_exchange_n(&logged_floor, 1, __ATOMIC_RELAXED))
            nx2_log("[save] GetSaveDataSize (no NACP): reporting %u MB data, %u MB journal (SD-backed save)\\n", (u64)d >> 20, (u64)j >> 20);
        return 0;
    }
    return real ? real(out_data, out_journal, uid) : 0x2EE202;''')
    # Auto-apply reported memory 8960 MB for Kirby and the Forgotten Land SW2 Edition (04004d300c5ae001, Issue #17 by @chinchila)
    # when no manual <folder>/told override is present.
    patch('main.c',
          '''                FILE *t = fopen(NX2_F("told"), "rb");
                if (t) {
                    unsigned long long mb = 0;
                    if (fscanf(t, "%llu", &mb) == 1 && mb >= 512) most = mb << 20;
                    fclose(t);
                }''',
          '''                FILE *t = fopen(NX2_F("told"), "rb");
                if (t) {
                    unsigned long long mb = 0;
                    if (fscanf(t, "%llu", &mb) == 1 && mb >= 512) most = mb << 20;
                    fclose(t);
                } else if (nx2_game_title_id == 0x04004d300c5ae001ull && most < (8960ull << 20)) {
                    most = 8960ull << 20;
                    nx2_log("[nx2] Kirby and the Forgotten Land SW2 (04004d300c5ae001): defaulting reported memory to 8960 MB\\n");
                }''')
    # Start with 1536 MiB initial room so titles with >1 GiB static .bss work on Automatic; unused room is returned to the kernel.
    patch('main.c','            u64 room = 1024;','            u64 room = 1536;')
    # Game language override (passed as lang=<code> from N Launcher Settings, e.g. lang=es-419 or lang=pt-BR).
    patch('main.c','static u64 loader_room;','u64 nl_game_lang;\nstatic u64 loader_room;')
    patch('main.c',
'''    const char *menu = NULL;
    for (int k = 2; k < argc; k++)
        if (!strncmp(argv[k], "menu=", 5)) menu = argv[k] + 5;''',
'''    const char *menu = NULL;
    for (int k = 2; k < argc; k++) {
        if (!strncmp(argv[k], "menu=", 5)) menu = argv[k] + 5;
        else if (!strncmp(argv[k], "lang=", 5)) {
            const char *ls = argv[k] + 5;
            u64 v = 0;
            for (u32 b = 0; b < 7 && ls[b]; b++) v |= ((u64)(u8)ls[b]) << (b * 8);
            nl_game_lang = v;
        }
    }''')
    patch('main.c',
'''    nx2_log_start();
    if (room_back)''',
'''    nx2_log_start();
    if (nl_game_lang) {
        char ls[9] = {0};
        for (u32 b = 0; b < 8; b++) ls[b] = (char)(nl_game_lang >> (b * 8));
        nx2_log("[lang] game language override: %s\\n", ls);
    }
    if (room_back)''')
    # Fix for Red Dead Redemption (Switch 2 Edition) nn::fs::GetEntryType aborts:
    # 1) Tracks active MountSaveData/Unmount and temporarily remounts if GetEntryType queries the save prefix while unmounted (0x35f202).
    # 2) Sanitizes backslashes ('\\') and returns PathNotFound (0x202) for paths with illegal characters after mount: (e.g. second ':', 0x2ee802).
    patch('gl2.c',
'''#ifdef NX2_GAME_MB
static u32 (*real_get_save_data_size)(s64 *, s64 *, const void *);
static u32 get_save_data_size_watched(s64 *out_data, s64 *out_journal, const void *uid) {
    return nx2_get_save_data_size(out_data, out_journal, uid, real_get_save_data_size);
}
#endif''',
'''#ifdef NX2_GAME_MB
static u32 (*real_get_save_data_size)(s64 *, s64 *, const void *);
static u32 get_save_data_size_watched(s64 *out_data, s64 *out_journal, const void *uid) {
    return nx2_get_save_data_size(out_data, out_journal, uid, real_get_save_data_size);
}
static char nl_save_mount[32];
static u8 nl_save_uid[16];
static int nl_save_mounted;
static u32 nl_save_lock;
static void nl_lock(u32 *lk) { while (__atomic_exchange_n(lk, 1, __ATOMIC_ACQUIRE)) svcSleepThread(10000); }
static void nl_unlock(u32 *lk) { __atomic_store_n(lk, 0, __ATOMIC_RELEASE); }
static int nl_has_prefix(const char *path, const char *mount) {
    if (!path || !mount || !mount[0]) return 0;
    u32 k = 0;
    while (mount[k] && path[k] == mount[k]) k++;
    return !mount[k] && path[k] == ':';
}
static u32 (*real_mount_save)(const char *, const void *);
static u32 mount_save_watched(const char *name, const void *uid) {
    const u32 rc = real_mount_save(name, uid);
    if (rc == 0 && name && uid) {
        nl_lock(&nl_save_lock);
        u32 k = 0;
        for (; k + 1 < sizeof nl_save_mount && name[k]; k++) nl_save_mount[k] = name[k];
        nl_save_mount[k] = 0;
        for (u32 b = 0; b < 16; b++) nl_save_uid[b] = ((const u8 *)uid)[b];
        nl_save_mounted = 1;
        nl_unlock(&nl_save_lock);
    }
    return rc;
}
static void (*real_unmount)(const char *);
static void unmount_watched(const char *name) {
    if (name) {
        nl_lock(&nl_save_lock);
        if (nl_save_mounted && !strcmp(name, nl_save_mount)) nl_save_mounted = 0;
        nl_unlock(&nl_save_lock);
    }
    real_unmount(name);
}
static u32 (*real_get_entry_type)(void *, const char *);
static u32 get_entry_type_watched(void *out, const char *path) {
    char clean[512];
    const char *use = path;
    if (path) {
        int seen_colon = 0, bad_char = 0, has_bs = 0;
        for (u32 k = 0; path[k]; k++) {
            const char c = path[k];
            if (c == '\\\\') has_bs = 1;
            if (c == ':') {
                if (seen_colon) bad_char = 1;
                seen_colon = 1;
            } else if (seen_colon && (c == '*' || c == '?' || c == '<' || c == '>' || c == '|' || c == '"')) {
                bad_char = 1;
            }
        }
        if (bad_char) return 0x202;
        if (has_bs) {
            u32 n = 0;
            for (u32 k = 0; path[k] && n + 1 < sizeof clean; k++) {
                char c = path[k] == '\\\\' ? '/' : path[k];
                if (c == '/' && n > 0 && clean[n - 1] == '/') continue;
                clean[n++] = c;
            }
            clean[n] = 0;
            use = clean;
        }
    }
    if (real_mount_save && real_unmount && nl_has_prefix(use, nl_save_mount)) {
        nl_lock(&nl_save_lock);
        const int need_remount = !nl_save_mounted && nl_save_mount[0] != 0;
        if (need_remount) {
            const u32 mrc = real_mount_save(nl_save_mount, nl_save_uid);
            const u32 rc = real_get_entry_type(out, use);
            if (mrc == 0) real_unmount(nl_save_mount);
            nl_unlock(&nl_save_lock);
            return rc;
        }
        nl_unlock(&nl_save_lock);
    }
    return real_get_entry_type(out, use);
}
static u64 (*real_get_desired_lang)(void);
static u64 get_desired_lang_watched(void) {
    if (nl_game_lang) {
        static u32 logged;
        if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED)) {
            char ls[9] = {0};
            for (u32 b = 0; b < 8; b++) ls[b] = (char)(nl_game_lang >> (b * 8));
            nx2_log("[lang] nn::oe::GetDesiredLanguage -> %s\\n", ls);
        }
        return nl_game_lang;
    }
    return real_get_desired_lang ? real_get_desired_lang() : 0;
}
// Horizon OS sdmc: IFile::Read can return short reads on large (>1 MiB) buffers where FsSaveData
// returns the full request. Games like Kirby Air Riders (0x39db940 SHA-256) read 2 MiB chunks via
// nn::fs::ReadFile without looping and reject short reads as corrupted saves (Issue #19).
static u32 (*real_read_file)(u64 *, u64, s64, void *, u64);
static u32 read_file_watched(u64 *out_read, u64 handle, s64 offset, void *buf, u64 size) {
    u64 total = 0, first_got = 0;
    unsigned loops = 0;
    while (total < size) {
        u64 got = 0;
        const u32 rc = real_read_file(&got, handle, offset + (s64)total, (u8 *)buf + total, size - total);
        if (rc) {
            if (total > 0) break;
            if (out_read) *out_read = 0;
            return rc;
        }
        if (loops == 0) first_got = got;
        loops++;
        total += got;
        if (got == 0 || (total < size && got < (256u << 10))) break;
    }
    if (loops > 1 && total > first_got) {
        static u32 short_logged;
        if (short_logged < 8) {
            short_logged++;
            nx2_log("[save] ReadFile short-read looped (%u chunks: req=%u, first=%u, total=%u)\\n",
                    (u64)loops, size, first_got, total);
        }
    }
    if (out_read) *out_read = total;
    return 0;
}
#endif''')
    patch('gl2.c',
'''        if (!strcmp(name, "_ZN2nn2fs15GetSaveDataSizeEPlS1_RKNS_7account3UidE")) {
            real_get_save_data_size = (u32 (*)(s64 *, s64 *, const void *))nx2_symbol(name);
            if (real_get_save_data_size) return get_save_data_size_watched;
        }''',
'''        if (!strcmp(name, "_ZN2nn2fs15GetSaveDataSizeEPlS1_RKNS_7account3UidE")) {
            real_get_save_data_size = (u32 (*)(s64 *, s64 *, const void *))nx2_symbol(name);
            if (real_get_save_data_size) return get_save_data_size_watched;
        }
        if (!strcmp(name, "_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE")) {
            real_mount_save = (u32 (*)(const char *, const void *))nx2_symbol(name);
            if (real_mount_save) return mount_save_watched;
        }
        if (!strcmp(name, "_ZN2nn2fs7UnmountEPKc")) {
            real_unmount = (void (*)(const char *))nx2_symbol(name);
            if (real_unmount) return unmount_watched;
        }
        if (!strcmp(name, "_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc")) {
            real_get_entry_type = (u32 (*)(void *, const char *))nx2_symbol(name);
            if (real_get_entry_type) return get_entry_type_watched;
        }
        if (!strcmp(name, "_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm")) {
            real_read_file = (u32 (*)(u64 *, u64, s64, void *, u64))nx2_symbol(name);
            if (real_read_file) return read_file_watched;
        }
        if (!strcmp(name, "_ZN2nn2oe18GetDesiredLanguageEv")) {
            real_get_desired_lang = (u64 (*)(void))nx2_symbol(name);
            if (real_get_desired_lang) return get_desired_lang_watched;
        }''')
    # Include caller location when logging an unresolved PLT call.
    patch('loader.c',
'''        } else {
            nx2_log("[load] the game called %s, which no module defines" "\\n", plt[i].name);
            nx2_crash("the game called a function that none of its modules has (the log's last \\"[load]\\" line names it)");
            nx2_exit();
        }''',
'''        } else {
            const char *cm = "?";
            u64 co = from;
            nx2_where(from, &cm, &co);
            nx2_log("[load] the game called %s from %s+%x (manual_lookup=%p), which no module defines" "\\n", plt[i].name, cm, co - 4, (u64)manual_lookup);
            nx2_crash("the game called a function that none of its modules has (the log's last \\"[load]\\" line names it)");
            nx2_exit();
        }''')
    # When <folder>/debug is present, dump all threads' stacks (including blocked/waiting threads) at look 120 (~20s)
    # so black-screen deadlocks immediately reveal the exact waiting call stack.
    patch('loader.c',
'''            if (R_SUCCEEDED(got) && (!RUNNING_ONLY || nx2_where(t.pc.x, &in, &in_off))) {
                u64 pcs[7] = {t.pc.x, t.lr}, count = 2;
                const u64 *frame = (const u64 *)t.fp;
                while (count < 7 && frame && !((u64)frame & 15) && (u64)frame >= t.sp && (u64)frame - t.sp < 0x80000) {''',
'''            const int dump_all = (n == 120);
            if (R_SUCCEEDED(got) && (dump_all || !RUNNING_ONLY || nx2_where(t.pc.x, &in, &in_off))) {
                u64 pcs[12] = {t.pc.x, t.lr}, count = 2;
                const u64 *frame = (const u64 *)t.fp;
                while (count < 12 && frame && !((u64)frame & 15) && (u64)frame >= t.sp && (u64)frame - t.sp < 0x80000) {''')
    # PR #70 (nx2-flow 0.4.1 / loader 0.1.9): report live kernel free memory after the game's first SetHeapSize
    # so games managing their own memory during play stop over-allocating MapPhysicalMemory.
    patch('svc.c',
'''static u8 *heap_base;
static u64 heap_max, heap_now;
void nx2_heap_set(void *base, u64 size) { heap_base = base, heap_max = size; }
// A Switch 2 game's (main.c): no block is set aside. The kernel's heap is the host's part alone, `host` bytes from `base`, and the
// game's SetHeapSize makes it larger by what the game asks: the game's heap is what comes after the host's part. `most` is what
// the game is told it has, and the most it may ask as a heap.
static u64 live_base, live_host;
void nx2_heap_live(u64 base, u64 host, u64 most) { live_base = base, live_host = host, heap_max = most; }''',
'''static u8 *heap_base;
static u64 heap_max, heap_now;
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
}''')
    patch('svc.c',
'''        if ((type == 6 || type == 7 || type == 21 || type == 22) && heap_max) {
            r[0] = 0, r[1] = (128ull << 20) + (type == 6 || type == 21 ? heap_max : 0);
            return 1;
        }''',
'''        if ((type == 6 || type == 7 || type == 21 || type == 22) && heap_max) {
            const u64 reported_total = (128ull << 20) + heap_max;
            if (!__atomic_load_n(&heap_size_called, __ATOMIC_ACQUIRE)) {
                r[0] = 0;
                r[1] = type == 6 || type == 21 ? reported_total : (128ull << 20);
                return 1;
            }
            r[0] = 0, r[1] = type == 6 || type == 21 ? reported_total : (128ull << 20);
            if (type == 7 || type == 22) {
                u64 total = 0, used = 0;
                if (R_SUCCEEDED(svcGetInfo(&total, type == 7 ? 6 : 21, (Handle)r[2], 0)) &&
                    R_SUCCEEDED(svcGetInfo(&used, type, (Handle)r[2], 0))) {
                    const u64 free_mem = total > used ? total - used : 0;
                    r[1] = reported_total - (free_mem < heap_max ? free_mem : heap_max);
                }
            }
            return 1;
        }''')
    patch('svc.c',
'''            if (!rc) heap_now = size;
            r[0] = rc;
            r[1] = live_base + live_host;
            return 1;
        }
        if (!heap_base || size > heap_max) {
            nx2_log("[svc] SetHeapSize %x: more than the %x set aside\\n", size, heap_max);
            r[0] = 0x10801;  // (the kernel's "limit reached": what its SDK takes as no more memory)
            return 1;
        }
        heap_now = size;
        r[0] = 0;''',
'''            if (!rc) heap_now = size;
            __atomic_store_n(&heap_size_called, 1, __ATOMIC_RELEASE);
            r[0] = rc;
            r[1] = live_base + live_host;
            return 1;
        }
        if (!heap_base || size > heap_max) {
            nx2_log("[svc] SetHeapSize %x: more than the %x set aside\\n", size, heap_max);
            __atomic_store_n(&heap_size_called, 1, __ATOMIC_RELEASE);
            r[0] = 0x10801;  // (the kernel's "limit reached": what its SDK takes as no more memory)
            return 1;
        }
        heap_now = size;
        __atomic_store_n(&heap_size_called, 1, __ATOMIC_RELEASE);
        r[0] = 0;''')
    # Game language override on IPC replies: set::GetLanguageCode (cmd 0) and appletOE IApplicationFunctions::GetDesiredLanguage (cmd 21).
    patch('svc.c',
'''    const u8 *a = q ? payload(m, "SFCO") : NULL;
    u32 result = a ? rd32(a + 8) : (!q && type >= 16 ? short_result(m) : 0), got = rc ? 0 : answer_handle(m);''',
'''    const u8 *a = q ? payload(m, "SFCO") : NULL;
    u32 result = a ? rd32(a + 8) : (!q && type >= 16 ? short_result(m) : 0), got = rc ? 0 : answer_handle(m);
    if (nl_game_lang && !rc && a && !result) {
        const int is_set_lang = cmd == 0 && who[0] == 's' && who[1] == 'e' && who[2] == 't' && (who[3] == 0 || who[3] == '.');
        int is_oe_lang = 0;
#ifdef __SWITCH2__
        if (is_applet && cmd == 21) {
            const u32 af = nx2_preselected_app_funcs();
            if ((applet_funcs && applet_asked == applet_funcs) || (af && applet_asked == af)) is_oe_lang = 1;
        }
#endif
        if (is_set_lang || is_oe_lang) {
            u8 *out_lang = (u8 *)a + 16;
            for (u32 k = 0; k < 8; k++) out_lang[k] = (u8)(nl_game_lang >> (k * 8));
            static u32 ipc_lang_logged;
            if (!__atomic_exchange_n(&ipc_lang_logged, 1, __ATOMIC_RELAXED))
                nx2_log("[lang] IPC %s cmd %u -> language override applied\\n", who, (u64)cmd);
        }
    }''')
    # Fix dynamic .nro lazy-binding signature: nn::ro's g_pLookupGlobalManualFunctionPointer takes (const void *source, const char *name),
    # not (const char *name). Passing the symbol name in x0 caused a data abort in titles loading dynamic .nro modules (e.g. Mario Tennis Fever).
    patch('loader.c',
          'if (!v && manual_lookup) v = (void *)((u64 (*)(const char *))manual_lookup)(plt[i].name);',
          'if (!v && manual_lookup) v = (void *)((u64 (*)(const void *, const char *))manual_lookup)(NULL, plt[i].name);')
    # Mario Kart World (0400c3f00006e000) startup heap growth hook: starts with a 6300 MiB SDK heap then requests one 7206 MiB block.
    patch('loader.c',
          'static void apply_rela(const Nx2Module *m, const Rela *r, u64 count) {',
'''static Result (*nl_mkw_allocate)(void **address, u64 size);
static Result (*nl_mkw_set_heap)(u64 size);
static u64 (*nl_mkw_get_heap)(void);
static Result nl_mkw_startup_allocate(void **address, u64 size) {
    if ((size >> 20) != 7206) return nl_mkw_allocate(address, size);
    const u64 target = 7280ull << 20;
    const u64 before = nl_mkw_get_heap();
    if (before < target) {
        nx2_log("[heap] MKW startup: growing SDK heap from %u to %u MiB\\n", before >> 20, target >> 20);
        const Result changed = nl_mkw_set_heap(target);
        const u64 actual = nl_mkw_get_heap();
        nx2_log("[heap] MKW SDK resize result %x, heap %u MiB\\n", (u64)changed, actual >> 20);
        if (R_FAILED(changed) || actual < size) {
            *address = NULL;
            return R_FAILED(changed) ? changed : 0x1003;
        }
    }
    const Result result = nl_mkw_allocate(address, size);
    nx2_log("[heap] MKW startup allocation of %u MiB returned %x\\n", size >> 20, (u64)result);
    return result;
}
static void *nl_mkw_startup_override(const Nx2Module *m, const char *name, void *target) {
    if (nx2_game_title_id != 0x0400c3f00006e000ull || strcmp(m->name, "main") || !target ||
        strcmp(name, "_ZN2nn2os19AllocateMemoryBlockEPmm")) return NULL;
    nl_mkw_set_heap = (Result (*)(u64))nx2_symbol("_ZN2nn2os17SetMemoryHeapSizeEm");
    nl_mkw_get_heap = (u64 (*)(void))nx2_symbol("_ZN2nn2os17GetMemoryHeapSizeEv");
    if (!nl_mkw_set_heap || !nl_mkw_get_heap) return NULL;
    nl_mkw_allocate = (Result (*)(void **, u64))target;
    return nl_mkw_startup_allocate;
}
static void apply_rela(const Nx2Module *m, const Rela *r, u64 count) {''')
    patch('loader.c',
'''            if (!s->shndx) {  // an import the port answers itself (gl2.c)
                void *mine = nx2_override(name);
                if (mine) v = mine, overridden++;''',
'''            if (!s->shndx) {  // an import the port answers itself (gl2.c)
                void *mine = nx2_override(name);
                if (!mine) mine = nl_mkw_startup_override(m, name, v);
                if (mine) v = mine, overridden++;''')
    # Both fallback and normal return paths point to our app, without changing activation.
    for p in (out/'loader/runtime').glob('*.c'):
        s=p.read_text(encoding='utf-8');s=s.replace('sdmc:/switch/nx2-flow/nx2-flow.nro','sdmc:/switch/flufinx2/flufinx2.nro').replace('sdmc:/nx2-flow/next.txt','sdmc:/switch/flufinx2/next.txt')
        p.write_text(s,encoding='utf-8',newline='\n')
