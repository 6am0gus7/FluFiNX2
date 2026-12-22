// SPDX-License-Identifier: GPL-2.0-or-later
#include "nx2link/sw1_compat.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void w32(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
    buf[off + 0] = uint8_t(v & 0xFF);
    buf[off + 1] = uint8_t((v >> 8) & 0xFF);
    buf[off + 2] = uint8_t((v >> 16) & 0xFF);
    buf[off + 3] = uint8_t((v >> 24) & 0xFF);
}

void w64(std::vector<uint8_t>& buf, size_t off, uint64_t v) {
    w32(buf, off, uint32_t(v & 0xFFFFFFFFu));
    w32(buf, off + 4, uint32_t(v >> 32));
}

// Synthesizes a contiguous RX/R/RW module image with valid MOD0, dynamic table,
// module name at ro+0x10, and one R_AARCH64_RELATIVE relocation entry.
struct SyntheticModule {
    std::vector<uint8_t> image;
    uint64_t text_size{0x1000};
    uint64_t ro_size{0x1000};
    uint64_t data_size{0x1000}; // includes data (0x800) + bss (0x800)
};

SyntheticModule make_module(const char* name, uint8_t salt, bool relocated) {
    SyntheticModule m;
    m.image.assign(m.text_size + m.ro_size + m.data_size, 0);

    // .text: MOD0 offset at +4
    const uint32_t mod0 = 0x100;
    w32(m.image, 0, 0x14000004u); // dummy branch
    w32(m.image, 4, mod0);
    m.image[0x20] = salt; // distinct code byte so each module gets a unique build_id

    const uint32_t dyn_off = uint32_t(m.text_size + 0x200);
    const uint32_t bss_start = uint32_t(m.text_size + m.ro_size + 0x800);
    const uint32_t bss_end = uint32_t(m.text_size + m.ro_size + m.data_size);
    std::memcpy(m.image.data() + mod0, "MOD0", 4);
    w32(m.image, mod0 + 4, dyn_off - mod0);
    w32(m.image, mod0 + 8, bss_start - mod0);
    w32(m.image, mod0 + 12, bss_end - mod0);

    // .rodata: module name at +0x10 (u32 len, ascii name)
    const size_t ro = m.text_size;
    const uint32_t nlen = uint32_t(std::strlen(name));
    w32(m.image, ro + 0x10, nlen);
    std::memcpy(m.image.data() + ro + 0x14, name, nlen);

    const uint64_t symtab = ro + 0x400;
    const uint64_t strtab = ro + 0x500;
    const uint64_t strsz = 0x40;
    const uint64_t rela = ro + 0x600;
    const uint64_t relasz = 24;
    const uint64_t reloc_slot = m.text_size + m.ro_size + 0x40;

    // One R_AARCH64_RELATIVE (0x403) entry targeting reloc_slot in .data
    w64(m.image, rela + 0, reloc_slot);
    w64(m.image, rela + 8, 0x403u);
    w64(m.image, rela + 16, 0x1234u);
    if (relocated) w64(m.image, reloc_slot, 0x0000000080001234ull);

    // Dynamic entries at dyn_off: DT_STRTAB(5), DT_SYMTAB(6), DT_RELA(7), DT_RELASZ(8), DT_STRSZ(10), DT_NULL(0)
    size_t d = dyn_off;
    auto push_dyn = [&](uint64_t tag, uint64_t val) {
        w64(m.image, d, tag);
        w64(m.image, d + 8, val);
        d += 16;
    };
    push_dyn(5, strtab);
    push_dyn(6, symtab);
    push_dyn(7, rela);
    push_dyn(8, relasz);
    push_dyn(10, strsz);
    push_dyn(0, 0);

    return m;
}

void append_pieces(std::vector<nx2link::CompatPiece>& out, const SyntheticModule& m, uint64_t& addr) {
    const uint8_t* base = m.image.data();
    out.push_back({base, addr, m.text_size, 1 | 4, 3});
    addr += m.text_size;
    out.push_back({base + m.text_size, addr, m.ro_size, 1, 3});
    addr += m.ro_size;
    out.push_back({base + m.text_size + m.ro_size, addr, m.data_size, 1 | 2, 4});
    addr += m.data_size;
    addr += 0x10000; // gap between modules
}

} // namespace

int main(int argc, char** argv) {
    assert(argc == 2);
    namespace fs = std::filesystem;
    const fs::path root = fs::u8path(argv[1]);

    // 1. Missing compat modules (e.g., Switch 2 host) must fail cleanly.
    {
        std::vector<nx2link::CompatPiece> empty;
        std::string err;
        assert(!nx2link::extract_compat_from_pieces(empty, root / "missing_compat", nullptr, err, true));
        assert(!err.empty());
        assert(!nx2link::compat_dir_valid(root / "missing_compat"));
    }

    // 2. Relocated compat module must be refused without creating output directory.
    {
        auto m0 = make_module("nnCompatTrampoline", 0x11, false);
        auto m1 = make_module("nnCompatThin", 0x22, true);
        auto m2 = make_module("nnCompat", 0x33, false);
        std::vector<nx2link::CompatPiece> pieces;
        uint64_t addr = 0x10000000ull;
        append_pieces(pieces, m0, addr);
        append_pieces(pieces, m1, addr);
        append_pieces(pieces, m2, addr);
        std::string err;
        assert(!nx2link::extract_compat_from_pieces(pieces, root / "reloc_compat", nullptr, err, true));
        assert(err.find("already started") != std::string::npos);
        assert(!fs::exists(root / "reloc_compat"));
    }

    // 3. Clean extraction writes raw NSO0 compat0..2.nso, verifies SHA-256 readback and distinct Build IDs.
    const fs::path card = root / "card";
    const fs::path compat_dir = card / "switch/n-launcher/compat";
    {
        auto m0 = make_module("nnCompatTrampoline", 0xA1, false);
        auto m1 = make_module("nnCompatThin", 0xB2, false);
        auto m2 = make_module("nnCompat", 0xC3, false);
        std::vector<nx2link::CompatPiece> pieces;
        uint64_t addr = 0x20000000ull;
        append_pieces(pieces, m0, addr);
        append_pieces(pieces, m1, addr);
        append_pieces(pieces, m2, addr);

        int steps = 0;
        std::string err;
        assert(nx2link::extract_compat_from_pieces(
            pieces, compat_dir,
            [&](const std::string&, double frac) {
                assert(frac >= 0.0 && frac <= 1.0);
                ++steps;
            },
            err, true));
        assert(err.empty());
        assert(steps >= 3);
        assert(nx2link::compat_dir_valid(compat_dir));
        for (int i = 0; i < 3; ++i) {
            nx2link::CompatFileInfo info{};
            assert(nx2link::inspect_compat_file(compat_dir / ("compat" + std::to_string(i) + ".nso"), info));
            assert(!info.compressed);
            assert(info.nso_size == 0x100 + 0x1000 + 0x1000 + 0x800);
        }
        assert(nx2link::find_compat_dir(card.string()) == (card.string() + "/switch/n-launcher/compat"));
    }

    // 4. Duplicate Build IDs or truncated NSO must be rejected by compat_dir_valid.
    {
        const fs::path dup = root / "dup_compat";
        fs::create_directories(dup);
        fs::copy_file(compat_dir / "compat0.nso", dup / "compat0.nso");
        fs::copy_file(compat_dir / "compat0.nso", dup / "compat1.nso");
        fs::copy_file(compat_dir / "compat2.nso", dup / "compat2.nso");
        assert(!nx2link::compat_dir_valid(dup));

        const fs::path trunc = root / "trunc_compat";
        fs::create_directories(trunc);
        fs::copy_file(compat_dir / "compat0.nso", trunc / "compat0.nso");
        fs::copy_file(compat_dir / "compat1.nso", trunc / "compat1.nso");
        {
            std::ofstream out(trunc / "compat2.nso", std::ios::binary);
            out.write("NSO0", 4);
            std::vector<char> z(0xFC, 0);
            out.write(z.data(), std::streamsize(z.size()));
            // Truncated before segment payload
        }
        // Zero-length segments in all-zero header have identical zero build ID, or corrupt segment check:
        // write a non-zero text_size that exceeds file_size.
        {
            std::fstream f(trunc / "compat2.nso", std::ios::in | std::ios::out | std::ios::binary);
            f.seekp(0x10);
            uint32_t off = 0x100;
            f.write(reinterpret_cast<const char*>(&off), 4);
            f.seekp(0x60);
            uint32_t big = 0x2000;
            f.write(reinterpret_cast<const char*>(&big), 4);
        }
        assert(!nx2link::compat_dir_valid(trunc));
    }

    // 5. Fallback search order: /nx2-flow/compat is found when /switch/n-launcher/compat is absent.
    {
        const fs::path card2 = root / "card2";
        const fs::path fallback = card2 / "nx2-flow/compat";
        fs::create_directories(fallback);
        for (int i = 0; i < 3; ++i) {
            const std::string f = "compat" + std::to_string(i) + ".nso";
            fs::copy_file(compat_dir / f, fallback / f);
        }
        assert(nx2link::find_compat_dir(card2.string()) == (card2.string() + "/nx2-flow/compat"));
    }

    // 6. CLI argument formatting and injection rejection.
    {
        nx2link::Sw1DirectArgs a{};
        a.loader = "sdmc:/switch/n-launcher/.runtime/n-launcher-sw1.nro";
        a.game_path = "sdmc:/Games/Game.nsp";
        a.menu = "sdmc:/switch/n-launcher/n-launcher.nro";
        a.keys_path = "sdmc:/switch/prod.keys";
        a.update_path = "sdmc:/Games/Update.nsp";
        a.compat_dir = "sdmc:/switch/n-launcher/compat";
        a.game_lang = "es-419";
        a.console_mode = "docked";
        a.dlc_off = true;
        const std::string formatted = nx2link::format_sw1_direct_arguments(a);
        assert(formatted.find("\"sdmc:/switch/n-launcher/.runtime/n-launcher-sw1.nro\"") == 0);
        assert(formatted.find("\"keys=sdmc:/switch/prod.keys\"") != std::string::npos);
        assert(formatted.find("\"update=sdmc:/Games/Update.nsp\"") != std::string::npos);
        assert(formatted.find("\"compat=sdmc:/switch/n-launcher/compat\"") != std::string::npos);
        assert(formatted.find("dlc=off") != std::string::npos);
        assert(formatted.find("lang=es-419") != std::string::npos);
        assert(formatted.find("mode=docked") != std::string::npos);

        // Precedence: per-game setting always prevails over global setting.
        assert(nx2link::resolve_sw1_console_mode("", "") == "");
        assert(nx2link::resolve_sw1_console_mode("", "docked") == "docked");
        assert(nx2link::resolve_sw1_console_mode("", "handheld") == "handheld");
        assert(nx2link::resolve_sw1_console_mode("handheld", "docked") == "handheld");
        assert(nx2link::resolve_sw1_console_mode("docked", "handheld") == "docked");
        assert(nx2link::resolve_sw1_console_mode("system", "docked") == "system");
        assert(nx2link::resolve_sw1_console_mode("auto", "handheld") == "system");

        a.console_mode = "evil;rm";
        assert(nx2link::format_sw1_direct_arguments(a).find("mode=") == std::string::npos);
        a.console_mode = "system";
        assert(nx2link::format_sw1_direct_arguments(a).find("mode=system") != std::string::npos);

        a.updates_off = true;
        const std::string no_upd = nx2link::format_sw1_direct_arguments(a);
        assert(no_upd.find("updates=off") != std::string::npos);
        assert(no_upd.find("update=") == std::string::npos);

        bool threw = false;
        a.game_path = "sdmc:/Games/Bad\"Name.nsp";
        try {
            (void)nx2link::format_sw1_direct_arguments(a);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        assert(threw);
    }

    std::cout << "PASS: Switch 1 compat extraction, raw NSO0 verification, fallback lookup and Direct CLI arguments\n";
    return 0;
}
