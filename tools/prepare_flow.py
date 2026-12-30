#!/usr/bin/env python3
"""Verify pinned public sources and generate reviewed adaptations; never edit the snapshot."""
from pathlib import Path
import hashlib, json, shutil

ROOT=Path(__file__).resolve().parents[1]

def prepare():
    pin=json.loads((ROOT/'config/flow.json').read_text(encoding='utf-8'))
    source=ROOT/'third_party/nx2-flow'
    out=ROOT/'build/flow'
    for name,expected in pin['files'].items():
        p=source/name
        if hashlib.sha256(p.read_bytes()).hexdigest()!=expected:
            raise RuntimeError(f'Pinned source changed: {name}')
        target=out/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(p,target)
    def patch(name,before,after):
        p=out/name;s=p.read_text(encoding='utf-8')
        if s.count(before)!=1:raise RuntimeError(f'Patch no longer applies exactly once: {name}: {before[:70]}')
        p.write_text(s.replace(before,after),encoding='utf-8',newline='\n')
    # Read metadata with exactly the same multipart backend as the validated probe.
    n='menu/source/nup.cpp'
    patch(n,'#include "nup.h"','#include "nup.h"\n#include "nx2link/input.hpp"\n#include <exception>')
    s=(out/n).read_text(encoding='utf-8');a=s.index('bool ReadAt(');b=s.index('// The facts',a)
    s=s[:a]+'''bool ReadAt(const nx2link::Input* f, u64 at, void* to, std::size_t size) {
    try { f->read(at,to,size); return true; } catch (...) { return false; }
}

'''+s[b:]
    a=s.index('    std::FILE* f = std::fopen');b=s.index('    u8 head[0x80];',a)
    s=s[:a]+'''    try {
    const nx2link::Input input{std::filesystem::u8path(path)};
    nx2link::inspect(input); // SHA-256 + bounds, including metadata bounds.
    const auto* f = &input;

'''+s[b:]
    s=s.replace('    return true;\n}\n\n} // namespace Nup','    return true;\n    } catch (const std::exception& e) { error=e.what(); return false; }\n}\n\n} // namespace Nup')
    (out/n).write_text(s,encoding='utf-8',newline='\n')
    # Prefer Switch 2 / higher program index (04...001) over Switch 1 / Program 0 (01... / 04...000) in multi-program NUPs.
    patch(n,
'''    for (const Package& pk : packages) {
        if (pk.kind == 0 && !game) {
            game = &pk;
        } else if (pk.kind == 1) {
            ++out.updates;
            if (!update || pk.version > update->version) {
                update = &pk;
            }
        } else if (pk.kind == 2) {
            ++out.addons;
        }
    }
    if (!game && !update) {
        error = "it has no game in it (only added content)";
        return false;
    }
    const Package* newest = update ? update : game;''',
'''    const auto pkg_rank = [](u64 tid) -> u32 {
        return (static_cast<u32>((tid >> 56) == 0x04) << 4) | (tid ? static_cast<u32>(tid & 0xFu) : 0u);
    };
    for (const Package& pk : packages) {
        const u32 pr = pkg_rank(pk.title);
        if (pk.kind == 0) {
            if (!game || pr > pkg_rank(game->title)) {
                game = &pk;
            }
        } else if (pk.kind == 1) {
            ++out.updates;
            if (!update || (pr != pkg_rank(update->title) ? pr > pkg_rank(update->title) : pk.version > update->version)) {
                update = &pk;
            }
        } else if (pk.kind == 2) {
            ++out.addons;
        }
    }
    if (!game && !update) {
        error = "it has no game in it (only added content)";
        return false;
    }
    const Package* newest = (update && (!game || pkg_rank(update->title) >= pkg_rank(game->title))) ? update : game;''')
    n='menu/source/library.h'
    for before,after in [('"nx2-flow"','"FluFiNX2"'),('"/nx2-flow"','"/switch/flufinx2"'),('"/nx2-flow/games"','"/switch/flufinx2/input"'),('"/nx2-flow/covers"','"/switch/flufinx2/covers"'),('"/nx2-flow/cache"','"/switch/flufinx2/cache"'),('"/nx2-flow/menu.cfg"','"/switch/flufinx2/menu.cfg"'),('"/switch/nx2-flow/nx2-flow.nro"','"/switch/flufinx2/flufinx2.nro"'),('"/switch/nx2-flow/nx2-game.nro"','"/switch/flufinx2/.runtime/flufinx2-game.nro"'),('std::uint64_t size{};','std::uint64_t size{};\n    std::size_t parts{};\n    std::string format{"nup"};\n    bool is_switch1{};\n    std::string update_path;\n    std::string update_version;\n    std::vector<std::string> dlc_paths;')]: patch(n,before,after)
    n='menu/source/library.cpp'
    patch(n,'#include "nup.h"','#include "nup.h"\n#include "nx2link/i18n.hpp"\n#include "nx2link/input.hpp"\n#include "nx2link/sw1_container.hpp"')
    patch(n,'"/library.txt"','"/library_v2.txt"')
    patch(n,'    ListFolders(games_folder, &files);','''    auto folders = ListFolders(games_folder, &files);
    for (const auto& name: folders) {
        if (nx2link::detect_container_kind(name) != nx2link::ContainerKind::Unknown) {
            files.push_back(name);
        } else if (!name.empty() && name[0] != '.') {
            std::vector<std::string> subfiles;
            const auto subfolders = ListFolders(games_folder + "/" + name, &subfiles);
            for (const auto& sf : subfiles)
                if (nx2link::detect_container_kind(sf) != nx2link::ContainerKind::Unknown)
                    files.push_back(name + "/" + sf);
            for (const auto& sd : subfolders)
                if (nx2link::detect_container_kind(sd) != nx2link::ContainerKind::Unknown)
                    files.push_back(name + "/" + sd);
        }
    }''')
    patch(n,'            game.title = file.substr(0, file.size() - 4); // (the file\'s own name, without ".nup")',
'''            const auto slash = file.rfind('/');
            const std::string base_name = slash == std::string::npos ? file : file.substr(slash + 1);
            game.title = base_name.size() > 4 ? base_name.substr(0, base_name.size() - 4) : base_name;''')
    patch(n,'    for (const std::string& file : files) {\n        if (!EndsWith(file, ".nup")) {\n            continue;\n        }','    nx2link::KeySet prod_keys;\n    bool keys_loaded = false, keys_ok = false;\n    std::string keys_path, keys_error;\n    for (const std::string& file : files) {\n        const auto ckind = nx2link::detect_container_kind(file);\n        if (ckind == nx2link::ContainerKind::Unknown) {\n            continue;\n        }')
    patch(n,'        const auto it = known.find(game.path);\n        if (it != known.end() && it->second[1] == size_text && it->second[2] == time_text) {',
'''        const auto it = known.find(game.path);
        const bool sw1_needs_rescan = ckind != nx2link::ContainerKind::Nup && it != known.end() &&
                                      (it->second[3].empty() || !Exists(std::string{kCache} + "/" + it->second[3] + ".jpg"));
        if (it != known.end() && !sw1_needs_rescan && it->second[1] == size_text && it->second[2] == time_text) {''')
    patch(n,'        game.size = static_cast<std::uint64_t>(st.st_size);\n        game.mtime = static_cast<std::int64_t>(st.st_mtime);', '''        try {
            game.format = ckind == nx2link::ContainerKind::Nsp ? "nsp" : (ckind == nx2link::ContainerKind::Nsz ? "nsz" : (ckind == nx2link::ContainerKind::Xci ? "xci" : "nup"));
            game.is_switch1 = ckind != nx2link::ContainerKind::Nup;
            nx2link::Input input{std::filesystem::u8path(OnCard(game.path))};
            game.size=input.size();game.parts=input.parts().size();
            std::uint64_t fingerprint=1469598103934665603ull;
            for (const auto& part: input.parts()) {
                struct stat ps{};
                if (stat(part.path.string().c_str(),&ps)) throw std::runtime_error(nx2link::tr("Parte inacessível","Part inaccessible","Parte inaccesible"));
                for (auto value: {part.size,static_cast<std::uint64_t>(ps.st_mtime)}) {
                    for (unsigned i=0;i<8;++i) {fingerprint^=(value>>(8*i))&255;fingerprint*=1099511628211ull;}
                }
            }
            game.mtime=static_cast<std::int64_t>(fingerprint & 0x7fffffffffffffffull);
        } catch (const std::exception& e) {
            game.error=e.what(); game.title=file; games.push_back(std::move(game)); continue;
        }''')
    patch(n,'            game.error = k[8];\n        } else {\n            changed = true;\n            Nup::Info info;\n            std::string error;\n            if (Nup::Read(OnCard(game.path), info, error)) {',
'''            game.error = k[8];
            if (game.title_id != 0) game.is_switch1 = (game.title_id >> 56) == 0x01;
        } else if (ckind != nx2link::ContainerKind::Nup) {
            changed = true;
            if (!keys_loaded) {
                keys_loaded = true;
                keys_ok = nx2link::load_default_prod_keys(CardRoot(), prod_keys, keys_path, keys_error);
            }
            if (!keys_ok) {
                game.error = keys_error;
            } else {
                nx2link::Sw1Metadata meta;
                std::string error;
                try {
                    nx2link::Input input{std::filesystem::u8path(OnCard(game.path))};
                    if (nx2link::read_sw1_metadata(input, prod_keys, meta, error)) {
                        game.title_id = meta.base_title_id ? meta.base_title_id : meta.title_id;
                        if (game.title_id) game.id = Hex16(game.title_id);
                        game.is_switch1 = meta.platform == nx2link::PlatformKind::Switch1 || (meta.platform == nx2link::PlatformKind::Unknown);
                        game.title = Flat(meta.title);
                        game.publisher = Flat(meta.publisher);
                        game.version = Flat(meta.display_version);
                        if (meta.is_update) game.note = "update";
                        else if (meta.is_dlc) game.note = "dlc";
                        if (!meta.icon.empty() && !game.id.empty()) {
                            MakeFolders(kCache);
                            if (std::FILE* out = std::fopen(OnCard(std::string{kCache} + "/" + game.id + ".jpg").c_str(), "wb")) {
                                std::fwrite(meta.icon.data(), 1, meta.icon.size(), out);
                                std::fclose(out);
                            }
                        }
                    } else {
                        game.error = error;
                    }
                } catch (const std::exception& e) {
                    game.error = e.what();
                }
            }
        } else {
            changed = true;
            Nup::Info info;
            std::string error;
            if (Nup::Read(OnCard(game.path), info, error)) {
                game.is_switch1 = (info.title_id >> 56) == 0x01;''')
    patch(n,'    std::sort(games.begin(), games.end(), [](const Game& a, const Game& b) {',
'''    // Pair Switch 1 update NSPs (note == "update") with their base game by base Title ID,
    // and hide standalone update/DLC entries from the main library grid.
    struct Sw1Upd { std::string path; std::string version; std::uint64_t size{}; };
    std::map<std::string, Sw1Upd> sw1_updates;
    for (const auto& g : games) {
        if (g.is_switch1 && g.format != "nup" && g.note == "update" && !g.id.empty()) {
            const std::string low_id = Lower(g.id);
            auto it = sw1_updates.find(low_id);
            if (it == sw1_updates.end() || g.size > it->second.size) {
                sw1_updates[low_id] = {g.path, g.version, g.size};
            }
        }
    }
    // Their DLC packages too (note == "dlc"; the id read is the DLC's with its index digits cleared, the game's 0x1000 lower),
    // every one: the menu extracts the newest of each DLC (N Launcher).
    std::map<std::string, std::vector<std::string>> sw1_dlcs;
    for (const auto& g : games) {
        if (g.is_switch1 && g.format != "nup" && g.note == "dlc" && !g.id.empty()) {
            const std::uint64_t dlc_base = std::strtoull(g.id.c_str(), nullptr, 16);
            if (dlc_base <= 0x1000) continue;
            char app[20];
            std::snprintf(app, sizeof app, "%016llx", static_cast<unsigned long long>(dlc_base - 0x1000));
            sw1_dlcs[app].push_back(g.path);
        }
    }
    games.erase(std::remove_if(games.begin(), games.end(), [](const Game& g) {
        return g.is_switch1 && g.format != "nup" && (g.note == "update" || g.note == "dlc");
    }), games.end());
    for (auto& g : games) {
        if (g.is_switch1 && !g.id.empty()) {
            auto it = sw1_updates.find(Lower(g.id));
            if (it != sw1_updates.end()) {
                g.update_path = it->second.path;
                g.update_version = it->second.version;
            }
            auto dit = sw1_dlcs.find(Lower(g.id));
            if (dit != sw1_dlcs.end()) g.dlc_paths = dit->second;
        }
    }
    // Also include already-extracted Switch 1 games under kHome/<tid>/game/ even if the original NSP/XCI/NSZ was deleted.
    for (const std::string& sub : ListFolders(kHome)) {
        if (sub.size() != 16) continue;
        bool hex = true;
        for (char c : sub) hex = hex && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
        if (!hex) continue;
        const std::string low_id = Lower(sub);
        bool seen = false;
        for (const auto& existing : games) if (Lower(existing.id) == low_id) { seen = true; break; }
        if (seen) continue;
        nx2link::Sw1ExtractInfo ex;
        const std::filesystem::path gdir = std::filesystem::u8path(OnCard(std::string{kHome} + "/" + sub + "/game"));
        if (!nx2link::read_extracted_sw1_info(gdir, ex)) continue;
        Game g;
        g.id = low_id;
        g.title_id = ex.title_id;
        g.is_switch1 = true;
        g.format = "sw1";
        g.file = low_id;
        g.path = "";
        g.title = !ex.title.empty() ? Flat(ex.title) : low_id;
        g.publisher = Flat(ex.publisher);
        g.version = Flat(ex.version);
        auto uit = sw1_updates.find(low_id);
        if (uit != sw1_updates.end()) {
            g.update_path = uit->second.path;
            g.update_version = uit->second.version;
        }
        auto dit = sw1_dlcs.find(low_id);
        if (dit != sw1_dlcs.end()) g.dlc_paths = dit->second;
        std::error_code ec;
        const auto rbin = gdir / "romfs.bin";
        if (std::filesystem::is_regular_file(rbin, ec)) g.size = std::filesystem::file_size(rbin, ec);
        const std::string cached_icon = OnCard(std::string{kCache} + "/" + low_id + ".jpg");
        if (!std::filesystem::exists(std::filesystem::u8path(cached_icon), ec) && std::filesystem::is_regular_file(gdir / "icon.jpg", ec)) {
            MakeFolders(kCache);
            std::filesystem::copy_file(gdir / "icon.jpg", std::filesystem::u8path(cached_icon), ec);
        }
        games.push_back(std::move(g));
    }
    std::sort(games.begin(), games.end(), [](const Game& a, const Game& b) {''')
    # Required by runtime_error on all supported compilers.
    patch(n,'#include <cstring>','#include <cstring>\n#include <cstdlib>\n#include <stdexcept>')
    patch(n,'            mkdir(OnCard(card_path.substr(0, at)).c_str(), 0777);','            std::error_code ec; std::filesystem::create_directory(std::filesystem::u8path(OnCard(card_path.substr(0, at))),ec);')
    # Native UTF-8 paths on SD, wide paths on Windows. C stat/opendir use the Windows ANSI codepage.
    p=out/n;s=p.read_text(encoding='utf-8')
    a=s.index('    struct stat st;',s.index('bool Exists('));b=s.index('\nvoid MakeFolders',a)
    s=s[:a]+'''    std::error_code ec;return std::filesystem::exists(std::filesystem::u8path(OnCard(card_path)),ec);
}
bool IsFolder(const std::string& card_path) {
    std::error_code ec;return std::filesystem::is_directory(std::filesystem::u8path(OnCard(card_path.empty()?"/":card_path)),ec);
}
'''+s[b:]
    a=s.index('    DIR* dir = opendir');b=s.index('    const auto by_name',a)
    s=s[:a]+'''    std::error_code ec;
    for (std::filesystem::directory_iterator it(std::filesystem::u8path(base),ec),end;!ec && it!=end;it.increment(ec)) {
        const auto name=it->path().filename().u8string();
        if (it->is_directory(ec)) folders.push_back(name);
        else if (files && it->is_regular_file(ec)) files->push_back(name);
    }
'''+s[b:]
    a=s.index('        struct stat st;',s.index('std::vector<Game> ScanGames'));b=s.index('        try {',a)
    s=s[:a]+s[b:]
    a=s.index('                struct stat ps{}');b=s.index('                    for (unsigned',a)
    s=s[:a]+'''                const auto modified=std::filesystem::last_write_time(part.path).time_since_epoch().count();
                for (auto value: {part.size,static_cast<std::uint64_t>(modified)}) {
'''+s[b:]
    p.write_text(s,encoding='utf-8',newline='\n')
    from runtime_patches import patch_runtime
    patch_runtime(out)
    print('Verified nx2-flow sources; generated split-aware menu/runtime in build/flow.')
    return out

if __name__=='__main__':prepare()
