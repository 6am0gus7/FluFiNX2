// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace nx2link {

struct CompatPiece {
    const uint8_t* data{};
    uint64_t addr{};
    uint64_t size{};
    uint32_t perm{}; // bit 0=R, 1=W, 2=X
    uint32_t kind{};
};

struct CompatFileInfo {
    std::array<uint8_t, 32> build_id{};
    uint64_t nso_size{};
    bool compressed{};
};

using CompatProgress = std::function<void(const std::string&, double)>;

// Inspects a single compat module file: accepts raw uncompressed NSO0 (.nso)
// or Zstandard-compressed NSO0 (.nso.zst). Returns true if valid.
bool inspect_compat_file(const std::filesystem::path& path, CompatFileInfo& out);

// Returns true iff dir contains valid compat0, compat1, compat2 (.nso or .nso.zst)
// with three distinct build IDs.
bool compat_dir_valid(const std::filesystem::path& dir);

// Searches standard compat folders under card_root ("sdmc:" on console):
//   1. <card_root>/switch/flufinx2/compat
//   2. <card_root>/switch/n-launcher/compat
//   3. <card_root>/nx2-flow/compat
//   4. <card_root>/switch/nx2-brerun/compat
// Returns the first complete valid directory (in card-root form), or empty string.
std::string find_compat_dir(const std::string& card_root);

// Extracts compat0..2 from memory pieces into dest_dir as verified raw NSO0 files
// (Alternative 1: compat0.nso, compat1.nso, compat2.nso) via atomic staging rename.
bool extract_compat_from_pieces(const std::vector<CompatPiece>& pieces,
                                const std::filesystem::path& dest_dir,
                                const CompatProgress& progress,
                                std::string& error,
                                bool english = true);

// Ensures compat0..2 exist on card_root; reuses an existing complete set if found,
// otherwise (on Switch 2) scans process memory via svcQueryMemory and extracts them
// to <card_root>/switch/flufinx2/compat.
bool ensure_compat_modules(const std::string& card_root,
                           std::string& out_dir,
                           const CompatProgress& progress,
                           std::string& error,
                           bool english = true);

struct Sw1DirectArgs {
    std::string loader;       // sdmc:/switch/flufinx2/.runtime/flufinx2-sw1.nro
    std::string game_path;    // sdmc:/.../Game.nsp (file or split folder) or prepared game folder
    std::string menu;         // sdmc:/switch/flufinx2/flufinx2.nro
    std::string keys_path;    // optional explicit prod.keys path
    std::string update_path;  // optional explicit update NSP path (file or split folder)
    std::string compat_dir;   // sdmc:/switch/flufinx2/compat (or reused compat dir)
    std::string game_lang;    // optional language code (e.g. es-419, pt-BR)
    std::string console_mode; // optional: "docked", "handheld", or "system"
    bool updates_off{};
    bool dlc_off{};
};

// Resolves effective Switch 1 Direct console mode: per-game setting prevails over global.
// Returns "docked", "handheld", "system" (explicit per-game console default), or "" (inherit default).
std::string resolve_sw1_console_mode(const std::string& per_game_mode, const std::string& global_mode);

// Formats argv string for envSetNextLoad(loader, args), rejecting unsafe characters.
std::string format_sw1_direct_arguments(const Sw1DirectArgs& req);

} // namespace nx2link
