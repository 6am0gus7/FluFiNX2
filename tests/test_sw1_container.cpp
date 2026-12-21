// SPDX-License-Identifier: MIT
#include "nx2link/sw1_container.hpp"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

using namespace nx2link;
namespace fs = std::filesystem;

namespace {

void wr32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
}
void wr64(uint8_t* p, uint64_t v) { wr32(p, uint32_t(v)); wr32(p + 4, uint32_t(v >> 32)); }

void aes128_xts_encrypt(const uint8_t key[32], uint64_t start_sector, uint8_t* data, size_t size) {
    constexpr size_t kSector = 0x200;
    for (size_t off = 0; off + kSector <= size; off += kSector, ++start_sector) {
        uint8_t tweak[16]{};
        for (int i = 0; i < 8; ++i) tweak[8 + i] = uint8_t(start_sector >> (56 - i * 8));
        aes128_ecb_encrypt_block(key + 16, tweak, tweak);
        for (size_t b = 0; b < kSector; b += 16) {
            uint8_t buf[16];
            for (int i = 0; i < 16; ++i) buf[i] = data[off + b + i] ^ tweak[i];
            aes128_ecb_encrypt_block(key, buf, buf);
            for (int i = 0; i < 16; ++i) data[off + b + i] = buf[i] ^ tweak[i];
            uint8_t carry = 0;
            for (int i = 0; i < 16; ++i) {
                uint8_t next = (tweak[i] >> 7) & 1;
                tweak[i] = uint8_t((tweak[i] << 1) | carry);
                carry = next;
            }
            if (carry) tweak[0] ^= 0x87;
        }
    }
}

std::vector<uint8_t> make_synthetic_control_nca(const uint8_t header_key[32], const uint8_t kak0[16],
                                                uint64_t title_id, const std::string& title, const std::string& version) {
    const uint8_t body_key[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    // Build minimal RomFS containing control.nacp (0x4000) and icon_AmericanEnglish.dat (128 bytes)
    std::vector<uint8_t> nacp(0x4000, 0);
    std::memcpy(nacp.data(), title.c_str(), title.size());
    std::memcpy(nacp.data() + 0x200, "Synthetic Studio", 16);
    std::memcpy(nacp.data() + 0x3060, version.c_str(), version.size());
    std::vector<uint8_t> icon(128, 0xAA);
    icon[0] = 0xFF; icon[1] = 0xD8; icon[2] = 0xFF;

    // File metadata table: two entries
    std::vector<uint8_t> fmeta;
    auto add_file = [&](const std::string& name, uint64_t off, uint64_t sz) {
        size_t base = fmeta.size();
        size_t rec = (0x20 + name.size() + 3) & ~size_t(3);
        fmeta.resize(base + rec, 0);
        wr64(fmeta.data() + base + 0x08, off);
        wr64(fmeta.data() + base + 0x10, sz);
        wr32(fmeta.data() + base + 0x1C, uint32_t(name.size()));
        std::memcpy(fmeta.data() + base + 0x20, name.data(), name.size());
    };
    add_file("control.nacp", 0, nacp.size());
    add_file("icon_AmericanEnglish.dat", nacp.size(), icon.size());

    std::vector<uint8_t> romfs(0x50 + fmeta.size() + nacp.size() + icon.size(), 0);
    wr64(romfs.data() + 0x00, 0x50);
    wr64(romfs.data() + 0x38, 0x50);
    wr64(romfs.data() + 0x40, fmeta.size());
    wr64(romfs.data() + 0x48, 0x50 + fmeta.size());
    std::memcpy(romfs.data() + 0x50, fmeta.data(), fmeta.size());
    std::memcpy(romfs.data() + 0x50 + fmeta.size(), nacp.data(), nacp.size());
    std::memcpy(romfs.data() + 0x50 + fmeta.size() + nacp.size(), icon.data(), icon.size());
    size_t romfs_aligned = (romfs.size() + 0x1FF) & ~size_t(0x1FF);
    romfs.resize(romfs_aligned, 0);

    // NCA: 0xC00 header + RomFS at 0xC00 (media_start = 6)
    std::vector<uint8_t> nca(0xC00 + romfs.size(), 0);
    std::memcpy(nca.data() + 0x200, "NCA3", 4);
    nca[0x205] = 2; // Control
    nca[0x206] = 0; // key_gen 0
    wr64(nca.data() + 0x210, title_id);
    wr32(nca.data() + 0x240, 6); // media_start = 0xC00 / 0x200
    wr32(nca.data() + 0x244, uint32_t((0xC00 + romfs.size()) / 0x200));
    aes128_ecb_encrypt_block(kak0, body_key, nca.data() + 0x320);

    uint8_t* fsh = nca.data() + 0x400;
    fsh[2] = 0; // RomFS
    fsh[4] = 3; // CTR
    std::memcpy(fsh + 0x08, "IVFC", 4);
    wr64(fsh + 0x90, 0); // level 5 data offset = 0
    wr64(fsh + 0x98, romfs.size());
    uint8_t upper_ctr[8] = {0x11,0x22,0x33,0x44,0x00,0x00,0x00,0x01};
    std::memcpy(fsh + 0x140, upper_ctr, 8);

    // Encrypt RomFS with CTR
    uint8_t iv[16]{};
    for (int i = 0; i < 8; ++i) iv[i] = upper_ctr[7 - i];
    uint64_t blk = 0xC00 >> 4;
    for (int i = 0; i < 8; ++i) iv[8 + i] = uint8_t(blk >> (56 - i * 8));
    aes128_ctr_crypt(body_key, iv, romfs.data(), romfs.size());
    std::memcpy(nca.data() + 0xC00, romfs.data(), romfs.size());

    // Encrypt NCA header with XTS
    aes128_xts_encrypt(header_key, 0, nca.data(), 0xC00);
    return nca;
}

// A DLC's data NCA (PublicData, content type 5): one RomFS section of `data` (whole 0x200 blocks), CTR-encrypted.
std::vector<uint8_t> make_synthetic_aoc_nca(const uint8_t header_key[32], const uint8_t kak0[16], uint64_t aoc_id,
                                            std::vector<uint8_t> data, const uint8_t* compression = nullptr) {
    const uint8_t body_key[16] = {9,8,7,6,5,4,3,2,1,0,1,2,3,4,5,6};
    const size_t size = data.size();
    data.resize((data.size() + 0x1FF) & ~size_t(0x1FF), 0);
    std::vector<uint8_t> nca(0xC00 + data.size(), 0);
    std::memcpy(nca.data() + 0x200, "NCA3", 4);
    nca[0x205] = 5;
    wr64(nca.data() + 0x210, aoc_id);
    wr32(nca.data() + 0x240, 6);
    wr32(nca.data() + 0x244, uint32_t((0xC00 + data.size()) / 0x200));
    aes128_ecb_encrypt_block(kak0, body_key, nca.data() + 0x320);
    uint8_t* fsh = nca.data() + 0x400;
    fsh[2] = 0, fsh[4] = 3;
    std::memcpy(fsh + 0x08, "IVFC", 4);
    wr64(fsh + 0x90, 0), wr64(fsh + 0x98, size);
    if (compression) std::memcpy(fsh + 0x178, compression, 0x20);  // (its compression layer: table offset, size, BKTR header)
    const uint8_t upper_ctr[8] = {0x55,0x66,0x77,0x88,0x00,0x00,0x00,0x02};
    std::memcpy(fsh + 0x140, upper_ctr, 8);
    uint8_t iv[16]{};
    for (int i = 0; i < 8; ++i) iv[i] = upper_ctr[7 - i];
    const uint64_t blk = 0xC00 >> 4;
    for (int i = 0; i < 8; ++i) iv[8 + i] = uint8_t(blk >> (56 - i * 8));
    aes128_ctr_crypt(body_key, iv, data.data(), data.size());
    std::memcpy(nca.data() + 0xC00, data.data(), data.size());
    aes128_xts_encrypt(header_key, 0, nca.data(), 0xC00);
    return nca;
}

// A meta NCA (content type 1) of the title tid: a PFS0 section holding "<tid>.cnmt" with its id and version.
std::vector<uint8_t> make_synthetic_meta_nca(const uint8_t header_key[32], const uint8_t kak0[16], uint64_t tid, uint32_t version) {
    const uint8_t body_key[16] = {3,1,4,1,5,9,2,6,5,3,5,8,9,7,9,3};
    std::vector<uint8_t> cnmt(0x20, 0);
    wr64(cnmt.data(), tid), wr32(cnmt.data() + 8, version);
    const std::string name = "Application_0000000000000000.cnmt";
    const size_t str_sz = (name.size() + 1 + 15) & ~size_t(15);
    std::vector<uint8_t> pfs(0x10 + 0x18 + str_sz + cnmt.size(), 0);
    std::memcpy(pfs.data(), "PFS0", 4);
    wr32(pfs.data() + 4, 1), wr32(pfs.data() + 8, uint32_t(str_sz));
    wr64(pfs.data() + 0x10, 0), wr64(pfs.data() + 0x18, cnmt.size()), wr32(pfs.data() + 0x20, 0);
    std::memcpy(pfs.data() + 0x28, name.data(), name.size());
    std::memcpy(pfs.data() + 0x28 + str_sz, cnmt.data(), cnmt.size());
    const size_t size = pfs.size();
    pfs.resize((pfs.size() + 0x1FF) & ~size_t(0x1FF), 0);
    std::vector<uint8_t> nca(0xC00 + pfs.size(), 0);
    std::memcpy(nca.data() + 0x200, "NCA3", 4);
    nca[0x205] = 1;
    wr64(nca.data() + 0x210, tid);
    wr32(nca.data() + 0x240, 6);
    wr32(nca.data() + 0x244, uint32_t((0xC00 + pfs.size()) / 0x200));
    aes128_ecb_encrypt_block(kak0, body_key, nca.data() + 0x320);
    uint8_t* fsh = nca.data() + 0x400;
    fsh[2] = 1, fsh[4] = 3;
    wr64(fsh + 0x40, 0), wr64(fsh + 0x48, size);
    const uint8_t upper_ctr[8] = {0x12,0x34,0x56,0x78,0x00,0x00,0x00,0x01};
    std::memcpy(fsh + 0x140, upper_ctr, 8);
    uint8_t iv[16]{};
    for (int i = 0; i < 8; ++i) iv[i] = upper_ctr[7 - i];
    const uint64_t blk = 0xC00 >> 4;
    for (int i = 0; i < 8; ++i) iv[8 + i] = uint8_t(blk >> (56 - i * 8));
    aes128_ctr_crypt(body_key, iv, pfs.data(), pfs.size());
    std::memcpy(nca.data() + 0xC00, pfs.data(), pfs.size());
    aes128_xts_encrypt(header_key, 0, nca.data(), 0xC00);
    return nca;
}

// A PFS0 of two files.
std::vector<uint8_t> wrap_pfs0_two(const std::string& a, const std::vector<uint8_t>& da, const std::string& b,
                                   const std::vector<uint8_t>& db) {
    const size_t str_sz = (a.size() + 1 + b.size() + 1 + 15) & ~size_t(15);
    std::vector<uint8_t> out(0x10 + 2 * 0x18 + str_sz + da.size() + db.size(), 0);
    std::memcpy(out.data(), "PFS0", 4);
    wr32(out.data() + 4, 2), wr32(out.data() + 8, uint32_t(str_sz));
    wr64(out.data() + 0x10, 0), wr64(out.data() + 0x18, da.size()), wr32(out.data() + 0x20, 0);
    wr64(out.data() + 0x28, da.size()), wr64(out.data() + 0x30, db.size()), wr32(out.data() + 0x38, uint32_t(a.size() + 1));
    std::memcpy(out.data() + 0x40, a.data(), a.size());
    std::memcpy(out.data() + 0x40 + a.size() + 1, b.data(), b.size());
    std::memcpy(out.data() + 0x40 + str_sz, da.data(), da.size());
    std::memcpy(out.data() + 0x40 + str_sz + da.size(), db.data(), db.size());
    return out;
}

std::vector<uint8_t> wrap_pfs0(const std::string& name, const std::vector<uint8_t>& blob) {
    size_t str_sz = (name.size() + 1 + 15) & ~size_t(15);
    std::vector<uint8_t> out(0x10 + 0x18 + str_sz + blob.size(), 0);
    std::memcpy(out.data(), "PFS0", 4);
    wr32(out.data() + 4, 1);
    wr32(out.data() + 8, uint32_t(str_sz));
    wr64(out.data() + 0x10, 0);
    wr64(out.data() + 0x18, blob.size());
    wr32(out.data() + 0x20, 0);
    std::memcpy(out.data() + 0x28, name.data(), name.size());
    std::memcpy(out.data() + 0x28 + str_sz, blob.data(), blob.size());
    return out;
}

#ifdef NX2_PC_TOOL
std::vector<uint8_t> wrap_pfs0_many(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    size_t str_raw = 0;
    size_t data_total = 0;
    for (const auto& [name, data] : files) {
        str_raw += name.size() + 1;
        data_total += data.size();
    }
    const size_t str_sz = (str_raw + 15) & ~size_t(15);
    const size_t hdr_sz = 0x10 + files.size() * 0x18 + str_sz;
    std::vector<uint8_t> out(hdr_sz + data_total, 0);
    std::memcpy(out.data(), "PFS0", 4);
    wr32(out.data() + 4, uint32_t(files.size()));
    wr32(out.data() + 8, uint32_t(str_sz));
    size_t str_off = 0;
    size_t data_off = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        const auto& [name, data] = files[i];
        uint8_t* ent = out.data() + 0x10 + i * 0x18;
        wr64(ent, data_off);
        wr64(ent + 8, data.size());
        wr32(ent + 16, uint32_t(str_off));
        std::memcpy(out.data() + 0x10 + files.size() * 0x18 + str_off, name.data(), name.size());
        std::memcpy(out.data() + hdr_sz + data_off, data.data(), data.size());
        str_off += name.size() + 1;
        data_off += data.size();
    }
    return out;
}

std::vector<uint8_t> make_synthetic_npdm(uint64_t tid, uint64_t content_owner_id = 0) {
    // META (0x80) + ACI0 (0x40 + FAH)
    const uint32_t fah_sz = content_owner_id ? 40u : 28u;
    const uint32_t aci_sz = 0x40u + fah_sz;
    std::vector<uint8_t> npdm(0x80u + aci_sz, 0);
    std::memcpy(npdm.data(), "META", 4);
    npdm[0x0C] = 0x07; // 64-bit, 39-bit aspace
    wr32(npdm.data() + 0x70, 0x80);
    wr32(npdm.data() + 0x74, aci_sz);
    uint8_t* aci = npdm.data() + 0x80;
    std::memcpy(aci, "ACI0", 4);
    wr64(aci + 0x10, tid);
    wr32(aci + 0x20, 0x40);
    wr32(aci + 0x24, fah_sz);
    uint8_t* fah = aci + 0x40;
    wr32(fah, 1); // FAH version
    if (content_owner_id) {
        wr32(fah + 12, 28); // content_owner offset
        wr32(fah + 16, 12); // content_owner size (u32 count + u64 id)
        wr32(fah + 28, 1);
        wr64(fah + 32, content_owner_id);
    }
    return npdm;
}

std::vector<uint8_t> make_synthetic_flat_romfs(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    // Root directory entry (0x18 bytes) + flat file entries at root + data starting at 0x200
    std::vector<uint8_t> dir_tbl(0x18, 0);
    wr32(dir_tbl.data() + 0, 0);
    wr32(dir_tbl.data() + 4, 0xFFFFFFFFu);
    wr32(dir_tbl.data() + 8, 0xFFFFFFFFu);
    wr32(dir_tbl.data() + 12, files.empty() ? 0xFFFFFFFFu : 0u);
    wr32(dir_tbl.data() + 16, 0xFFFFFFFFu);
    wr32(dir_tbl.data() + 20, 0);

    std::vector<uint8_t> file_tbl;
    std::vector<uint8_t> data;
    for (size_t i = 0; i < files.size(); ++i) {
        const auto& [name, content] = files[i];
        const size_t entry_sz = 0x20 + ((name.size() + 3) & ~size_t(3));
        const size_t off = file_tbl.size();
        file_tbl.resize(off + entry_sz, 0);
        const uint32_t next_off = (i + 1 < files.size()) ? uint32_t(off + entry_sz) : 0xFFFFFFFFu;
        wr32(file_tbl.data() + off + 0, 0); // parent = root
        wr32(file_tbl.data() + off + 4, next_off);
        wr64(file_tbl.data() + off + 8, data.size());
        wr64(file_tbl.data() + off + 16, content.size());
        wr32(file_tbl.data() + off + 24, 0xFFFFFFFFu);
        wr32(file_tbl.data() + off + 28, uint32_t(name.size()));
        std::memcpy(file_tbl.data() + off + 0x20, name.data(), name.size());
        data.insert(data.end(), content.begin(), content.end());
        while (data.size() & 0xF) data.push_back(0);
    }

    const uint64_t data_off = 0x200;
    const uint64_t dir_off = data_off + data.size();
    const uint64_t file_off = dir_off + dir_tbl.size();
    std::vector<uint8_t> out(static_cast<size_t>(file_off + file_tbl.size()), 0);
    wr64(out.data() + 0x00, 0x50);
    wr64(out.data() + 0x18, dir_off);
    wr64(out.data() + 0x20, dir_tbl.size());
    wr64(out.data() + 0x38, file_off);
    wr64(out.data() + 0x40, file_tbl.size());
    wr64(out.data() + 0x48, data_off);
    if (!data.empty()) std::memcpy(out.data() + data_off, data.data(), data.size());
    std::memcpy(out.data() + dir_off, dir_tbl.data(), dir_tbl.size());
    if (!file_tbl.empty()) std::memcpy(out.data() + file_off, file_tbl.data(), file_tbl.size());
    return out;
}

std::vector<uint8_t> make_synthetic_program_nca(const uint8_t header_key[32], const uint8_t kak0[16],
                                                uint64_t title_id, uint32_t content_index,
                                                const std::vector<uint8_t>& main_bytes,
                                                const std::vector<uint8_t>& romfs_bytes,
                                                uint64_t content_owner_id = 0) {
    const uint8_t body_key[16] = {2,4,6,8,10,12,14,16,1,3,5,7,9,11,13,15};
    std::vector<uint8_t> npdm = make_synthetic_npdm(title_id, content_owner_id);
    std::vector<uint8_t> exefs = wrap_pfs0_two("main", main_bytes, "main.npdm", npdm);
    const size_t exefs_raw = exefs.size();
    exefs.resize((exefs.size() + 0x1FF) & ~size_t(0x1FF), 0);

    std::vector<uint8_t> romfs = romfs_bytes;
    const size_t romfs_raw = romfs.size();
    romfs.resize((romfs.size() + 0x1FF) & ~size_t(0x1FF), 0);

    const uint64_t sec0_base = 0xC00;
    const uint64_t sec1_base = sec0_base + exefs.size();
    std::vector<uint8_t> nca(sec1_base + romfs.size(), 0);
    std::memcpy(nca.data() + 0x200, "NCA3", 4);
    nca[0x205] = 0; // Program
    nca[0x206] = 0;
    wr64(nca.data() + 0x210, title_id);
    wr32(nca.data() + 0x218, content_index);
    wr32(nca.data() + 0x240, uint32_t(sec0_base / 0x200));
    wr32(nca.data() + 0x244, uint32_t(sec1_base / 0x200));
    wr32(nca.data() + 0x250, uint32_t(sec1_base / 0x200));
    wr32(nca.data() + 0x254, uint32_t((sec1_base + romfs.size()) / 0x200));
    aes128_ecb_encrypt_block(kak0, body_key, nca.data() + 0x320);

    uint8_t* fsh0 = nca.data() + 0x400;
    fsh0[2] = 1; // PFS0 (ExeFS)
    fsh0[4] = 3; // CTR
    wr64(fsh0 + 0x40, 0);
    wr64(fsh0 + 0x48, exefs_raw);
    const uint8_t upper_ctr0[8] = {0x01,0x02,0x03,0x04,0x00,0x00,0x00,0x01};
    std::memcpy(fsh0 + 0x140, upper_ctr0, 8);

    uint8_t* fsh1 = nca.data() + 0x600;
    fsh1[2] = 0; // RomFS
    fsh1[4] = 3; // CTR
    std::memcpy(fsh1 + 0x08, "IVFC", 4);
    wr64(fsh1 + 0x90, 0);
    wr64(fsh1 + 0x98, romfs_raw);
    const uint8_t upper_ctr1[8] = {0x05,0x06,0x07,0x08,0x00,0x00,0x00,0x02};
    std::memcpy(fsh1 + 0x140, upper_ctr1, 8);

    auto enc_sec = [&](std::vector<uint8_t>& buf, uint64_t base, const uint8_t uctr[8]) {
        uint8_t iv[16]{};
        for (int i = 0; i < 8; ++i) iv[i] = uctr[7 - i];
        const uint64_t blk = base >> 4;
        for (int i = 0; i < 8; ++i) iv[8 + i] = uint8_t(blk >> (56 - i * 8));
        aes128_ctr_crypt(body_key, iv, buf.data(), buf.size());
        std::memcpy(nca.data() + base, buf.data(), buf.size());
    };
    enc_sec(exefs, sec0_base, upper_ctr0);
    enc_sec(romfs, sec1_base, upper_ctr1);
    aes128_xts_encrypt(header_key, 0, nca.data(), 0xC00);
    return nca;
}
#endif

std::vector<uint8_t> wrap_hfs0(const std::string& name, const std::vector<uint8_t>& blob) {
    size_t str_sz = (name.size() + 1 + 15) & ~size_t(15);
    std::vector<uint8_t> out(0x10 + 0x40 + str_sz + blob.size(), 0);
    std::memcpy(out.data(), "HFS0", 4);
    wr32(out.data() + 4, 1);
    wr32(out.data() + 8, uint32_t(str_sz));
    wr64(out.data() + 0x10, 0);
    wr64(out.data() + 0x18, blob.size());
    wr32(out.data() + 0x20, 0);
    std::memcpy(out.data() + 0x50, name.data(), name.size());
    std::memcpy(out.data() + 0x50 + str_sz, blob.data(), blob.size());
    return out;
}

std::vector<uint8_t> wrap_xci(const std::string& nca_name, const std::vector<uint8_t>& nca) {
    auto secure = wrap_hfs0(nca_name, nca);
    auto root_hfs = wrap_hfs0("secure", secure);
    std::vector<uint8_t> xci(0x200 + root_hfs.size(), 0);
    std::memcpy(xci.data() + 0x100, "HEAD", 4);
    wr64(xci.data() + 0x130, 0x200);
    wr64(xci.data() + 0x138, root_hfs.size());
    std::memcpy(xci.data() + 0x200, root_hfs.data(), root_hfs.size());
    return xci;
}

void write_bytes(const fs::path& p, const uint8_t* data, size_t n) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data), std::streamsize(n));
    assert(bool(f));
}

} // namespace

int main(int argc, char** argv) {
    assert(argc == 2);
    const fs::path root = fs::path(argv[1]);
    fs::create_directories(root);

    // 1) NIST FIPS-197 AES-128 test vector
    const uint8_t nist_key[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f};
    const uint8_t nist_pt[16]  = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    const uint8_t nist_ct[16]  = {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
    uint8_t enc[16]{}, dec[16]{};
    aes128_ecb_encrypt_block(nist_key, nist_pt, enc);
    assert(std::memcmp(enc, nist_ct, 16) == 0);
    aes128_ecb_decrypt_block(nist_key, enc, dec);
    assert(std::memcmp(dec, nist_pt, 16) == 0);

    // 2) prod.keys loading
    const uint8_t hkey[32] = {
        0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f,
        0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f
    };
    const uint8_t kak0[16] = {0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f};
    const fs::path keys_file = root / "switch" / "prod.keys";
    fs::create_directories(keys_file.parent_path());
    {
        std::ofstream kf(keys_file);
        kf << "# Synthetic test keys\n";
        kf << "header_key = 101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f\n";
        kf << "key_area_key_application_00 = 303132333435363738393a3b3c3d3e3f\n";
    }
    KeySet keys;
    std::string found, err;
    assert(load_default_prod_keys(root.string(), keys, found, err));
    assert(found == "/switch/prod.keys" && keys.has_header_key && keys.kak_app.count(0) == 1);

    // 3) Single NSP (Switch 1)
    auto nca = make_synthetic_control_nca(hkey, kak0, 0x0100123456780000ull, "Switch 1 Synthetic Quest", "1.2.3");
    auto nsp = wrap_pfs0("control.nca", nca);
    const fs::path nsp_path = root / "test.nsp";
    write_bytes(nsp_path, nsp.data(), nsp.size());
    Sw1Metadata m1;
    assert(read_sw1_metadata(Input(nsp_path), keys, m1, err));
    assert(m1.container == ContainerKind::Nsp && m1.platform == PlatformKind::Switch1);
    assert(m1.base_title_id == 0x0100123456780000ull && m1.title == "Switch 1 Synthetic Quest" && m1.display_version == "1.2.3");
    assert(m1.icon.size() == 128 && m1.icon[0] == 0xFF && m1.icon[1] == 0xD8);

    // 4) Split NSP folder (00, 01, 02)
    const fs::path split_dir = root / "split_game.nsp";
    size_t c1 = nsp.size() / 3, c2 = nsp.size() / 3;
    write_bytes(split_dir / "00", nsp.data(), c1);
    write_bytes(split_dir / "01", nsp.data() + c1, c2);
    write_bytes(split_dir / "02", nsp.data() + c1 + c2, nsp.size() - c1 - c2);
    Sw1Metadata m2;
    Input split_in(split_dir);
    assert(split_in.parts().size() == 3);
    assert(read_sw1_metadata(split_in, keys, m2, err));
    assert(m2.title == "Switch 1 Synthetic Quest" && m2.platform == PlatformKind::Switch1);

    // 5) Single XCI (Switch 1)
    auto xci = wrap_xci("control.nca", nca);
    const fs::path xci_path = root / "card.xci";
    write_bytes(xci_path, xci.data(), xci.size());
    Sw1Metadata m3;
    assert(read_sw1_metadata(Input(xci_path), keys, m3, err));
    assert(m3.container == ContainerKind::Xci && m3.platform == PlatformKind::Switch1 && m3.title == "Switch 1 Synthetic Quest");

    // 6) Container & platform classification
    assert(detect_container_kind("Game.NSP") == ContainerKind::Nsp);
    assert(detect_container_kind("Game.xci") == ContainerKind::Xci);
    assert(detect_container_kind("Game.nup") == ContainerKind::Nup);
    assert(classify_title_id(0x0100000000010000ull) == PlatformKind::Switch1);
    assert(classify_title_id(0x040000B0196AA000ull) == PlatformKind::Switch2);

    // 7) PartedFile: a FAT32 romfs.bin folder of parts reads back as the same stream; no empty last part; part limit
    {
        std::vector<uint8_t> data(2500);
        for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 7 + 3);
        const fs::path image = root / "parted" / "romfs.bin";
        write_bytes(image, data.data(), 10);  // (an earlier single-file image there: replaced by the folder)
        PartedFile parts;
        assert(parts.open(image, 1000));
        for (size_t at = 0; at < data.size(); at += 333) assert(parts.write(data.data() + at, std::min<size_t>(333, data.size() - at)));
        assert(parts.close() && parts.parts() == 3);
        assert(fs::is_directory(image) && fs::file_size(image / "00") == 1000 && fs::file_size(image / "01") == 1000 &&
               fs::file_size(image / "02") == 500);
        Input back(image);
        assert(back.size() == data.size() && back.read(0, data.size()) == data);

        PartedFile exact;  // (a stream that fills its last part exactly opens no further, empty, part)
        assert(exact.open(image, 1250) && exact.write(data.data(), data.size()) && exact.close());
        assert(exact.parts() == 2 && !fs::exists(image / "02") && Input(image).read(0, data.size()) == data);

        PartedFile single;  // (part size 0: one file, replacing the folder, as on an exFAT card)
        assert(single.open(image, 0) && single.write(data.data(), data.size()) && single.close());
        assert(fs::is_regular_file(image) && fs::file_size(image) == data.size());

        PartedFile many;  // (kaiHEN reads at most 64 parts: a 65th is refused, not written)
        std::vector<uint8_t> ones(PartedFile::kMaxParts + 1, 1);
        assert(many.open(root / "parted" / "many", 1) && !many.write(ones.data(), ones.size()) && !many.close());
        assert(!fs::exists(root / "parted" / "many" / "64"));
    }

    // 8) DLC: its data NCA's RomFS written as a folder of parts with a marker, its index given; not again for the same NCA;
    // another game's refused; NCZ refused
    {
        const uint64_t app = 0x0100123456780000ull;
        std::vector<uint8_t> romfs(2600);
        for (size_t i = 0; i < romfs.size(); ++i) romfs[i] = uint8_t(i * 11 + 1);
        wr64(romfs.data(), 0x50);  // (a RomFS header's first word)
        const auto aoc_nca = make_synthetic_aoc_nca(hkey, kak0, app + 0x1000 + 2, romfs);
        const auto aoc_nsp = wrap_pfs0("0123456789abcdef0123456789abcdef.nca", aoc_nca);
        const fs::path aoc_path = root / "dlc.nsp";
        write_bytes(aoc_path, aoc_nsp.data(), aoc_nsp.size());
        Sw1Metadata dm;
        assert(read_sw1_metadata(Input(aoc_path), keys, dm, err) && dm.is_dlc && aoc_application_of(dm.title_id) == app);
        const fs::path aoc_dir = root / "aoc";
        uint32_t index = 0;
        std::string aerr;
        assert(extract_aoc_for_layered(Input(aoc_path), keys, aoc_dir, app, index, nullptr, aerr, 1024));
        assert(index == 2 && fs::is_directory(aoc_dir / "0002") && fs::exists(aoc_dir / "0002" / ".ok"));
        assert(fs::file_size(aoc_dir / "0002" / "00") == 1024 && fs::file_size(aoc_dir / "0002" / "02") == 552);
        std::vector<uint8_t> back;
        for (const char* part : {"00", "01", "02"}) {
            std::ifstream f(aoc_dir / "0002" / part, std::ios::binary);
            back.insert(back.end(), std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        }
        assert(back == romfs);
        const auto stamp = fs::last_write_time(aoc_dir / "0002" / "00");
        assert(extract_aoc_for_layered(Input(aoc_path), keys, aoc_dir, app, index, nullptr, aerr, 1024) && index == 2);
        assert(fs::last_write_time(aoc_dir / "0002" / "00") == stamp);  // (already extracted: not written again)
        assert(!extract_aoc_for_layered(Input(aoc_path), keys, aoc_dir, 0x0100999999990000ull, index, nullptr, aerr, 1024));
        assert(aerr == "Este DLC é de outro jogo");
        AocIdentity id;  // its identity, without extracting: no meta NCA, no version
        assert(read_aoc_identity(Input(aoc_path), keys, app, id, aerr) && id.index == 2 &&
               id.nca == "0123456789abcdef0123456789abcdef.nca" && id.version == 0);
        const auto meta_nca = make_synthetic_meta_nca(hkey, kak0, app + 0x1000 + 2, 0x20000);
        const auto with_meta = wrap_pfs0_two("0123456789abcdef0123456789abcdef.nca", aoc_nca, "fedcba9876543210fedcba9876543210.cnmt.nca", meta_nca);
        write_bytes(root / "dlc-v2.nsp", with_meta.data(), with_meta.size());
        assert(read_aoc_identity(Input(root / "dlc-v2.nsp"), keys, app, id, aerr) && id.index == 2 && id.version == 0x20000);
        const auto other_meta = make_synthetic_meta_nca(hkey, kak0, app + 0x1000 + 3, 0x30000);  // (another DLC's meta: not its version)
        const auto mismatched = wrap_pfs0_two("0123456789abcdef0123456789abcdef.nca", aoc_nca, "fedcba9876543210fedcba9876543210.cnmt.nca", other_meta);
        write_bytes(root / "dlc-x.nsp", mismatched.data(), mismatched.size());
        assert(read_aoc_identity(Input(root / "dlc-x.nsp"), keys, app, id, aerr) && id.version == 0);
        assert(!read_aoc_identity(Input(aoc_path), keys, 0x0100999999990000ull, id, aerr) && aerr == "Este DLC é de outro jogo");
        set_ui_lang(UiLang::En);
        assert(!read_aoc_identity(Input(aoc_path), keys, 0x0100999999990000ull, id, aerr) && aerr == "This DLC belongs to another game");
        set_ui_lang(UiLang::Es);
        assert(!read_aoc_identity(Input(aoc_path), keys, 0x0100999999990000ull, id, aerr) && aerr == "Este DLC pertenece a otro juego");
        Sw1ExtractInfo req_info;
        req_info.kind = 1;
        req_info.sys_res_mb = 64;
        req_info.save_size = 16u << 20;
        assert(format_sw1_donor_reqs(req_info, UiLang::En).find("Requires:") == 0);
        assert(format_sw1_donor_reqs(req_info, UiLang::Es).find("Requiere:") == 0);
        assert(format_sw1_donor_reqs(req_info, UiLang::Es).find("Guardado 16 MB") != std::string::npos);
        set_ui_lang(UiLang::Pt);
        {  // a DLC whose RomFS level is compressed (the NCA compression layer): stored, LZ4 and zero blocks, the table at its end
            std::vector<uint8_t> level(0x200, 0);
            for (int i = 0; i < 0x40; ++i) level[i] = uint8_t(0xA0 + i);  // block 0, stored: 0x40 bytes
            // block 1, LZ4: literals "ABCD", a match 4 back of 16 bytes, then the last literals "EFGHI" (25 bytes out)
            const uint8_t lz4[] = {0x4C, 'A', 'B', 'C', 'D', 0x04, 0x00, 0x50, 'E', 'F', 'G', 'H', 'I'};
            std::memcpy(level.data() + 0x40, lz4, sizeof lz4);
            const uint64_t table_at = 0x200, virtual_size = 0x80;
            std::vector<uint8_t> table(0x8000, 0);
            wr32(table.data() + 4, 1), wr64(table.data() + 8, virtual_size), wr64(table.data() + 0x10, 0);  // (its node: one set)
            uint8_t* set = table.data() + 0x4000;
            wr32(set + 4, 3), wr64(set + 8, virtual_size);
            const uint64_t virt[3] = {0, 0x40, 0x59}, phys[3] = {0, 0x40, 0};
            const uint8_t type[3] = {0, 3, 1};
            const uint32_t stored[3] = {0xFFFFFFFFu, uint32_t(sizeof lz4), 0};
            for (int k = 0; k < 3; ++k) {
                uint8_t* e = set + 0x10 + k * 0x18;
                wr64(e, virt[k]), wr64(e + 8, phys[k]), e[16] = type[k], wr32(e + 20, stored[k]);
            }
            level.insert(level.end(), table.begin(), table.end());
            uint8_t info[0x20]{};
            wr64(info, table_at), wr64(info + 8, table.size());
            std::memcpy(info + 0x10, "BKTR", 4), wr32(info + 0x14, 1), wr32(info + 0x18, 3);
            const auto packed_nca = make_synthetic_aoc_nca(hkey, kak0, app + 0x1000 + 5, level, info);
            const auto packed_nsp = wrap_pfs0("00112233445566778899aabbccddeeff.nca", packed_nca);
            write_bytes(root / "dlc-packed.nsp", packed_nsp.data(), packed_nsp.size());
            assert(extract_aoc_for_layered(Input(root / "dlc-packed.nsp"), keys, aoc_dir, app, index, nullptr, aerr, 1024));
            assert(index == 5);
            std::ifstream f(aoc_dir / "0005" / "00", std::ios::binary);
            const std::vector<uint8_t> got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            std::vector<uint8_t> want(level.begin(), level.begin() + 0x40);
            const std::string text = "ABCDABCDABCDABCDABCDEFGHI";
            want.insert(want.end(), text.begin(), text.end());
            want.resize(virtual_size, 0);
            assert(got == want);
        }
        const auto ncz_nsp = wrap_pfs0("0123456789abcdef0123456789abcdef.ncz", aoc_nca);
        write_bytes(root / "dlc.nsz", ncz_nsp.data(), ncz_nsp.size());
        assert(!extract_aoc_for_layered(Input(root / "dlc.nsz"), keys, root / "aoc2", app, index, nullptr, aerr, 1024));
        assert(!fs::exists(root / "aoc2" / "0002"));
    }

#ifdef NX2_PC_TOOL
    // 9) Multi-program Switch 1 NSP (PC Prep): .cnmt.xml ordering, distinct title_ids, targeted extraction
    {
        const uint64_t coll_tid = 0x0100998877660000ull;
        const std::vector<uint8_t> main0 = {'P','R','O','G','0','_','M','A','I','N'};
        const std::vector<uint8_t> main1 = {'P','R','O','G','1','_','M','A','I','N','_','E','X','T','R','A'};
        std::vector<uint8_t> romfs0(0x300, 0x11);
        wr64(romfs0.data(), 0x50);
        std::vector<uint8_t> romfs1(0x900, 0x22);
        wr64(romfs1.data(), 0x50);

        const auto p0_nca = make_synthetic_program_nca(hkey, kak0, coll_tid, 0, main0, romfs0);
        const auto p1_nca = make_synthetic_program_nca(hkey, kak0, coll_tid, 1, main1, romfs1);
        const auto c0_nca = make_synthetic_control_nca(hkey, kak0, coll_tid, "Synthetic Collection Alpha", "1.0.0");
        const auto c1_nca = make_synthetic_control_nca(hkey, kak0, coll_tid, "Synthetic Collection Beta", "2.0.0");

        const std::string cnmt_xml =
            "<ContentMeta>"
            "<Content><Type>Program</Type><Id>aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa</Id></Content>"
            "<Content><Type>Control</Type><Id>bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb</Id></Content>"
            "<Content><Type>Program</Type><Id>cccccccccccccccccccccccccccccccc</Id></Content>"
            "<Content><Type>Control</Type><Id>dddddddddddddddddddddddddddddddd</Id></Content>"
            "</ContentMeta>";
        const std::vector<uint8_t> xml_bytes(cnmt_xml.begin(), cnmt_xml.end());

        // Put Program 1 (larger) before Program 0 in the NSP to verify .cnmt.xml ordering + targeted selection
        const auto multi_nsp = wrap_pfs0_many({
            {"cccccccccccccccccccccccccccccccc.nca", p1_nca},
            {"dddddddddddddddddddddddddddddddd.nca", c1_nca},
            {"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.nca", p0_nca},
            {"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb.nca", c0_nca},
            {"00000000000000000000000000000000.cnmt.xml", xml_bytes},
        });
        const fs::path multi_path = root / "multi_collection.nsp";
        write_bytes(multi_path, multi_nsp.data(), multi_nsp.size());

        std::vector<Sw1ProgramEntry> progs;
        assert(list_sw1_programs(Input(multi_path), keys, progs, err));
        assert(progs.size() == 2);
        assert(progs[0].nca_name == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.nca");
        assert(progs[0].title_id == coll_tid);
        assert(progs[0].title == "Synthetic Collection Alpha");
        assert(progs[0].version == "1.0.0");
        assert(progs[0].icon.size() == 128);
        assert(progs[1].nca_name == "cccccccccccccccccccccccccccccccc.nca");
        assert(progs[1].title_id == coll_tid + 1);
        assert(progs[1].title == "Synthetic Collection Beta");
        assert(progs[1].version == "2.0.0");
        assert(progs[1].icon.size() == 128);

        set_host_large_file_support(true);
        // Extract smaller Program 0 explicitly
        set_host_target_program_nca(progs[0].nca_name, progs[0].title_id, progs[0].title,
                                    progs[0].publisher, progs[0].version, progs[0].icon);
        Sw1ExtractInfo ei0;
        const fs::path out0 = root / "multi_out_0";
        assert(extract_sw1_for_layered(Input(multi_path), keys, out0, ei0, nullptr, err, nullptr, true));
        assert(ei0.title_id == coll_tid && ei0.title == "Synthetic Collection Alpha" && ei0.version == "1.0.0");
        {
            std::ifstream f(out0 / "exefs" / "main", std::ios::binary);
            std::vector<uint8_t> got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            assert(got == main0);
            std::ifstream rf(out0 / "romfs.bin", std::ios::binary);
            std::vector<uint8_t> rgot((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
            assert(rgot == romfs0);
        }

        // Extract Program 1 explicitly
        set_host_target_program_nca(progs[1].nca_name, progs[1].title_id, progs[1].title,
                                    progs[1].publisher, progs[1].version, progs[1].icon);
        Sw1ExtractInfo ei1;
        const fs::path out1 = root / "multi_out_1";
        assert(extract_sw1_for_layered(Input(multi_path), keys, out1, ei1, nullptr, err, nullptr, true));
        assert(ei1.title_id == coll_tid + 1 && ei1.title == "Synthetic Collection Beta" && ei1.version == "2.0.0");
        {
            std::ifstream f(out1 / "exefs" / "main", std::ios::binary);
            std::vector<uint8_t> got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            assert(got == main1);
            std::ifstream rf(out1 / "romfs.bin", std::ios::binary);
            std::vector<uint8_t> rgot((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
            assert(rgot == romfs1);
        }
        clear_host_target_program_nca();
    }

    // 10) Multi-program shared Program 0 RomFS overlay extraction (rom0:/... assets)
    {
        const uint64_t coll_tid = 0x0100998877770000ull;
        const std::vector<uint8_t> p0_hed = {'H','E','D','_','D','A','T','A','_','0','1'};
        const std::vector<uint8_t> p0_pkg = {'P','K','G','_','P','A','Y','L','O','A','D','_','S','H','A','R','E','D'};
        const std::vector<uint8_t> p0_unused = {'M','O','V','I','E','_','U','N','U','S','E','D'};
        const std::vector<uint8_t> p0_conflict = {'P','0','_','C','O','N','F','L','I','C','T'};
        const std::vector<uint8_t> p1_conflict = {'P','1','_','O','W','N','_','F','I','L','E'};

        const auto romfs0 = make_synthetic_flat_romfs({
            {"SharedMenu.hed", p0_hed},
            {"SharedMenu.pkg", p0_pkg},
            {"UnusedBig.mp4", p0_unused},
            {"Conflict.bin", p0_conflict},
        });
        const auto romfs1 = make_synthetic_flat_romfs({
            {"Conflict.bin", p1_conflict},
            {"Game1.pkg", {'G','A','M','E','1'}},
        });

        const std::string main0_s = "PROG0_LAUNCHER";
        // Program 1 references rom0:/SharedMenu (matches .hed and .pkg) but NOT UnusedBig.mp4
        static const char main1_raw[] = "PROG1\0rom0:/SharedMenu\0rom:/Game1\0_ZN2nn2fs8MountRomEPKciPvm\0";
        const std::vector<uint8_t> main0(main0_s.begin(), main0_s.end());
        const std::vector<uint8_t> main1(main1_raw, main1_raw + sizeof(main1_raw) - 1);

        const auto p0_nca = make_synthetic_program_nca(hkey, kak0, coll_tid, 0, main0, romfs0, 0);
        const auto p1_nca = make_synthetic_program_nca(hkey, kak0, coll_tid + 1, 0, main1, romfs1, coll_tid);
        const auto c0_nca = make_synthetic_control_nca(hkey, kak0, coll_tid, "Synthetic Shared Collection", "1.0.0");

        const auto multi_nsp = wrap_pfs0_many({
            {"11111111111111111111111111111111.nca", p0_nca},
            {"22222222222222222222222222222222.nca", p1_nca},
            {"33333333333333333333333333333333.nca", c0_nca},
        });
        const fs::path multi_path = root / "multi_shared_rom0.nsp";
        write_bytes(multi_path, multi_nsp.data(), multi_nsp.size());

        std::vector<Sw1ProgramEntry> progs;
        assert(list_sw1_programs(Input(multi_path), keys, progs, err));
        assert(progs.size() == 2);
        assert(progs[0].title_id == coll_tid && progs[1].title_id == coll_tid + 1);

        set_host_large_file_support(true);
        set_host_target_program_nca(progs[1].nca_name, progs[1].title_id, progs[1].title,
                                    progs[1].publisher, progs[1].version, progs[1].icon);
        Sw1ExtractInfo ei1;
        const fs::path out1 = root / "multi_shared_out1";
        assert(extract_sw1_for_layered(Input(multi_path), keys, out1, ei1, nullptr, err, nullptr, true));
        clear_host_target_program_nca();

        SharedOverlayResult ov;
        assert(extract_sw1_shared_romfs_overlay(Input(multi_path), keys, progs, progs[1].nca_name, out1, ov, nullptr, err));
        assert(ov.files_extracted == 2);
        assert(ov.bytes_extracted == p0_hed.size() + p0_pkg.size());
        assert(fs::is_regular_file(out1 / "romfs" / "SharedMenu.hed"));
        assert(fs::is_regular_file(out1 / "romfs" / "SharedMenu.pkg"));
        assert(!fs::exists(out1 / "romfs" / "UnusedBig.mp4"));
        assert(!fs::exists(out1 / "romfs" / "Conflict.bin"));
        {
            std::ifstream fh(out1 / "romfs" / "SharedMenu.hed", std::ios::binary);
            std::vector<uint8_t> got_h((std::istreambuf_iterator<char>(fh)), std::istreambuf_iterator<char>());
            assert(got_h == p0_hed);
            std::ifstream fp(out1 / "romfs" / "SharedMenu.pkg", std::ios::binary);
            std::vector<uint8_t> got_p((std::istreambuf_iterator<char>(fp)), std::istreambuf_iterator<char>());
            assert(got_p == p0_pkg);
        }
        // Idempotent re-run
        SharedOverlayResult ov2;
        assert(extract_sw1_shared_romfs_overlay(Input(multi_path), keys, progs, progs[1].nca_name, out1, ov2, nullptr, err));
        assert(ov2.files_extracted == 2 && ov2.bytes_extracted == p0_hed.size() + p0_pkg.size());
    }
#endif

    std::cout << "PASS: AES-128 NIST vector, prod.keys, single/split NSP, XCI, Control NCA NACP+icon, Switch 1/2 classification, FAT32 romfs.bin parts, DLC parts, compressed RomFS level\n";
    return 0;
}
