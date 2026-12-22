// SPDX-License-Identifier: GPL-2.0-or-later
#include "nx2link/sw1_compat.hpp"
#include "nx2link/stream_hash.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>

#ifdef __SWITCH2__
#include <switch.h>
#endif

extern "C" {
#include "compat_core.h"

void sha_begin(Sha* s) {
#ifdef __SWITCH2__
    static_assert(sizeof(Sha256Context) <= sizeof(Sha::opaque));
    sha256ContextCreate(reinterpret_cast<Sha256Context*>(s->opaque));
#else
    static_assert(sizeof(nx2link::StreamHash) <= sizeof(Sha::opaque));
    new (s->opaque) nx2link::StreamHash();
#endif
}

void sha_add(Sha* s, const void* p, size_t n) {
#ifdef __SWITCH2__
    sha256ContextUpdate(reinterpret_cast<Sha256Context*>(s->opaque), p, n);
#else
    reinterpret_cast<nx2link::StreamHash*>(s->opaque)->update(p, n);
#endif
}

void sha_end(Sha* s, u8 out[32]) {
#ifdef __SWITCH2__
    sha256ContextGetHash(reinterpret_cast<Sha256Context*>(s->opaque), out);
#else
    auto digest = reinterpret_cast<nx2link::StreamHash*>(s->opaque)->finish();
    std::memcpy(out, digest.data(), 32);
#endif
}
} // extern "C"

namespace nx2link {
namespace {

constexpr uint64_t kMaxCompatSize = 512ull << 20;

uint32_t read_u32_le(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

bool valid_raw_nso_header(const uint8_t h[0x100], uint64_t file_size) {
    if (file_size < 0x100 || file_size > kMaxCompatSize) return false;
    if (std::memcmp(h, "NSO0", 4) != 0) return false;
    for (int s = 0; s < 3; ++s) {
        const uint64_t file_off = read_u32_le(h + 0x10 + s * 0x10);
        const uint64_t seg_size = read_u32_le(h + 0x60 + s * 4);
        if (file_off > file_size || seg_size > file_size - file_off) return false;
    }
    return true;
}

bool write_and_verify_raw_nso(const Module& m, const std::filesystem::path& path,
                              const std::function<void(double)>& on_prog, std::string& error) {
    uint8_t hdr[0x100];
    compat_header(&m, hdr);
    const uint64_t body = m.data_off + m.data_size;
    const uint64_t total = 0x100 + body;
    if (total < 0x100 || total > kMaxCompatSize || body > m.readable) {
        error = "Invalid compat module layout";
        return false;
    }

    const std::string pstr = path.string();
    std::FILE* out = std::fopen(pstr.c_str(), "wb");
    if (!out) {
        error = "Could not open " + pstr + " for writing";
        return false;
    }

    Sha write_sha{};
    sha_begin(&write_sha);
    bool ok = std::fwrite(hdr, 1, sizeof hdr, out) == sizeof hdr;
    sha_add(&write_sha, hdr, sizeof hdr);

    constexpr uint64_t kChunk = 1u << 20;
    for (uint64_t off = 0; ok && off < body;) {
        const uint64_t take = std::min<uint64_t>(kChunk, body - off);
        if (std::fwrite(m.base + off, 1, size_t(take), out) != size_t(take)) {
            ok = false;
            break;
        }
        sha_add(&write_sha, m.base + off, size_t(take));
        off += take;
        if (on_prog) on_prog(0.5 * (double(off) / double(body ? body : 1)));
    }
    if (std::fclose(out) != 0) ok = false;
    if (!ok) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        error = "Failed writing " + path.filename().string() + " (check free space on SD card)";
        return false;
    }

    uint8_t expected_sha[32]{};
    sha_end(&write_sha, expected_sha);

    // Read back whole file to verify SD write integrity before publishing.
    std::FILE* in = std::fopen(pstr.c_str(), "rb");
    if (!in) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        error = "Could not reopen " + path.filename().string() + " for verification";
        return false;
    }
    Sha read_sha{};
    sha_begin(&read_sha);
    std::vector<uint8_t> buf(256u << 10);
    uint64_t seen = 0;
    while (true) {
        const size_t got = std::fread(buf.data(), 1, buf.size(), in);
        if (got > 0) {
            sha_add(&read_sha, buf.data(), got);
            seen += got;
            if (on_prog) on_prog(0.5 + 0.5 * (double(seen) / double(total)));
        }
        if (got < buf.size()) {
            if (std::ferror(in)) ok = false;
            break;
        }
    }
    std::fclose(in);

    uint8_t actual_sha[32]{};
    sha_end(&read_sha, actual_sha);
    if (!ok || seen != total || std::memcmp(actual_sha, expected_sha, 32) != 0) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        error = path.filename().string() + " failed read-back verification";
        return false;
    }
    return true;
}

void remove_dir_quiet(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec) || ec) return;
    if (std::filesystem::is_directory(p, ec) && !ec) {
        std::vector<std::filesystem::path> kids;
        for (auto it = std::filesystem::directory_iterator(p, ec);
             !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            kids.push_back(it->path());
        }
        for (const auto& k : kids) remove_dir_quiet(k);
    }
    std::filesystem::remove(p, ec);
}

bool valid_arg_value(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c < 32 || c == 127 || c == '"' || c == '\\') return false;
    }
    return true;
}

} // namespace

bool inspect_compat_file(const std::filesystem::path& path, CompatFileInfo& out) {
    out = {};
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return false;
    const uint64_t fsize = std::filesystem::file_size(path, ec);
    if (ec || fsize < 0x100 || fsize > kMaxCompatSize) return false;

    const std::string pstr = path.string();
    std::FILE* f = std::fopen(pstr.c_str(), "rb");
    if (!f) return false;
    uint8_t hdr[0x100]{};
    const size_t got = std::fread(hdr, 1, sizeof hdr, f);
    std::fclose(f);
    if (got < sizeof hdr) return false;

    if (std::memcmp(hdr, "NSO0", 4) == 0) {
        if (!valid_raw_nso_header(hdr, fsize)) return false;
        std::memcpy(out.build_id.data(), hdr + 0x40, 32);
        out.nso_size = fsize;
        out.compressed = false;
        return true;
    }

    uint8_t bid[32]{};
    u64 nso_size = 0;
    if (compat_look(pstr.c_str(), bid, &nso_size) != 0) return false;
    if (nso_size < 0x100 || nso_size > kMaxCompatSize) return false;
    std::memcpy(out.build_id.data(), bid, 32);
    out.nso_size = nso_size;
    out.compressed = true;
    return true;
}

bool compat_dir_valid(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec) return false;
    std::array<std::array<uint8_t, 32>, COMPAT_MODULES> ids{};
    for (int i = 0; i < COMPAT_MODULES; ++i) {
        const std::string stem = "compat" + std::to_string(i);
        CompatFileInfo info{};
        const bool ok = inspect_compat_file(dir / (stem + ".nso"), info) ||
                        inspect_compat_file(dir / (stem + ".nso.zst"), info);
        if (!ok) return false;
        ids[i] = info.build_id;
        for (int j = 0; j < i; ++j) {
            if (ids[i] == ids[j]) return false;
        }
    }
    return true;
}

std::string find_compat_dir(const std::string& card_root) {
    const std::string base = (!card_root.empty() && card_root.back() == '/')
                                 ? card_root.substr(0, card_root.size() - 1)
                                 : card_root;
    const std::string candidates[4] = {
        base + "/switch/flufinx2/compat",
        base + "/switch/n-launcher/compat",
        base + "/nx2-flow/compat",
        base + "/switch/nx2-brerun/compat",
    };
    for (const auto& c : candidates) {
        if (compat_dir_valid(std::filesystem::u8path(c))) return c;
    }
    return {};
}

bool extract_compat_from_pieces(const std::vector<CompatPiece>& pieces,
                                const std::filesystem::path& dest_dir,
                                const CompatProgress& progress,
                                std::string& error,
                                bool english) {
    std::vector<Piece> raw;
    raw.reserve(pieces.size());
    for (const auto& p : pieces) {
        raw.push_back(Piece{p.data, p.addr, p.size, p.perm, p.kind});
    }

    Module mods[COMPAT_MODULES]{};
    char why[256]{};
    const int found = compat_find(raw.data(), static_cast<u32>(raw.size()), mods, why, sizeof why);
    if (found != COMPAT_MODULES) {
        error = english
                    ? "Switch 1 compatibility modules were not found in this host process.\n\n"
                      "For first-time setup, close the current game, hold R while launching an installed original Switch 1 game to open hbmenu, then open FluFiNX2 and try Direct again."
                    : "Os módulos de compatibilidade do Switch 1 não foram encontrados neste processo host.\n\n"
                      "Para a configuração inicial, feche o jogo atual, segure R ao abrir um jogo original de Switch 1 instalado para entrar no hbmenu, abra o FluFiNX2 e tente Direct novamente.";
        if (why[0]) error += std::string("\n(") + why + ")";
        return false;
    }

    for (int i = 0; i < COMPAT_MODULES; ++i) {
        if (mods[i].relocated) {
            error = english
                        ? "The host game has already started using the Switch 1 compatibility modules.\n\n"
                          "Close it (HOME, X), launch it again holding R, and try Direct again."
                        : "O jogo host já começou a usar os módulos de compatibilidade do Switch 1.\n\n"
                          "Feche-o (HOME, X), abra-o novamente segurando R e tente Direct novamente.";
            return false;
        }
    }

    std::error_code ec;
    if (dest_dir.has_parent_path()) {
        std::filesystem::create_directories(dest_dir.parent_path(), ec);
    }
    const std::filesystem::path staging = dest_dir.string() + ".tmp";
    remove_dir_quiet(staging);
    std::filesystem::create_directories(staging, ec);
    if (ec) {
        error = english ? "Could not create staging directory for compat modules."
                        : "Não foi possível criar a pasta temporária dos módulos compat.";
        return false;
    }

    for (int i = 0; i < COMPAT_MODULES; ++i) {
        const std::string fname = "compat" + std::to_string(i) + ".nso";
        const std::string step = (english ? "Extracting " : "Extraindo ") + std::string(compat_names[i]) + "…";
        if (progress) progress(step, double(i) / double(COMPAT_MODULES));
        std::string werr;
        if (!write_and_verify_raw_nso(
                mods[i], staging / fname,
                [&](double sub) {
                    if (progress) progress(step, (double(i) + sub) / double(COMPAT_MODULES));
                },
                werr)) {
            remove_dir_quiet(staging);
            error = werr;
            return false;
        }
    }

    if (!compat_dir_valid(staging)) {
        remove_dir_quiet(staging);
        error = english ? "Extracted compat modules failed final validation."
                        : "Os módulos compat extraídos falharam na verificação final.";
        return false;
    }

    // Publish atomically; preserve any pre-existing incomplete directory by moving it aside only if needed.
    if (std::filesystem::exists(dest_dir, ec) && !ec) {
        remove_dir_quiet(dest_dir);
    }
    std::filesystem::rename(staging, dest_dir, ec);
    if (ec || !compat_dir_valid(dest_dir)) {
        remove_dir_quiet(staging);
        error = english ? "Could not publish compat modules on SD card."
                        : "Não foi possível salvar os módulos compat no cartão SD.";
        return false;
    }

    if (progress) progress(english ? "Switch 1 compat modules ready." : "Módulos compat do Switch 1 prontos.", 1.0);
    return true;
}

bool ensure_compat_modules(const std::string& card_root,
                           std::string& out_dir,
                           const CompatProgress& progress,
                           std::string& error,
                           bool english) {
    out_dir = find_compat_dir(card_root);
    if (!out_dir.empty()) return true;

#ifdef __SWITCH2__
    std::vector<CompatPiece> pieces;
    pieces.reserve(256);
    u64 at = 0;
    for (int rounds = 0; rounds < 100000; ++rounds) {
        MemoryInfo mi{};
        u32 pi = 0;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at))) break;
        const u32 type = mi.type & 0xFFu;
        if ((type == MemType_CodeStatic || type == MemType_CodeMutable) && pieces.size() < 256) {
            pieces.push_back(CompatPiece{
                reinterpret_cast<const uint8_t*>(mi.addr),
                mi.addr,
                mi.size,
                mi.perm & 7u,
                type,
            });
        }
        const u64 next = mi.addr + mi.size;
        if (next <= at) break;
        at = next;
    }
    const std::string base = (!card_root.empty() && card_root.back() == '/')
                                 ? card_root.substr(0, card_root.size() - 1)
                                 : card_root;
    const std::string dest = base + "/switch/flufinx2/compat";
    if (!extract_compat_from_pieces(pieces, std::filesystem::u8path(dest), progress, error, english)) {
        return false;
    }
    out_dir = dest;
    return true;
#else
    (void)progress;
    error = english ? "Switch 1 compat modules not found."
                    : "Módulos compat do Switch 1 não encontrados.";
    return false;
#endif
}

std::string resolve_sw1_console_mode(const std::string& per_game_mode, const std::string& global_mode) {
    if (per_game_mode == "docked" || per_game_mode == "handheld") return per_game_mode;
    if (per_game_mode == "system" || per_game_mode == "auto") return "system";
    if (global_mode == "docked" || global_mode == "handheld") return global_mode;
    return {};
}

std::string format_sw1_direct_arguments(const Sw1DirectArgs& req) {
    if (!valid_arg_value(req.loader) || !valid_arg_value(req.game_path) || !valid_arg_value(req.menu)) {
        throw std::runtime_error("Invalid Switch 1 Direct launch path");
    }
    std::string args = "\"" + req.loader + "\" \"" + req.game_path + "\" \"menu=" + req.menu + "\" \"by=FluFiNX2\"";
    if (!req.keys_path.empty()) {
        if (!valid_arg_value(req.keys_path)) throw std::runtime_error("Invalid prod.keys path");
        args += " \"keys=" + req.keys_path + "\"";
    }
    if (!req.compat_dir.empty()) {
        if (!valid_arg_value(req.compat_dir)) throw std::runtime_error("Invalid compat directory path");
        args += " \"compat=" + req.compat_dir + "\"";
    }
    if (req.updates_off) {
        args += " updates=off";
    } else if (!req.update_path.empty()) {
        if (!valid_arg_value(req.update_path)) throw std::runtime_error("Invalid update path");
        args += " \"update=" + req.update_path + "\"";
    }
    if (req.dlc_off) {
        args += " dlc=off";
    }
    if (!req.game_lang.empty() && req.game_lang.size() <= 7 &&
        req.game_lang.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-") ==
            std::string::npos) {
        args += " lang=" + req.game_lang;
    }
    if (req.console_mode == "docked" || req.console_mode == "handheld" || req.console_mode == "system") {
        args += " mode=" + req.console_mode;
    }
    return args;
}

} // namespace nx2link
