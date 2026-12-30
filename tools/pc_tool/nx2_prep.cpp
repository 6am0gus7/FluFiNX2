// SPDX-License-Identifier: MIT
// Native PC preparation engine for FluFiNX2 (Switch 2 Direct Load & LayeredFS).
//
// Commands:
//   nx2-prep fs-info <sd_path>
//   nx2-prep inspect <input> [--keys <prod.keys>] [--icon-out <icon.jpg>]
//   nx2-prep install <input> --sd <sd_root> [--mode auto|direct|layeredfs]
//                    [--fs auto|fat32|exfat] [--repack-lz4b auto|always|never]
//                    [--games-dir <rel>] [--update <path>] [--dlc <path> ...]
//                    [--keys <prod.keys>] [--part-size <bytes>] [--force]
//   nx2-prep test-lz4
#define NX2_LZ4B_NO_SPINLOCK
#include "fs_detect.hpp"
#include "lz4_compress.hpp"
#include "nx2link/crypto.hpp"
#include "nx2link/input.hpp"
#include "nx2link/lz4b.h"
#include "nx2link/sw1_container.hpp"
#include "zstd.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

std::atomic<bool> g_cancel{false};

void on_signal(int) {
    g_cancel.store(true, std::memory_order_relaxed);
}

void check_cancel() {
    if (g_cancel.load(std::memory_order_relaxed)) {
        throw std::runtime_error("Operation canceled by user");
    }
}

uint16_t rd16(const uint8_t* p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}
uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint64_t rd64(const uint8_t* p) {
    return uint64_t(rd32(p)) | (uint64_t(rd32(p + 4)) << 32);
}
void wr32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
    p[2] = uint8_t(v >> 16);
    p[3] = uint8_t(v >> 24);
}
void wr64(uint8_t* p, uint64_t v) {
    wr32(p, uint32_t(v));
    wr32(p + 4, uint32_t(v >> 32));
}

std::string hex16(uint64_t v) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string flat_line(std::string s) {
    for (char& c : s) {
        if (c == '\r' || c == '\n') c = ' ';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    size_t a = 0;
    while (a < s.size() && s[a] == ' ') ++a;
    return s.substr(a);
}

std::string trim_str(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t')) ++a;
    return s.substr(a);
}

// Incremental SHA-256 for streaming verification of repacked files.
struct Sha256Stream {
    std::array<uint32_t, 8> h{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                              0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    uint8_t block[64]{};
    size_t used{0};
    uint64_t total{0};

    static uint32_t rot(uint32_t a, unsigned n) { return (a >> n) | (a << (32 - n)); }

    void compress(const uint8_t* p) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        uint32_t w[64]{};
        for (unsigned i = 0; i < 16; ++i) {
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) |
                   (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
        }
        for (unsigned i = 16; i < 64; ++i) {
            const uint32_t x = w[i - 15], y = w[i - 2];
            w[i] = w[i - 16] + (rot(x, 7) ^ rot(x, 18) ^ (x >> 3)) + w[i - 7] + (rot(y, 17) ^ rot(y, 19) ^ (y >> 10));
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (unsigned i = 0; i < 64; ++i) {
            const uint32_t t = hh + (rot(e, 6) ^ rot(e, 11) ^ rot(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t u = (rot(a, 2) ^ rot(a, 13) ^ rot(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t; d = c; c = b; b = a; a = t + u;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const uint8_t* data, size_t len) {
        total += len;
        if (used) {
            const size_t take = std::min(len, 64 - used);
            std::memcpy(block + used, data, take);
            used += take;
            data += take;
            len -= take;
            if (used == 64) {
                compress(block);
                used = 0;
            }
        }
        while (len >= 64) {
            compress(data);
            data += 64;
            len -= 64;
        }
        if (len) {
            std::memcpy(block, data, len);
            used = len;
        }
    }

    std::array<uint8_t, 32> finish() {
        const uint64_t bits = total * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t z[64]{};
        if (used > 56) update(z, 64 - used);
        if (used < 56) update(z, 56 - used);
        uint8_t len_be[8];
        for (int i = 0; i < 8; ++i) len_be[i] = uint8_t(bits >> (56 - i * 8));
        update(len_be, 8);
        std::array<uint8_t, 32> out{};
        for (unsigned i = 0; i < 32; ++i) out[i] = uint8_t(h[i / 4] >> (24 - 8 * (i % 4)));
        return out;
    }
};

// Buffered sequential reader over nx2link::Input (keeps file handle open per part).
class FastInputReader {
public:
    explicit FastInputReader(const nx2link::Input& in) : in_(in) {}
    ~FastInputReader() { close(); }

    void read(uint64_t off, void* dst, size_t len) {
        auto* out = static_cast<uint8_t*>(dst);
        while (len > 0) {
            const auto& parts = in_.parts();
            size_t pi = cur_part_;
            if (pi >= parts.size() || off < parts[pi].start || off >= parts[pi].start + parts[pi].size) {
                auto it = std::upper_bound(parts.begin(), parts.end(), off,
                                           [](uint64_t at, const nx2link::Part& p) { return at < p.start; });
                if (it != parts.begin()) --it;
                pi = size_t(it - parts.begin());
                open_part(pi);
            }
            const uint64_t local = off - parts[pi].start;
            const size_t take = size_t(std::min<uint64_t>(len, parts[pi].size - local));
            if (cur_pos_ != local) {
                if (!seek_file(fp_, local)) throw std::runtime_error("Failed to seek input part");
                cur_pos_ = local;
            }
            if (std::fread(out, 1, take, fp_) != take) throw std::runtime_error("Short read on input part");
            cur_pos_ += take;
            off += take;
            out += take;
            len -= take;
        }
    }

private:
    static bool seek_file(std::FILE* f, uint64_t pos) {
#if defined(_WIN32) && !defined(__CYGWIN__)
        return _fseeki64(f, static_cast<long long>(pos), SEEK_SET) == 0;
#else
        return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
    }

    void close() {
        if (fp_) {
            std::fclose(fp_);
            fp_ = nullptr;
        }
        cur_part_ = SIZE_MAX;
        cur_pos_ = 0;
    }

    void open_part(size_t pi) {
        if (pi == cur_part_ && fp_) return;
        close();
        const fs::path& p = in_.parts().at(pi).path;
#ifdef _WIN32
        fp_ = _wfopen(p.c_str(), L"rb");
#else
        fp_ = std::fopen(p.c_str(), "rb");
#endif
        if (!fp_) throw std::runtime_error("Cannot open input part: " + p.string());
        cur_part_ = pi;
        cur_pos_ = 0;
    }

    const nx2link::Input& in_;
    std::FILE* fp_{nullptr};
    size_t cur_part_{SIZE_MAX};
    uint64_t cur_pos_{0};
};

// Streaming writer supporting single file (part_size == 0) or FAT32 split folder 00, 01, ...
// plus random-access patch_at(global_offset, data, len) for NUP headers/TOCs & LZ4B offset tables.
class PartedWriter {
public:
    static constexpr uint32_t kMaxParts = 256;

    ~PartedWriter() { close(); }

    void open(const fs::path& dst, uint64_t part_size) {
        close();
        dst_ = dst;
        part_size_ = part_size;
        parts_ = 0;
        in_part_ = 0;
        total_written_ = 0;
        std::error_code ec;
        fs::remove_all(dst_, ec);
        if (dst_.has_parent_path()) fs::create_directories(dst_.parent_path(), ec);
        if (part_size_ > 0) {
            if (!fs::create_directories(dst_, ec) && !fs::is_directory(dst_, ec)) {
                throw std::runtime_error("Cannot create split output directory: " + dst_.string());
            }
        }
        open_next_part();
    }

    uint64_t tell() const { return total_written_; }

    void write(const void* data, size_t len) {
        const auto* src = static_cast<const uint8_t*>(data);
        while (len > 0) {
            if (part_size_ > 0 && in_part_ == part_size_) open_next_part();
            const size_t take = part_size_ > 0 ? size_t(std::min<uint64_t>(len, part_size_ - in_part_)) : len;
            if (!fp_ || std::fwrite(src, 1, take, fp_) != take) {
                throw std::runtime_error("Failed to write output (disk full or I/O error)");
            }
            src += take;
            len -= take;
            in_part_ += take;
            total_written_ += take;
        }
    }

    void write_zeros(uint64_t len) {
        static const uint8_t kZeros[65536]{};
        while (len > 0) {
            const size_t n = size_t(std::min<uint64_t>(len, sizeof(kZeros)));
            write(kZeros, n);
            len -= n;
        }
    }

    // Patches bytes already written at [global_offset, global_offset + len).
    void patch_at(uint64_t global_offset, const void* data, size_t len) {
        if (global_offset + len > total_written_) {
            throw std::runtime_error("Internal error: patch_at past end of written data");
        }
        if (fp_) std::fflush(fp_);
        const auto* src = static_cast<const uint8_t*>(data);
        if (part_size_ == 0) {
            if (!seek_file(fp_, global_offset)) throw std::runtime_error("patch_at seek failed");
            if (std::fwrite(src, 1, len, fp_) != len) throw std::runtime_error("patch_at write failed");
            if (!seek_file(fp_, total_written_)) throw std::runtime_error("patch_at restore seek failed");
            return;
        }
        uint64_t cur = global_offset;
        size_t rem = len;
        while (rem > 0) {
            const uint32_t pi = static_cast<uint32_t>(cur / part_size_);
            const uint64_t local = cur % part_size_;
            const size_t take = size_t(std::min<uint64_t>(rem, part_size_ - local));
            if (pi + 1 == parts_ && fp_) {
                if (!seek_file(fp_, local)) throw std::runtime_error("patch_at seek active part failed");
                if (std::fwrite(src, 1, take, fp_) != take) throw std::runtime_error("patch_at write active part failed");
                if (!seek_file(fp_, in_part_)) throw std::runtime_error("patch_at restore active part failed");
            } else {
                const fs::path pp = part_path(pi);
#ifdef _WIN32
                std::FILE* pf = _wfopen(pp.c_str(), L"r+b");
#else
                std::FILE* pf = std::fopen(pp.c_str(), "r+b");
#endif
                if (!pf) throw std::runtime_error("patch_at open part failed: " + pp.string());
                const bool ok = seek_file(pf, local) && std::fwrite(src, 1, take, pf) == take && std::fclose(pf) == 0;
                if (!ok) throw std::runtime_error("patch_at write part failed: " + pp.string());
            }
            src += take;
            cur += take;
            rem -= take;
        }
    }

    void close() {
        if (fp_) {
            const bool ok = std::fclose(fp_) == 0;
            fp_ = nullptr;
            if (!ok) throw std::runtime_error("Failed to close output file");
        }
    }

private:
    static bool seek_file(std::FILE* f, uint64_t pos) {
#if defined(_WIN32) && !defined(__CYGWIN__)
        return _fseeki64(f, static_cast<long long>(pos), SEEK_SET) == 0;
#else
        return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
    }

    fs::path part_path(uint32_t idx) const {
        if (part_size_ == 0) return dst_;
        char name[16];
        std::snprintf(name, sizeof(name), "%02u", idx);
        return dst_ / name;
    }

    void open_next_part() {
        if (fp_) {
            if (std::fclose(fp_) != 0) {
                fp_ = nullptr;
                throw std::runtime_error("Failed to close completed split part");
            }
            fp_ = nullptr;
        }
        if (part_size_ > 0 && parts_ >= kMaxParts) {
            throw std::runtime_error("Output exceeds maximum split part count");
        }
        const fs::path p = part_path(parts_);
#ifdef _WIN32
        fp_ = _wfopen(p.c_str(), L"w+b");
#else
        fp_ = std::fopen(p.c_str(), "w+b");
#endif
        if (!fp_) throw std::runtime_error("Cannot create output file: " + p.string());
        ++parts_;
        in_part_ = 0;
    }

    fs::path dst_;
    uint64_t part_size_{0};
    uint32_t parts_{0};
    uint64_t in_part_{0};
    uint64_t total_written_{0};
    std::FILE* fp_{nullptr};
};

// Detailed NPDM parser (flags, aspace, sys_res_mb, full SAC service list, nvdrv detection).
struct NpdmDetail {
    bool valid{false};
    bool is_64bit{true};
    uint8_t flags{0};
    int aspace{-1};
    uint32_t sys_res_mb{0};
    bool uses_nvdrv{false};
    std::string special_svcs;
    std::vector<std::string> services;
};

NpdmDetail parse_npdm_detail(const uint8_t* data, size_t size) {
    NpdmDetail d;
    if (!data || size < 0x80 || std::memcmp(data, "META", 4) != 0) return d;
    d.valid = true;
    d.flags = data[0x0C];
    d.is_64bit = (d.flags & 1u) != 0;
    d.aspace = (d.flags >> 1) & 7;
    d.sys_res_mb = rd32(data + 0x14) >> 20;

    const uint32_t aci_off = rd32(data + 0x70);
    if (aci_off + 0x30 <= size && std::memcmp(data + aci_off, "ACI0", 4) == 0) {
        const uint32_t sac_off = rd32(data + aci_off + 0x28);
        const uint32_t sac_sz = rd32(data + aci_off + 0x2C);
        if (aci_off + sac_off + sac_sz <= size) {
            const uint8_t* sac = data + aci_off + sac_off;
            for (uint32_t i = 0; i < sac_sz;) {
                const uint8_t ctrl = sac[i++];
                const uint32_t n = (ctrl & 7u) + 1u;
                if (i + n > sac_sz) break;
                const std::string svc(reinterpret_cast<const char*>(sac + i), n);
                i += n;
                d.services.push_back(svc);
                if (svc == "nvdrv") {
                    d.uses_nvdrv = true;
                }
                if (svc == "bt" || svc == "btm:u") {
                    if (d.special_svcs.find(svc) == std::string::npos) {
                        if (!d.special_svcs.empty()) d.special_svcs += ",";
                        d.special_svcs += svc;
                    }
                }
            }
        }
    }
    return d;
}

// Self-contained NUP v1 reader with multi-program ranking (04...001 > 04...000) and metadata TLV parsing.
struct NupPackageInfo {
    uint64_t title{};
    uint32_t root_dir{0xFFFFFFFFu};
    uint32_t exefs_dir{0xFFFFFFFFu};
    uint32_t romfs_dir{0xFFFFFFFFu};
    uint32_t version{};
    uint8_t kind{};
    uint64_t meta_at{};
    uint32_t meta_size{};
    std::map<int, std::vector<uint8_t>> facts;
};

struct NupFileEntry {
    uint32_t name_off{};
    uint32_t name_len{};
    uint64_t size{};
    uint64_t at{};
    uint64_t stored{};
    std::array<uint8_t, 32> hash{};
    uint8_t codec{};
};

class NupReader {
public:
    explicit NupReader(const nx2link::Input& in) : in_(in) {
        const auto inv = nx2link::inspect(in);
        (void)inv;
        const auto h = in.read(0, 0x80);
        header_ = h;
        toc_at_ = rd64(h.data() + 8);
        toc_size_ = rd64(h.data() + 16);
        blob_at_ = rd64(h.data() + 0x38);
        toc_ = in.read(toc_at_, size_t(toc_size_));
        const uint32_t pkg_count = rd32(toc_.data() + 4);
        dir_count_ = rd64(toc_.data() + 8);
        file_count_ = rd64(toc_.data() + 16);
        pool_at_ = rd64(toc_.data() + 24);
        pool_size_ = rd64(toc_.data() + 32);
        dirs_off_ = 0x30 + uint64_t(pkg_count) * 0x40;
        files_off_ = dirs_off_ + dir_count_ * 0x18;
        children_off_ = files_off_ + file_count_ * 0x50;

        packages_.resize(pkg_count);
        for (uint32_t i = 0; i < pkg_count; ++i) {
            const uint8_t* p = toc_.data() + 0x30 + uint64_t(i) * 0x40;
            auto& pk = packages_[i];
            pk.title = rd64(p);
            pk.root_dir = rd32(p + 8);
            pk.exefs_dir = rd32(p + 12);
            pk.romfs_dir = rd32(p + 16);
            pk.version = rd32(p + 20);
            pk.kind = p[24];
            pk.meta_at = rd64(p + 0x20);
            pk.meta_size = rd32(p + 0x28);
            if (pk.meta_size > 0 && pk.meta_size <= (8u << 20) && pk.meta_at + pk.meta_size <= in_.size()) {
                auto block = in_.read(pk.meta_at, pk.meta_size);
                for (size_t at = 0; at + 8 <= block.size();) {
                    const int fkind = rd16(block.data() + at);
                    const uint32_t fsz = rd32(block.data() + at + 4);
                    if (at + 8 + fsz > block.size()) break;
                    pk.facts[fkind].assign(block.begin() + at + 8, block.begin() + at + 8 + fsz);
                    if (first_fact_ < 0 && fsz >= 4 && std::memcmp(block.data() + at + 8, "META", 4) == 0) {
                        first_fact_ = fkind;
                    }
                    at += 8 + fsz;
                }
            }
        }
        if (first_fact_ < 0) first_fact_ = 0;

        files_.resize(size_t(file_count_));
        for (uint64_t i = 0; i < file_count_; ++i) {
            const uint8_t* f = toc_.data() + files_off_ + i * 0x50;
            auto& fe = files_[size_t(i)];
            fe.name_off = rd32(f);
            fe.name_len = rd32(f + 4);
            fe.size = rd64(f + 8);
            fe.at = rd64(f + 16);
            fe.stored = rd64(f + 24);
            std::memcpy(fe.hash.data(), f + 32, 32);
            fe.codec = f[0x40];
        }
    }

    static uint32_t pkg_rank(uint64_t tid) {
        return (uint32_t((tid >> 56) == 0x04) << 4) | (tid ? uint32_t(tid & 0xFu) : 0u);
    }

    uint64_t application_title() const {
        bool has_base = false;
        uint64_t title = 0;
        for (const auto& p : packages_) {
            if (p.kind == 0) {
                if (!has_base || pkg_rank(p.title) > pkg_rank(title)) {
                    title = p.title;
                    has_base = true;
                }
            }
        }
        if (has_base) return title;
        bool has_upd = false;
        for (const auto& p : packages_) {
            if (p.kind == 1) {
                if (has_upd && (title & ~0xFFFull) != (p.title & ~0xFFFull)) {
                    throw std::runtime_error("Update packages belong to different titles");
                }
                if (!has_upd || pkg_rank(p.title) > pkg_rank(title)) {
                    title = p.title;
                    has_upd = true;
                }
            }
        }
        if (!has_upd) throw std::runtime_error("No application or update package in this NUP");
        return title;
    }

    // Matches the Switch 2 launcher (nup.cpp) and runtime (nx2_resolve_title_id):
    // highest-ranked base package title ID, or update title ID masked with ~0xFFF when update-only.
    uint64_t menu_title_id() const {
        bool has_base = false;
        uint64_t title = 0;
        for (const auto& p : packages_) {
            if (p.kind == 0) {
                if (!has_base || pkg_rank(p.title) > pkg_rank(title)) {
                    title = p.title;
                    has_base = true;
                }
            }
        }
        if (has_base) return title;
        return application_title() & ~0xFFFull;
    }

    bool matches_base(uint64_t pkg_title, uint64_t fallback_title) const {
        bool has_base = false;
        for (const auto& p : packages_) {
            if (p.kind == 0) {
                has_base = true;
                if ((pkg_title & ~0xFFFull) == (p.title & ~0xFFFull)) return true;
            }
        }
        return !has_base && (pkg_title & ~0xFFFull) == (fallback_title & ~0xFFFull);
    }

    std::pair<NupPackageInfo, std::map<std::string, uint64_t>> program() const {
        const uint64_t app = application_title();
        NupPackageInfo selected{};
        std::map<std::string, uint64_t> chosen;
        bool found = false;
        for (const auto& p : packages_) {
            if (p.kind > 1 || !matches_base(p.title, app)) continue;
            if (p.exefs_dir == 0xFFFFFFFFu) continue;
            std::map<std::string, uint64_t> entries;
            std::set<uint32_t> active;
            walk(p.exefs_dir, "", active, entries);
            if (!entries.count("main")) continue;
            const uint32_t pr = pkg_rank(p.title), sr = pkg_rank(selected.title);
            const bool better = !found || (pr != sr ? pr > sr : (p.kind != selected.kind ? p.kind > selected.kind : p.version > selected.version));
            if (better) {
                selected = p;
                chosen = std::move(entries);
                found = true;
            }
        }
        if (!found) throw std::runtime_error("No main module in matching program packages");
        return {selected, std::move(chosen)};
    }

    std::map<std::string, uint64_t> romfs() const {
        const uint64_t app = application_title();
        std::vector<size_t> layers;
        for (size_t i = 0; i < packages_.size(); ++i) {
            const auto& p = packages_[i];
            if (p.kind <= 1 && matches_base(p.title, app)) layers.push_back(i);
        }
        std::stable_sort(layers.begin(), layers.end(), [&](size_t a, size_t b) {
            const auto& x = packages_[a];
            const auto& y = packages_[b];
            const uint32_t xr = pkg_rank(x.title), yr = pkg_rank(y.title);
            return xr != yr ? xr < yr : (x.kind != y.kind ? x.kind < y.kind : x.version < y.version);
        });
        std::map<std::string, uint64_t> result;
        for (size_t i : layers) {
            if (packages_[i].romfs_dir == 0xFFFFFFFFu) continue;
            std::map<std::string, uint64_t> entries;
            std::set<uint32_t> active;
            walk(packages_[i].romfs_dir, "", active, entries);
            for (auto& kv : entries) result[kv.first] = kv.second;
        }
        return result;
    }

    // Collects all file indices referenced by any romfs_dir (including base, update, and add-on content).
    std::set<uint64_t> all_romfs_file_indices() const {
        std::set<uint64_t> out;
        for (const auto& p : packages_) {
            if (p.romfs_dir == 0xFFFFFFFFu) continue;
            std::map<std::string, uint64_t> entries;
            std::set<uint32_t> active;
            walk(p.romfs_dir, "", active, entries);
            for (const auto& kv : entries) out.insert(kv.second);
        }
        return out;
    }

    // Collects embedded add-on content (DLC, kind == 2) packages keyed by 12-bit AOC index (1..0xFFF),
    // layering multiple versions of the same index in ascending version order.
    std::map<uint32_t, std::map<std::string, uint64_t>> aoc_packages() const {
        std::vector<size_t> idxs;
        for (size_t i = 0; i < packages_.size(); ++i) {
            const auto& p = packages_[i];
            if (p.kind == 2 && (p.title & 0xFFFull) != 0) idxs.push_back(i);
        }
        std::stable_sort(idxs.begin(), idxs.end(), [&](size_t a, size_t b) {
            return packages_[a].version < packages_[b].version;
        });
        std::map<uint32_t, std::map<std::string, uint64_t>> result;
        for (size_t i : idxs) {
            const auto& p = packages_[i];
            const uint32_t aoc_idx = static_cast<uint32_t>(p.title & 0xFFFull);
            auto& entries = result[aoc_idx];
            if (p.romfs_dir == 0xFFFFFFFFu) continue;
            std::map<std::string, uint64_t> walked;
            std::set<uint32_t> active;
            walk(p.romfs_dir, "", active, walked);
            for (auto& kv : walked) entries[kv.first] = kv.second;
        }
        return result;
    }

    std::vector<uint8_t> read_file(uint64_t idx) const {
        const auto& f = files_.at(size_t(idx));
        if (f.size > (512ull << 20)) throw std::runtime_error("File too large for in-memory read");
        std::vector<uint8_t> out(size_t(f.size));
        if (f.size == 0) return out;
        if (f.codec == 0) {
            if (f.stored != f.size) throw std::runtime_error("Raw file size mismatch in NUP");
            in_.read(f.at, out.data(), size_t(f.size));
        } else if (f.codec == 1) {
            std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> ctx(ZSTD_createDCtx(), ZSTD_freeDCtx);
            ZSTD_DCtx_setParameter(ctx.get(), ZSTD_d_windowLogMax, 26);
            std::vector<uint8_t> chunk(256 * 1024);
            uint64_t pos = 0, produced = 0;
            size_t rc = 1;
            while (pos < f.stored) {
                const size_t n = size_t(std::min<uint64_t>(chunk.size(), f.stored - pos));
                in_.read(f.at + pos, chunk.data(), n);
                pos += n;
                ZSTD_inBuffer zin{chunk.data(), n, 0};
                while (zin.pos < zin.size) {
                    ZSTD_outBuffer zout{out.data() + produced, size_t(f.size - produced), 0};
                    const size_t before = zin.pos;
                    rc = ZSTD_decompressStream(ctx.get(), &zout, &zin);
                    if (ZSTD_isError(rc)) throw std::runtime_error(std::string("Zstd error: ") + ZSTD_getErrorName(rc));
                    produced += zout.pos;
                    if (!zout.pos && before == zin.pos) throw std::runtime_error("Truncated Zstd stream in NUP");
                }
            }
            if (rc != 0 || produced != f.size) throw std::runtime_error("Incomplete Zstd file in NUP");
        } else if (f.codec == 2) {
            std::vector<uint8_t> scratch(NX2_LZ4B_MAX_BLOCK);
            auto rfn = [](void* ctx, uint64_t at, void* dst, uint64_t sz) -> uint32_t {
                try {
                    static_cast<const nx2link::Input*>(ctx)->read(at, dst, size_t(sz));
                    return 0;
                } catch (...) {
                    return NX2_LZ4B_ERR_IO;
                }
            };
            if (nx2_lz4b_read_whole(rfn, const_cast<nx2link::Input*>(&in_), f.at, f.stored,
                                    out.data(), f.size, scratch.data()) != 0) {
                throw std::runtime_error("Invalid LZ4B payload in NUP");
            }
        } else {
            throw std::runtime_error("Unsupported codec in NUP");
        }
        return out;
    }

    struct Metadata {
        std::string title;
        std::string publisher;
        std::string version;
        std::vector<uint8_t> icon;
        std::vector<uint8_t> npdm;
    };

    Metadata extract_metadata() const {
        Metadata m;
        enum Fact { kNpdm = 0, kNacp = 1, kIcon = 2, kDisplayVersion = 3, kTitle = 4, kPublisher = 5 };
        auto get_fact = [&](const NupPackageInfo& pk, Fact which) -> const std::vector<uint8_t>* {
            auto it = pk.facts.find(first_fact_ + int(which));
            return (it == pk.facts.end() || it->second.empty()) ? nullptr : &it->second;
        };
        auto ctext = [](const std::vector<uint8_t>& v) {
            size_t n = 0;
            while (n < v.size() && v[n] != 0) ++n;
            return std::string(reinterpret_cast<const char*>(v.data()), n);
        };
        auto from_nacp = [&](const std::vector<uint8_t>& nacp) {
            if (nacp.size() < 0x3070) return;
            for (int lang = 0; lang < 16 && m.title.empty(); ++lang) {
                const uint8_t* e = nacp.data() + lang * 0x300;
                const size_t tl = strnlen(reinterpret_cast<const char*>(e), 0x200);
                if (tl > 0) {
                    m.title.assign(reinterpret_cast<const char*>(e), tl);
                    const size_t pl = strnlen(reinterpret_cast<const char*>(e + 0x200), 0x100);
                    m.publisher.assign(reinterpret_cast<const char*>(e + 0x200), pl);
                }
            }
            if (m.version.empty()) {
                const size_t vl = strnlen(reinterpret_cast<const char*>(nacp.data() + 0x3060), 0x10);
                m.version.assign(reinterpret_cast<const char*>(nacp.data() + 0x3060), vl);
            }
        };

        // Rank packages highest first (newest update / highest program rank first)
        std::vector<const NupPackageInfo*> order;
        for (const auto& pk : packages_) {
            if (pk.kind <= 1) order.push_back(&pk);
        }
        std::stable_sort(order.begin(), order.end(), [](const NupPackageInfo* a, const NupPackageInfo* b) {
            const uint32_t ra = pkg_rank(a->title), rb = pkg_rank(b->title);
            return ra != rb ? ra > rb : (a->kind != b->kind ? a->kind > b->kind : a->version > b->version);
        });

        for (const auto* pk : order) {
            if (m.version.empty()) {
                if (const auto* v = get_fact(*pk, kDisplayVersion)) m.version = flat_line(ctext(*v));
            }
            if (m.title.empty()) {
                if (const auto* v = get_fact(*pk, kTitle)) m.title = flat_line(ctext(*v));
            }
            if (m.publisher.empty()) {
                if (const auto* v = get_fact(*pk, kPublisher)) m.publisher = flat_line(ctext(*v));
            }
            if (m.icon.empty()) {
                if (const auto* v = get_fact(*pk, kIcon)) m.icon = *v;
            }
            if (m.npdm.empty()) {
                if (const auto* v = get_fact(*pk, kNpdm)) m.npdm = *v;
            }
            if (m.title.empty() || m.version.empty()) {
                if (const auto* v = get_fact(*pk, kNacp)) from_nacp(*v);
            }
        }
        m.title = flat_line(m.title);
        m.publisher = flat_line(m.publisher);
        m.version = flat_line(m.version);
        return m;
    }

    const nx2link::Input& input() const { return in_; }
    const std::vector<uint8_t>& header() const { return header_; }
    const std::vector<uint8_t>& toc() const { return toc_; }
    const std::vector<NupPackageInfo>& packages() const { return packages_; }
    const std::vector<NupFileEntry>& files() const { return files_; }
    uint64_t files_off() const { return files_off_; }

private:
    std::string name_at(uint32_t at, uint32_t len) const {
        if (at > pool_size_ || len > pool_size_ - at || len == 0 || len > 1024) {
            throw std::runtime_error("Invalid filename in NUP TOC");
        }
        std::string s(reinterpret_cast<const char*>(toc_.data() + pool_at_ + at), len);
        if (s == "." || s == ".." || s.find_first_of("/\\:\0", 0, 4) != std::string::npos) {
            throw std::runtime_error("Unsafe filename in NUP TOC");
        }
        return s;
    }

    void walk(uint32_t dir, const std::string& prefix, std::set<uint32_t>& active,
              std::map<std::string, uint64_t>& out) const {
        if (dir >= dir_count_ || active.size() >= 32 || !active.insert(dir).second) {
            throw std::runtime_error("Invalid/cyclic directory graph in NUP");
        }
        const uint8_t* d = toc_.data() + dirs_off_ + uint64_t(dir) * 0x18;
        const uint64_t first = rd32(d + 8), count = rd32(d + 12);
        const uint64_t max_ch = (pool_at_ - children_off_) / 4;
        if (count > 100000 || first > max_ch || count > max_ch - first) {
            throw std::runtime_error("Directory children outside TOC");
        }
        for (uint64_t i = 0; i < count; ++i) {
            const uint64_t ch = rd32(toc_.data() + children_off_ + (first + i) * 4);
            if (ch < dir_count_) {
                const uint8_t* nd = toc_.data() + dirs_off_ + ch * 0x18;
                walk(uint32_t(ch), prefix + name_at(rd32(nd), rd32(nd + 4)) + "/", active, out);
            } else {
                const uint64_t fi = ch - dir_count_;
                if (fi >= file_count_) throw std::runtime_error("File index outside TOC");
                const auto& fe = files_[size_t(fi)];
                out[prefix + name_at(fe.name_off, fe.name_len)] = fi;
            }
        }
        active.erase(dir);
    }

    const nx2link::Input& in_;
    std::vector<uint8_t> header_;
    std::vector<uint8_t> toc_;
    uint64_t toc_at_{0}, toc_size_{0}, blob_at_{0};
    uint64_t dir_count_{0}, file_count_{0}, pool_at_{0}, pool_size_{0};
    uint64_t dirs_off_{0}, files_off_{0}, children_off_{0};
    int first_fact_{-1};
    std::vector<NupPackageInfo> packages_;
    std::vector<NupFileEntry> files_;
};

// Reads key=value pairs from menu.cfg or game.cfg.
std::map<std::string, std::string> read_cfg(const fs::path& p) {
    std::map<std::string, std::string> out;
    std::ifstream in(p);
    std::string line;
    while (std::getline(in, line)) {
        line = trim_str(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        out[trim_str(line.substr(0, eq))] = trim_str(line.substr(eq + 1));
    }
    return out;
}

void write_cfg(const fs::path& p, const std::map<std::string, std::string>& cfg) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot write config: " + p.string());
    for (const auto& [k, v] : cfg) {
        out << k << '=' << v << '\n';
    }
    out.close();
    if (!out) throw std::runtime_error("Failed to flush config: " + p.string());
}

std::string find_prod_keys(const std::string& explicit_keys, const fs::path& sd_root) {
    std::error_code ec;
    std::vector<fs::path> candidates;
    if (!explicit_keys.empty()) candidates.push_back(fs::u8path(explicit_keys));
    if (!sd_root.empty()) {
        candidates.push_back(sd_root / "switch" / "prod.keys");
        candidates.push_back(sd_root / "switch" / "flufinx2" / "prod.keys");
        candidates.push_back(sd_root / "switch" / "n-launcher" / "prod.keys");
    }
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE")) {
        candidates.push_back(fs::u8path(up) / ".switch" / "prod.keys");
    }
#else
    if (const char* home = std::getenv("HOME")) {
        candidates.push_back(fs::u8path(home) / ".switch" / "prod.keys");
    }
#endif
    for (const auto& c : candidates) {
        if (fs::is_regular_file(c, ec)) return c.u8string();
    }
    return {};
}

// Emits a single JSON progress line to stdout and flushes immediately for the GUI.
void emit_progress(const std::string& stage, uint64_t done, uint64_t total, double mbps) {
    const double pct = total > 0 ? std::min(100.0, (double(done) * 100.0) / double(total)) : 0.0;
    std::cout << "{\"type\":\"progress\",\"stage\":\"" << json_escape(stage)
              << "\",\"done\":" << done
              << ",\"total\":" << total
              << ",\"percent\":" << pct
              << ",\"mbps\":" << mbps << "}\n" << std::flush;
}

// Full inspection result for any supported container (.nup, .nsp, .xci, .nsz).
struct InspectResult {
    std::string format;
    size_t split_parts{1};
    uint64_t total_bytes{0};
    uint64_t title_id{0};
    uint64_t base_title_id{0};
    std::string title;
    std::string publisher;
    std::string version;
    bool is_update{false};
    bool is_dlc{false};
    bool has_icon{false};
    std::vector<uint8_t> icon;
    std::string recommended_mode; // "direct" or "layeredfs"
    std::string reason;
    NpdmDetail npdm;
    std::string donor_reqs_en;
    std::string donor_reqs_es;
    uint32_t zstd_large_count{0};
    uint64_t zstd_large_bytes{0};
    uint64_t zstd_large_stored{0};
    uint32_t aoc_count{0};
    std::vector<nx2link::Sw1ProgramEntry> sw1_programs;
};

InspectResult inspect_container(const fs::path& input_path, const std::string& keys_path_arg) {
    InspectResult res;
    nx2link::Input in(input_path);
    res.split_parts = in.parts().size();
    res.total_bytes = in.size();

    // Detect container format by magic bytes (with filename fallback)
    auto probe = in.read(0, std::min<size_t>(0x200, size_t(in.size())));
    bool is_nup = probe.size() >= 4 && std::memcmp(probe.data(), "NUP\x01", 4) == 0;
    bool is_pfs0 = probe.size() >= 4 && std::memcmp(probe.data(), "PFS0", 4) == 0;
    bool is_xci = probe.size() >= 0x104 && std::memcmp(probe.data() + 0x100, "HEAD", 4) == 0;

    if (is_nup) {
        res.format = "nup";
        NupReader nup(in);
        auto [pkg, exefs] = nup.program();
        res.title_id = nup.menu_title_id();
        res.base_title_id = res.title_id & ~0xFFFull;
        res.is_update = (pkg.kind == 1);
        res.is_dlc = (pkg.kind == 2);

        auto meta = nup.extract_metadata();
        res.title = meta.title.empty() ? input_path.stem().u8string() : meta.title;
        res.publisher = meta.publisher;
        res.version = meta.version;
        if (!meta.icon.empty()) {
            res.has_icon = true;
            res.icon = std::move(meta.icon);
        }

        // Read effective program's main.npdm (prefer exefs/main.npdm, fall back to package meta)
        if (auto it = exefs.find("main.npdm"); it != exefs.end()) {
            auto npdm_bytes = nup.read_file(it->second);
            res.npdm = parse_npdm_detail(npdm_bytes.data(), npdm_bytes.size());
        } else if (!meta.npdm.empty()) {
            res.npdm = parse_npdm_detail(meta.npdm.data(), meta.npdm.size());
        }

        // Count embedded add-on content (DLC) packages inside this NUP
        res.aoc_count = static_cast<uint32_t>(nup.aoc_packages().size());

        // Count Zstd RomFS files > 64 MiB (which would trigger Switch 2 SD cache duplication in Direct Load)
        constexpr uint64_t kCacheThreshold = 64ull << 20;
        const auto rom_indices = nup.all_romfs_file_indices();
        for (uint64_t fi : rom_indices) {
            const auto& fe = nup.files()[size_t(fi)];
            if (fe.codec == 1 && fe.size > kCacheThreshold) {
                ++res.zstd_large_count;
                res.zstd_large_bytes += fe.size;
                res.zstd_large_stored += fe.stored;
            }
        }

        // Automatic mode classification
        const bool is_sw1_tid = (res.title_id >> 56) == 0x01;
        if (is_sw1_tid) {
            res.recommended_mode = "layeredfs";
            res.reason = "sw1_title_id";
        } else if (res.npdm.valid && !res.npdm.is_64bit) {
            res.recommended_mode = "layeredfs";
            res.reason = "npdm_32bit";
        } else if (res.npdm.valid && res.npdm.uses_nvdrv) {
            res.recommended_mode = "layeredfs";
            res.reason = "npdm_nvdrv";
        } else {
            res.recommended_mode = "direct";
            res.reason = "sw2_native";
        }

        if (res.recommended_mode == "layeredfs") {
            nx2link::Sw1ExtractInfo ex;
            ex.title_id = res.base_title_id;
            ex.kind = ((res.title_id >> 56) == 0x04) ? 2 : (res.npdm.is_64bit ? 1 : 4);
            ex.aspace = res.npdm.aspace;
            ex.sys_res_mb = res.npdm.sys_res_mb;
            ex.special_svcs = res.npdm.special_svcs;
            res.donor_reqs_en = nx2link::format_sw1_donor_reqs(ex, true);
        }
        return res;
    }

    if (is_pfs0 || is_xci) {
        const std::string kpath = find_prod_keys(keys_path_arg, {});
        if (kpath.empty()) {
            throw std::runtime_error("prod.keys is required to inspect NSP/NSZ/XCI files (pass --keys or place in ~/.switch/prod.keys)");
        }
        nx2link::KeySet keys;
        std::string err;
        if (!nx2link::load_prod_keys(fs::u8path(kpath), keys, err)) {
            throw std::runtime_error("Failed to load prod.keys: " + err);
        }
        nx2link::Sw1Metadata meta;
        if (!nx2link::read_sw1_metadata(in, keys, meta, err)) {
            throw std::runtime_error("Failed to read container metadata: " + err);
        }
        res.format = meta.container == nx2link::ContainerKind::Xci ? "xci"
                   : (meta.container == nx2link::ContainerKind::Nsz ? "nsz" : "nsp");
        res.title_id = meta.title_id;
        res.base_title_id = meta.is_dlc ? nx2link::aoc_application_of(meta.title_id)
                                        : (meta.base_title_id ? meta.base_title_id : (meta.title_id & ~0xFFFull));
        res.title = meta.title.empty() ? input_path.stem().u8string() : flat_line(meta.title);
        res.publisher = flat_line(meta.publisher);
        res.version = flat_line(meta.display_version);
        res.is_update = meta.is_update;
        res.is_dlc = meta.is_dlc;
        if (!meta.icon.empty()) {
            res.has_icon = true;
            res.icon = std::move(meta.icon);
        }
        res.recommended_mode = "layeredfs";
        res.reason = "sw1_container";
        if (!meta.is_update && !meta.is_dlc) {
            std::string perr;
            nx2link::list_sw1_programs(in, keys, res.sw1_programs, perr);
            std::vector<uint8_t> npdm_bytes;
            bool has_sparse = false;
            std::string nerr;
            if (nx2link::read_sw1_program_npdm(in, keys, npdm_bytes, has_sparse, nerr)) {
                res.npdm = parse_npdm_detail(npdm_bytes.data(), npdm_bytes.size());
            }
            if (res.sw1_programs.size() > 1) {
                res.recommended_mode = "layeredfs";
                res.reason = "sw1_multiprogram";
            } else if (res.npdm.valid && !res.npdm.is_64bit) {
                res.recommended_mode = "layeredfs";
                res.reason = "npdm_32bit";
            } else if (has_sparse) {
                res.recommended_mode = "layeredfs";
                res.reason = "sw1_sparse";
            } else if (res.npdm.valid && res.npdm.is_64bit) {
                res.recommended_mode = "direct";
                res.reason = (res.format == "nsz") ? "sw1_direct_nsz" : "sw1_direct";
            }
            if (res.npdm.valid) {
                nx2link::Sw1ExtractInfo ex;
                ex.title_id = res.base_title_id;
                ex.kind = res.npdm.is_64bit ? 1 : 4;
                ex.aspace = res.npdm.aspace;
                ex.sys_res_mb = res.npdm.sys_res_mb;
                ex.special_svcs = res.npdm.special_svcs;
                ex.save_size = meta.save_size;
                ex.journal_size = meta.journal_size;
                res.donor_reqs_en = nx2link::format_sw1_donor_reqs(ex, true);
            }
        }
        return res;
    }

    throw std::runtime_error("Unrecognized container format (expected NUP, NSP, NSZ, or XCI)");
}

// Streams a Zstd-compressed NUP file directly into LZ4B (64 KiB blocks) in PartedWriter,
// verifying the uncompressed SHA-256 against fe.hash and returning the new stored extent size.
uint64_t repack_file_zstd_to_lz4b(FastInputReader& reader, const NupFileEntry& fe, PartedWriter& out,
                                  uint64_t& global_done, uint64_t global_total,
                                  const std::chrono::steady_clock::time_point& t0,
                                  uint64_t& last_emit, const std::string& stage_label) {
    constexpr uint32_t kShift = 16; // 64 KiB blocks
    constexpr size_t kBlock = size_t{1} << kShift;
    const uint64_t extent_start = out.tell();
    if (fe.size == 0) return 0;

    const uint32_t num_blocks = static_cast<uint32_t>((fe.size + kBlock - 1) / kBlock);
    const uint64_t hdr_table_bytes = 16ull + (uint64_t(num_blocks) + 1ull) * 8ull;

    // Reserve LZ4B header + offset table at extent_start
    out.write_zeros(hdr_table_bytes);
    std::vector<uint64_t> offsets(size_t(num_blocks) + 1, 0);
    offsets[0] = hdr_table_bytes;

    std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> zctx(ZSTD_createDCtx(), ZSTD_freeDCtx);
    if (!zctx) throw std::runtime_error("Failed to allocate Zstd decoder");
    ZSTD_DCtx_setParameter(zctx.get(), ZSTD_d_windowLogMax, 26);

    Sha256Stream sha;
    std::vector<uint8_t> in_buf(1u << 20);
    std::vector<uint8_t> blk_plain(kBlock);
    std::vector<uint8_t> blk_comp(kBlock);
    size_t blk_fill = 0;
    uint32_t blk_idx = 0;
    uint64_t rel_cursor = hdr_table_bytes;
    uint64_t src_pos = 0;
    uint64_t total_uncomp = 0;
    size_t rc = 1;

    auto flush_block = [&]() {
        if (blk_fill == 0) return;
        if (blk_idx >= num_blocks) throw std::runtime_error("Zstd output exceeded declared file size");
        sha.update(blk_plain.data(), blk_fill);
        const size_t csz = nx2prep::lz4_compress_block(blk_plain.data(), blk_fill, blk_comp.data(), blk_fill);
        if (csz > 0 && csz < blk_fill) {
            out.write(blk_comp.data(), csz);
            rel_cursor += csz;
        } else {
            out.write(blk_plain.data(), blk_fill);
            rel_cursor += blk_fill;
        }
        ++blk_idx;
        offsets[blk_idx] = rel_cursor;
        global_done += blk_fill;
        total_uncomp += blk_fill;
        blk_fill = 0;
        if (global_done - last_emit >= (8u << 20) || global_done >= global_total) {
            last_emit = global_done;
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const double mbps = secs > 0.05 ? (double(global_done) / double(1u << 20)) / secs : 0.0;
            emit_progress(stage_label, global_done, global_total, mbps);
        }
    };

    while (src_pos < fe.stored) {
        check_cancel();
        const size_t n = size_t(std::min<uint64_t>(in_buf.size(), fe.stored - src_pos));
        reader.read(fe.at + src_pos, in_buf.data(), n);
        src_pos += n;
        ZSTD_inBuffer zin{in_buf.data(), n, 0};
        while (zin.pos < zin.size) {
            ZSTD_outBuffer zout{blk_plain.data() + blk_fill, kBlock - blk_fill, 0};
            const size_t before = zin.pos;
            rc = ZSTD_decompressStream(zctx.get(), &zout, &zin);
            if (ZSTD_isError(rc)) {
                throw std::runtime_error(std::string("Zstd decompression error during LZ4B repack: ") + ZSTD_getErrorName(rc));
            }
            blk_fill += zout.pos;
            if (blk_fill == kBlock) flush_block();
            if (!zout.pos && before == zin.pos) throw std::runtime_error("Truncated Zstd stream during LZ4B repack");
        }
    }
    flush_block();
    if (rc != 0 || total_uncomp != fe.size || blk_idx != num_blocks) {
        throw std::runtime_error("Incomplete Zstd file during LZ4B repack");
    }
    const auto got_hash = sha.finish();
    if (got_hash != fe.hash) {
        throw std::runtime_error("SHA-256 mismatch while repacking Zstd file to LZ4B");
    }

    // Build and patch LZ4B header + offset table at extent_start
    std::vector<uint8_t> hdr_tbl(size_t(hdr_table_bytes), 0);
    std::memcpy(hdr_tbl.data(), "LZ4B", 4);
    wr32(hdr_tbl.data() + 4, kShift);
    wr32(hdr_tbl.data() + 8, num_blocks);
    wr32(hdr_tbl.data() + 12, 0);
    for (uint32_t i = 0; i <= num_blocks; ++i) {
        wr64(hdr_tbl.data() + 16 + size_t(i) * 8, offsets[i]);
    }
    out.patch_at(extent_start, hdr_tbl.data(), hdr_tbl.size());
    return rel_cursor;
}

// Installs a Switch 2 NUP for Direct Load: copies verbatim or repacks Zstd RomFS files > threshold to LZ4B.
struct DirectInstallStats {
    fs::path output_path;
    uint64_t output_bytes{0};
    uint32_t repacked_files{0};
    bool split_fat32{false};
};

DirectInstallStats install_nup_direct(const NupReader& nup, const fs::path& dst_nup,
                                      uint64_t fat32_part_size, const std::string& repack_mode) {
    DirectInstallStats stats;
    stats.output_path = dst_nup;
    stats.split_fat32 = (fat32_part_size > 0);

    const uint64_t threshold = (repack_mode == "always") ? (64ull << 10) : (64ull << 20);
    std::set<uint64_t> to_repack;
    if (repack_mode != "never") {
        const auto rom_indices = nup.all_romfs_file_indices();
        for (uint64_t fi : rom_indices) {
            const auto& fe = nup.files()[size_t(fi)];
            if (fe.codec == 1 && fe.size > threshold) to_repack.insert(fi);
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    FastInputReader reader(nup.input());
    std::vector<uint8_t> copy_buf(4u << 20);

    // Fast path: no repacking needed -> straight streaming copy (single or FAT32 split)
    if (to_repack.empty()) {
        const uint64_t total = nup.input().size();
        const uint64_t part_sz = (fat32_part_size > 0 && total >= fat32_part_size) ? fat32_part_size : 0;
        stats.split_fat32 = (part_sz > 0);
        PartedWriter out;
        out.open(dst_nup, part_sz);
        uint64_t pos = 0, last_emit = 0;
        const std::string label = part_sz ? "Copying NUP (FAT32 split)" : "Copying NUP";
        emit_progress(label, 0, total, 0.0);
        try {
            while (pos < total) {
                check_cancel();
                const size_t n = size_t(std::min<uint64_t>(copy_buf.size(), total - pos));
                reader.read(pos, copy_buf.data(), n);
                out.write(copy_buf.data(), n);
                pos += n;
                if (pos - last_emit >= (8u << 20) || pos >= total) {
                    last_emit = pos;
                    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    const double mbps = secs > 0.05 ? (double(pos) / double(1u << 20)) / secs : 0.0;
                    emit_progress(label, pos, total, mbps);
                }
            }
            out.close();
        } catch (...) {
            out.close();
            std::error_code ec;
            fs::remove_all(dst_nup, ec);
            throw;
        }
        stats.output_bytes = total;
        return stats;
    }

    // Repack path: keep header + TOC structure identical, stream package meta blocks + file payloads,
    // converting selected Zstd RomFS files into LZ4B (codec 2) on the fly with zero temp files.
    const auto& orig_toc = nup.toc();
    std::vector<uint8_t> new_toc = orig_toc;
    std::vector<uint8_t> new_hdr = nup.header();

    uint64_t work_total = 0;
    for (const auto& pk : nup.packages()) work_total += pk.meta_size;
    for (size_t i = 0; i < nup.files().size(); ++i) {
        work_total += to_repack.count(i) ? nup.files()[i].size : nup.files()[i].stored;
    }

    // If FAT32 is active, check whether output might exceed fat32_part_size (conservative estimate)
    uint64_t est_out = 0x80 + orig_toc.size();
    for (const auto& pk : nup.packages()) est_out += pk.meta_size;
    for (size_t i = 0; i < nup.files().size(); ++i) {
        est_out += to_repack.count(i) ? (nup.files()[i].size + (nup.files()[i].size / 4096) + 4096)
                                      : nup.files()[i].stored;
    }
    const uint64_t part_sz = (fat32_part_size > 0 && est_out >= fat32_part_size) ? fat32_part_size : 0;
    stats.split_fat32 = (part_sz > 0);

    PartedWriter out;
    out.open(dst_nup, part_sz);
    const std::string label = part_sz ? "Repacking NUP to LZ4B (FAT32 split)" : "Repacking NUP to LZ4B";
    emit_progress(label, 0, work_total, 0.0);

    uint64_t done = 0, last_emit = 0;
    try {
        const uint64_t toc_at = 0x80;
        const uint64_t blob_at = toc_at + new_toc.size();
        out.write_zeros(blob_at);

        // 1) Copy all package metadata blocks and update meta_at in new_toc
        for (size_t i = 0; i < nup.packages().size(); ++i) {
            check_cancel();
            const auto& pk = nup.packages()[i];
            if (pk.meta_size == 0) continue;
            const uint64_t new_meta_at = out.tell();
            std::vector<uint8_t> mb(pk.meta_size);
            reader.read(pk.meta_at, mb.data(), mb.size());
            out.write(mb.data(), mb.size());
            wr64(new_toc.data() + 0x30 + i * 0x40 + 0x20, new_meta_at);
            done += pk.meta_size;
        }

        // 2) Copy or repack all file entries in TOC order and update offset / stored / codec
        const uint64_t foff = nup.files_off();
        for (size_t i = 0; i < nup.files().size(); ++i) {
            check_cancel();
            const auto& fe = nup.files()[i];
            uint8_t* rec = new_toc.data() + foff + uint64_t(i) * 0x50;
            const uint64_t new_at = out.tell();

            if (to_repack.count(i)) {
                const uint64_t new_stored = repack_file_zstd_to_lz4b(reader, fe, out, done, work_total, t0, last_emit, label);
                wr64(rec + 16, new_at);
                wr64(rec + 24, new_stored);
                rec[0x40] = 2; // LZ4B
                ++stats.repacked_files;
            } else {
                uint64_t pos = 0;
                while (pos < fe.stored) {
                    check_cancel();
                    const size_t n = size_t(std::min<uint64_t>(copy_buf.size(), fe.stored - pos));
                    reader.read(fe.at + pos, copy_buf.data(), n);
                    out.write(copy_buf.data(), n);
                    pos += n;
                    done += n;
                    if (done - last_emit >= (8u << 20) || done >= work_total) {
                        last_emit = done;
                        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                        const double mbps = secs > 0.05 ? (double(done) / double(1u << 20)) / secs : 0.0;
                        emit_progress(label, done, work_total, mbps);
                    }
                }
                wr64(rec + 16, new_at);
                wr64(rec + 24, fe.stored);
                rec[0x40] = fe.codec;
            }
        }

        const uint64_t total_size = out.tell();
        const auto toc_sha = nx2link::digest256(new_toc.data(), new_toc.size());
        std::memcpy(new_hdr.data(), "NUP\x01", 4);
        wr64(new_hdr.data() + 8, toc_at);
        wr64(new_hdr.data() + 16, new_toc.size());
        std::memcpy(new_hdr.data() + 0x18, toc_sha.data(), 32);
        wr64(new_hdr.data() + 0x38, blob_at);
        wr64(new_hdr.data() + 0x40, total_size);
        wr32(new_hdr.data() + 0x48, uint32_t(nup.packages().size()));

        out.patch_at(0, new_hdr.data(), new_hdr.size());
        out.patch_at(toc_at, new_toc.data(), new_toc.size());
        out.close();
        stats.output_bytes = total_size;
        emit_progress(label, work_total, work_total, 0.0);
    } catch (...) {
        out.close();
        std::error_code ec;
        fs::remove_all(dst_nup, ec);
        throw;
    }
    return stats;
}

// Writes info.txt in the exact format expected by FluFiNX2's read_extracted_sw1_info().
void write_layered_info_txt(const fs::path& path, const nx2link::Sw1ExtractInfo& info) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot write info.txt");
    out << "title_id=" << hex16(info.title_id) << "\n";
    out << "kind=" << info.kind << "\n";
    out << "aspace=" << info.aspace << "\n";
    out << "save=" << info.save_size << "\n";
    out << "journal=" << info.journal_size << "\n";
    out << "romfs_dir=" << (info.romfs_is_dir ? 1 : 0) << "\n";
    char fhex[8];
    std::snprintf(fhex, sizeof(fhex), "%02x", unsigned(info.npdm_flags));
    out << "npdm_flags=" << fhex << "\n";
    out << "sys_res_mb=" << info.sys_res_mb << "\n";
    if (!info.special_svcs.empty()) out << "special_svcs=" << info.special_svcs << "\n";
    if (!info.title.empty()) out << "title=" << flat_line(info.title) << "\n";
    if (!info.publisher.empty()) out << "publisher=" << flat_line(info.publisher) << "\n";
    if (!info.version.empty()) out << "version=" << flat_line(info.version) << "\n";
    out.close();
    if (!out) throw std::runtime_error("Failed to flush info.txt");
}

struct NupRomfsPlan {
    struct Piece { uint64_t idx; uint64_t offset; uint64_t size; };
    std::vector<Piece> order;
    std::vector<uint8_t> rhead;
    std::vector<uint8_t> tparts[4];
    uint64_t data_pos{0};
    uint64_t tables_at{0};
    uint64_t total_size{0};
};

NupRomfsPlan build_nup_romfs_plan(const NupReader& nup, const std::map<std::string, uint64_t>& romfs_map) {
    auto rom_hash = [](uint32_t parent, const std::string& name) {
        uint32_t h = parent ^ 123456789u;
        for (char ch : name) {
            h = (h >> 5) | (h << 27);
            h ^= uint8_t(ch);
        }
        return h;
    };
    auto rom_buckets = [](uint32_t n) {
        if (n < 3) return 3u;
        if (n < 19) return n | 1u;
        while (n % 2 == 0 || n % 3 == 0 || n % 5 == 0 || n % 7 == 0 || n % 11 == 0 || n % 13 == 0 || n % 17 == 0) ++n;
        return n;
    };
    auto pad4 = [](uint64_t n) { return (n + 3) & ~uint64_t{3}; };

    struct RomFile { std::string name; uint64_t size; uint64_t idx; };
    struct RomDir { std::string name; int parent{}; std::vector<int> subs; std::vector<RomFile> files; };
    struct Node {
        std::map<std::string, std::unique_ptr<Node>> dirs;
        std::map<std::string, std::pair<uint64_t, uint64_t>> files;
    };
    Node root;
    for (const auto& [rpath, fidx] : romfs_map) {
        const auto& fmeta = nup.files()[size_t(fidx)];
        Node* d = &root;
        size_t at = 0;
        for (;;) {
            const size_t sl = rpath.find('/', at);
            if (sl == std::string::npos) {
                const std::string nm = rpath.substr(at);
                if (d->dirs.count(nm)) throw std::runtime_error("RomFS file/dir conflict: " + rpath);
                d->files[nm] = {fmeta.size, fidx};
                break;
            }
            const std::string nm = rpath.substr(at, sl - at);
            if (d->files.count(nm)) throw std::runtime_error("RomFS dir/file conflict: " + rpath);
            auto& next = d->dirs[nm];
            if (!next) next = std::make_unique<Node>();
            d = next.get();
            at = sl + 1;
        }
    }

    std::vector<RomDir> dirs(1);
    std::vector<const Node*> nodes{&root};
    for (size_t k = 0; k < nodes.size(); ++k) {
        for (const auto& [nm, ch] : nodes[k]->dirs) {
            RomDir rd;
            rd.name = nm;
            rd.parent = int(k);
            dirs.push_back(std::move(rd));
            dirs[k].subs.push_back(int(dirs.size()) - 1);
            nodes.push_back(ch.get());
        }
        for (const auto& [nm, entry] : nodes[k]->files) {
            dirs[k].files.push_back({nm, entry.first, entry.second});
        }
    }

    std::vector<uint32_t> dir_at(dirs.size());
    uint32_t dat = 0;
    for (size_t k = 0; k < dirs.size(); ++k) {
        dir_at[k] = dat;
        dat += uint32_t(0x18 + pad4(dirs[k].name.size()));
    }
    const uint32_t dirs_size = dat;

    NupRomfsPlan plan;
    std::vector<std::vector<uint32_t>> file_at(dirs.size());
    std::vector<std::vector<uint64_t>> file_off(dirs.size());
    uint32_t fat = 0;
    size_t nfiles = 0;
    for (size_t k = 0; k < dirs.size(); ++k) {
        for (const auto& rf : dirs[k].files) {
            plan.data_pos = (plan.data_pos + 15) & ~uint64_t{15};
            file_at[k].push_back(fat);
            file_off[k].push_back(plan.data_pos);
            plan.order.push_back({rf.idx, plan.data_pos, rf.size});
            fat += uint32_t(0x20 + pad4(rf.name.size()));
            plan.data_pos += rf.size;
            ++nfiles;
        }
    }
    const uint32_t files_size = fat;
    constexpr uint32_t kNone = 0xFFFFFFFFu;
    std::vector<uint32_t> dir_hash(rom_buckets(uint32_t(dirs.size())), kNone);
    std::vector<uint32_t> file_hash(rom_buckets(uint32_t(nfiles)), kNone);
    std::vector<uint8_t> dir_table(dirs_size, 0), file_table(files_size, 0);

    for (size_t k = 0; k < dirs.size(); ++k) {
        const auto& d = dirs[k];
        uint32_t sibling = kNone;
        if (k) {
            const auto& sibs = dirs[size_t(d.parent)].subs;
            auto it = std::find(sibs.begin(), sibs.end(), int(k));
            if (it + 1 != sibs.end()) sibling = dir_at[size_t(*(it + 1))];
        }
        const uint32_t parent_at = dir_at[size_t(d.parent)];
        const uint32_t h = rom_hash(parent_at, d.name) % uint32_t(dir_hash.size());
        uint8_t* e = dir_table.data() + dir_at[k];
        wr32(e, parent_at);
        wr32(e + 4, sibling);
        wr32(e + 8, d.subs.empty() ? kNone : dir_at[size_t(d.subs[0])]);
        wr32(e + 12, d.files.empty() ? kNone : file_at[k][0]);
        wr32(e + 16, dir_hash[h]);
        wr32(e + 20, uint32_t(d.name.size()));
        if (!d.name.empty()) std::memcpy(e + 0x18, d.name.data(), d.name.size());
        dir_hash[h] = dir_at[k];

        for (size_t j = 0; j < d.files.size(); ++j) {
            const auto& rf = d.files[j];
            const uint32_t fh = rom_hash(dir_at[k], rf.name) % uint32_t(file_hash.size());
            uint8_t* fe = file_table.data() + file_at[k][j];
            wr32(fe, dir_at[k]);
            wr32(fe + 4, j + 1 < d.files.size() ? file_at[k][j + 1] : kNone);
            wr64(fe + 8, file_off[k][j]);
            wr64(fe + 16, rf.size);
            wr32(fe + 24, file_hash[fh]);
            wr32(fe + 28, uint32_t(rf.name.size()));
            if (!rf.name.empty()) std::memcpy(fe + 0x20, rf.name.data(), rf.name.size());
            file_hash[fh] = file_at[k][j];
        }
    }

    plan.tables_at = (0x200 + plan.data_pos + 15) & ~uint64_t{15};
    plan.tparts[0].resize(dir_hash.size() * 4);
    for (size_t k = 0; k < dir_hash.size(); ++k) wr32(plan.tparts[0].data() + 4 * k, dir_hash[k]);
    plan.tparts[1] = std::move(dir_table);
    plan.tparts[2].resize(file_hash.size() * 4);
    for (size_t k = 0; k < file_hash.size(); ++k) wr32(plan.tparts[2].data() + 4 * k, file_hash[k]);
    plan.tparts[3] = std::move(file_table);

    plan.rhead.assign(0x200, 0);
    wr64(plan.rhead.data(), 0x50);
    uint64_t where = plan.tables_at;
    for (int k = 0; k < 4; ++k) {
        wr64(plan.rhead.data() + 8 + 16 * k, where);
        wr64(plan.rhead.data() + 16 + 16 * k, plan.tparts[k].size());
        where += plan.tparts[k].size();
    }
    wr64(plan.rhead.data() + 0x48, 0x200);
    plan.total_size = where;
    return plan;
}

void stream_nup_file(FastInputReader& reader, ZSTD_DCtx* zctx,
                     std::vector<uint8_t>& in_buf, std::vector<uint8_t>& out_buf,
                     const NupFileEntry& f, const std::function<void(const uint8_t*, size_t)>& sink,
                     const std::function<void(uint64_t)>& on_bytes) {
    if (f.size == 0) return;
    if (f.codec == 0) {
        if (f.stored != f.size) throw std::runtime_error("Raw file size mismatch in NUP");
        uint64_t pos = 0;
        while (pos < f.size) {
            check_cancel();
            const size_t n = size_t(std::min<uint64_t>(in_buf.size(), f.size - pos));
            reader.read(f.at + pos, in_buf.data(), n);
            sink(in_buf.data(), n);
            pos += n;
            on_bytes(n);
        }
        return;
    }
    if (f.codec == 1) {
        ZSTD_DCtx_reset(zctx, ZSTD_reset_session_only);
        ZSTD_DCtx_setParameter(zctx, ZSTD_d_windowLogMax, 26);
        uint64_t pos = 0, produced = 0;
        size_t rc = 1;
        while (pos < f.stored) {
            check_cancel();
            const size_t n = size_t(std::min<uint64_t>(in_buf.size(), f.stored - pos));
            reader.read(f.at + pos, in_buf.data(), n);
            pos += n;
            ZSTD_inBuffer zin{in_buf.data(), n, 0};
            while (zin.pos < zin.size) {
                ZSTD_outBuffer zout{out_buf.data(), out_buf.size(), 0};
                const size_t before = zin.pos;
                rc = ZSTD_decompressStream(zctx, &zout, &zin);
                if (ZSTD_isError(rc)) throw std::runtime_error(std::string("Zstd error: ") + ZSTD_getErrorName(rc));
                if (zout.pos > 0) {
                    sink(out_buf.data(), zout.pos);
                    produced += zout.pos;
                    on_bytes(zout.pos);
                }
                if (!zout.pos && before == zin.pos) throw std::runtime_error("Truncated Zstd stream in NUP");
            }
        }
        if (rc != 0 || produced != f.size) throw std::runtime_error("Incomplete Zstd file in NUP");
        return;
    }
    if (f.codec == 2) {
        uint8_t hdr[16];
        reader.read(f.at, hdr, sizeof(hdr));
        uint32_t shift = 0, num_blocks = 0;
        if (nx2_lz4b_parse_header(hdr, f.stored, f.size, &shift, &num_blocks) != 0) {
            throw std::runtime_error("Invalid LZ4B header in NUP");
        }
        const uint64_t bsize = uint64_t{1} << shift;
        const uint64_t table_end = 16ull + (uint64_t(num_blocks) + 1ull) * 8ull;
        std::vector<uint8_t> raw_offs(257 * 8);
        uint64_t got = 0;
        for (uint32_t base = 0; base < num_blocks; base += 256u) {
            check_cancel();
            const uint32_t batch = std::min<uint32_t>(256u, num_blocks - base);
            reader.read(f.at + 16ull + uint64_t(base) * 8ull, raw_offs.data(), (uint64_t(batch) + 1ull) * 8ull);
            for (uint32_t j = 0; j < batch; ++j) {
                const uint64_t boff = rd64(raw_offs.data() + size_t(j) * 8u);
                const uint64_t bend = rd64(raw_offs.data() + size_t(j + 1u) * 8u);
                const uint64_t rlen = std::min<uint64_t>(bsize, f.size - got);
                if (boff < table_end || bend < boff || bend > f.stored) throw std::runtime_error("Invalid LZ4B table in NUP");
                const uint64_t blen = bend - boff;
                if (blen == 0 || blen > rlen) throw std::runtime_error("Invalid LZ4B block in NUP");
                if (blen == rlen) {
                    reader.read(f.at + boff, out_buf.data(), size_t(rlen));
                } else {
                    reader.read(f.at + boff, in_buf.data(), size_t(blen));
                    if (nx2_lz4_decompress_safe(in_buf.data(), size_t(blen), out_buf.data(), size_t(rlen)) != 0) {
                        throw std::runtime_error("Corrupted LZ4B block in NUP");
                    }
                }
                sink(out_buf.data(), size_t(rlen));
                got += rlen;
                on_bytes(rlen);
            }
        }
        if (got != f.size) throw std::runtime_error("Incomplete LZ4B file in NUP");
        return;
    }
    throw std::runtime_error("Unsupported codec in NUP");
}

void write_nup_romfs_plan(const NupReader& nup, const NupRomfsPlan& plan, const fs::path& dst_path,
                          uint64_t part_sz, FastInputReader& reader, ZSTD_DCtx* zctx,
                          std::vector<uint8_t>& in_buf, std::vector<uint8_t>& out_buf,
                          const std::function<void(uint64_t)>& on_bytes) {
    PartedWriter rf;
    rf.open(dst_path, part_sz);
    rf.write(plan.rhead.data(), plan.rhead.size());
    uint64_t cur = 0;
    for (const auto& pc : plan.order) {
        check_cancel();
        if (pc.offset > cur) rf.write_zeros(pc.offset - cur);
        stream_nup_file(reader, zctx, in_buf, out_buf, nup.files()[size_t(pc.idx)], [&](const uint8_t* p, size_t n) {
            rf.write(p, n);
        }, on_bytes);
        cur = pc.offset + pc.size;
    }
    if (plan.tables_at > 0x200 + plan.data_pos) rf.write_zeros(plan.tables_at - 0x200 - plan.data_pos);
    for (int k = 0; k < 4; ++k) {
        if (!plan.tparts[k].empty()) rf.write(plan.tparts[k].data(), plan.tparts[k].size());
    }
    rf.close();
}

// Extracts a NUP (single or split) directly into FluFiNX2 LayeredFS layout:
//   <out_dir>/exefs/ (+ .stub), <out_dir>/romfs.bin (single or FAT32 split 00, 01...),
//   <out_dir>/icon.jpg, <out_dir>/info.txt
uint64_t extract_nup_to_layered(const NupReader& nup, const fs::path& out_dir,
                                uint64_t fat32_part_size, nx2link::Sw1ExtractInfo& info) {
    auto [pkg, exefs_map] = nup.program();
    auto romfs_map = nup.romfs();
    auto meta = nup.extract_metadata();
    const NupRomfsPlan plan = build_nup_romfs_plan(nup, romfs_map);

    uint64_t total_bytes = plan.order.empty() ? 0 : plan.total_size;
    for (const auto& [nm, fidx] : exefs_map) total_bytes += nup.files()[size_t(fidx)].size;

    std::error_code ec;
    fs::remove_all(out_dir / "exefs", ec);
    fs::remove_all(out_dir / "romfs.bin", ec);
    fs::remove_all(out_dir / "romfs", ec);
    fs::remove(out_dir / "info.txt", ec);
    fs::create_directories(out_dir / "exefs", ec);

    FastInputReader reader(nup.input());
    std::vector<uint8_t> in_buf(4u << 20), out_buf(2u << 20);
    std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> zctx(ZSTD_createDCtx(), ZSTD_freeDCtx);
    if (!zctx) throw std::runtime_error("Cannot allocate Zstd decoder");

    const auto t0 = std::chrono::steady_clock::now();
    uint64_t done = 0, last_emit = 0;
    auto report = [&](const std::string& stage, uint64_t delta) {
        done += delta;
        if (done - last_emit < (8u << 20) && done < total_bytes) return;
        last_emit = done;
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double mbps = secs > 0.05 ? (double(done) / double(1u << 20)) / secs : 0.0;
        emit_progress(stage, done, total_bytes, mbps);
    };

    try {
        emit_progress("Extracting ExeFS (LayeredFS)", 0, total_bytes, 0.0);
        for (const auto& [nm, fidx] : exefs_map) {
            const fs::path dst = out_dir / "exefs" / fs::u8path(nm);
            std::ofstream out(dst, std::ios::binary | std::ios::trunc);
            if (!out) throw std::runtime_error("Cannot create exefs/" + nm);
            stream_nup_file(reader, zctx.get(), in_buf, out_buf, nup.files()[size_t(fidx)], [&](const uint8_t* p, size_t n) {
                out.write(reinterpret_cast<const char*>(p), std::streamsize(n));
                if (!out) throw std::runtime_error("Failed to write exefs/" + nm);
            }, [&](uint64_t d) { report("Extracting ExeFS (LayeredFS)", d); });
            out.close();
        }

        static const char* const kStubMods[] = {
            "rtld", "main", "subsdk0", "subsdk1", "subsdk2", "subsdk3",
            "subsdk4", "subsdk5", "subsdk6", "subsdk7", "subsdk8", "subsdk9", "sdk"
        };
        for (const char* m : kStubMods) {
            if (!fs::exists(out_dir / "exefs" / m, ec)) {
                std::ofstream sf(out_dir / "exefs" / (std::string(m) + ".stub"), std::ios::binary);
            }
        }

        // Populate complete Sw1ExtractInfo including title/publisher/version/NPDM fields
        info = {};
        info.title_id = pkg.title & ~0xFFFull;
        info.kind = ((pkg.title >> 56) == 0x04) ? 2 : 1;
        info.aspace = -1;
        info.title = meta.title;
        info.publisher = meta.publisher;
        info.version = meta.version;
        {
            std::ifstream nf(out_dir / "exefs" / "main.npdm", std::ios::binary);
            if (nf) {
                std::vector<uint8_t> npdm((std::istreambuf_iterator<char>(nf)), std::istreambuf_iterator<char>());
                const auto nd = parse_npdm_detail(npdm.data(), npdm.size());
                if (nd.valid) {
                    info.npdm_flags = nd.flags;
                    info.aspace = nd.aspace;
                    if (!nd.is_64bit && info.kind == 1) info.kind = 4;
                    info.sys_res_mb = nd.sys_res_mb;
                    info.special_svcs = nd.special_svcs;
                }
            }
        }
        if (!meta.icon.empty()) {
            std::ofstream ic(out_dir / "icon.jpg", std::ios::binary | std::ios::trunc);
            if (ic) ic.write(reinterpret_cast<const char*>(meta.icon.data()), std::streamsize(meta.icon.size()));
        }

        if (!plan.order.empty()) {
            const fs::path rpath = out_dir / "romfs.bin";
            const uint64_t part_sz = (fat32_part_size > 0 && plan.total_size >= fat32_part_size) ? fat32_part_size : 0;
            const std::string rlabel = part_sz ? "Extracting RomFS (FAT32 split)" : "Extracting RomFS (LayeredFS)";
            write_nup_romfs_plan(nup, plan, rpath, part_sz, reader, zctx.get(), in_buf, out_buf,
                                 [&](uint64_t d) { report(rlabel, d); });
        }

        write_layered_info_txt(out_dir / "info.txt", info);
        emit_progress("LayeredFS extraction complete", total_bytes, total_bytes, 0.0);
        return total_bytes;
    } catch (...) {
        fs::remove_all(out_dir, ec);
        throw;
    }
}

// Extracts embedded NUP add-on content (DLC, kind == 2) packages into <aoc_dir>/<index:04x>/00, 01... + .ok
// in the exact parted RomFS layout expected by FluFiNX2's LayeredFS standin module (lfs_core.h, standinAoc).
uint64_t extract_nup_aocs_to_layered(const NupReader& nup, const fs::path& aoc_dir,
                                     uint64_t aoc_part_size, bool force, uint32_t& dlcs_installed) {
    const auto aocs = nup.aoc_packages();
    if (aocs.empty()) return 0;

    // Always use a non-zero part size so PartedWriter creates <aoc_dir>/<index:04x>/00, 01... (required by standinAoc)
    const uint64_t part_sz = aoc_part_size ? aoc_part_size : nx2link::PartedFile::kFat32PartSize;
    std::vector<std::pair<uint32_t, NupRomfsPlan>> plans;
    plans.reserve(aocs.size());
    uint64_t total_bytes = 0;
    for (const auto& [aoc_idx, files_map] : aocs) {
        auto plan = build_nup_romfs_plan(nup, files_map);
        total_bytes += plan.total_size;
        plans.emplace_back(aoc_idx, std::move(plan));
    }

    std::error_code ec;
    fs::create_directories(aoc_dir, ec);

    FastInputReader reader(nup.input());
    std::vector<uint8_t> in_buf(4u << 20), out_buf(2u << 20);
    std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> zctx(ZSTD_createDCtx(), ZSTD_freeDCtx);
    if (!zctx) throw std::runtime_error("Cannot allocate Zstd decoder");

    const auto t0 = std::chrono::steady_clock::now();
    uint64_t done = 0, last_emit = 0, written = 0;
    for (size_t i = 0; i < plans.size(); ++i) {
        check_cancel();
        const uint32_t aoc_idx = plans[i].first;
        const auto& plan = plans[i].second;
        char idx_hex[8];
        std::snprintf(idx_hex, sizeof idx_hex, "%04x", unsigned(aoc_idx));
        const fs::path dst = aoc_dir / idx_hex;
        const std::string mark = std::string("nup_aoc=") + idx_hex + "\nsize=" + std::to_string(plan.total_size) + "\n";

        if (!force && fs::is_regular_file(dst / "00", ec)) {
            std::ifstream had(dst / ".ok", std::ios::binary);
            std::string seen((std::istreambuf_iterator<char>(had)), std::istreambuf_iterator<char>());
            if (had && seen == mark) {
                done += plan.total_size;
                ++dlcs_installed;
                continue;
            }
        }

        const std::string label = "Extracting DLC " + std::to_string(i + 1) + "/" + std::to_string(plans.size()) + " (" + idx_hex + ")";
        emit_progress(label, done, total_bytes, 0.0);
        try {
            write_nup_romfs_plan(nup, plan, dst, part_sz, reader, zctx.get(), in_buf, out_buf, [&](uint64_t d) {
                done += d;
                if (done - last_emit < (8u << 20) && done < total_bytes) return;
                last_emit = done;
                const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                const double mbps = secs > 0.05 ? (double(done) / double(1u << 20)) / secs : 0.0;
                emit_progress(label, done, total_bytes, mbps);
            });
            std::ofstream ok(dst / ".ok", std::ios::binary | std::ios::trunc);
            ok << mark;
            ok.close();
            if (!ok) throw std::runtime_error("Failed to write DLC .ok marker for " + std::string(idx_hex));
            written += plan.total_size;
            ++dlcs_installed;
        } catch (...) {
            fs::remove_all(dst, ec);
            throw;
        }
    }
    emit_progress("DLC extraction complete", total_bytes, total_bytes, 0.0);
    return written;
}

int cmd_fs_info(int argc, char** argv) {
    if (argc < 3) throw std::runtime_error("Usage: nx2-prep fs-info <sd_path>");
    const fs::path sd = fs::u8path(argv[2]);
    const auto fi = nx2prep::detect_filesystem(sd);
    std::string games_dir = "/switch/flufinx2/input";
    const auto cfg = read_cfg(sd / "switch" / "flufinx2" / "menu.cfg");
    if (auto it = cfg.find("games"); it != cfg.end() && !it->second.empty()) {
        games_dir = it->second;
    }
    const std::string keys = find_prod_keys({}, sd);
    std::cout << "{\"type\":\"fs_info\",\"fs_type\":\"" << json_escape(fi.fs_type)
              << "\",\"is_fat32\":" << (fi.is_fat32 ? "true" : "false")
              << ",\"free_bytes\":" << fi.free_bytes
              << ",\"total_bytes\":" << fi.total_bytes
              << ",\"games_dir\":\"" << json_escape(games_dir)
              << "\",\"prod_keys\":\"" << json_escape(keys) << "\"}\n";
    return 0;
}

int cmd_inspect(int argc, char** argv) {
    if (argc < 3) throw std::runtime_error("Usage: nx2-prep inspect <input> [--keys <prod.keys>] [--icon-out <path>] [--icons-dir <dir>]");
    const fs::path input_path = fs::u8path(argv[2]);
    std::string keys_arg, icon_out, icons_dir;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--keys" && i + 1 < argc) keys_arg = argv[++i];
        else if (a == "--icon-out" && i + 1 < argc) icon_out = argv[++i];
        else if (a == "--icons-dir" && i + 1 < argc) icons_dir = argv[++i];
    }
    const auto res = inspect_container(input_path, keys_arg);
    if (!icon_out.empty() && !res.icon.empty()) {
        std::error_code ec;
        const fs::path ip = fs::u8path(icon_out);
        if (ip.has_parent_path()) fs::create_directories(ip.parent_path(), ec);
        std::ofstream f(ip, std::ios::binary | std::ios::trunc);
        if (f) f.write(reinterpret_cast<const char*>(res.icon.data()), std::streamsize(res.icon.size()));
    }
    std::cout << "{\"type\":\"inspect\""
              << ",\"format\":\"" << json_escape(res.format) << "\""
              << ",\"split_parts\":" << res.split_parts
              << ",\"total_bytes\":" << res.total_bytes
              << ",\"title_id\":\"" << hex16(res.title_id) << "\""
              << ",\"base_title_id\":\"" << hex16(res.base_title_id) << "\""
              << ",\"title\":\"" << json_escape(res.title) << "\""
              << ",\"publisher\":\"" << json_escape(res.publisher) << "\""
              << ",\"version\":\"" << json_escape(res.version) << "\""
              << ",\"is_update\":" << (res.is_update ? "true" : "false")
              << ",\"is_dlc\":" << (res.is_dlc ? "true" : "false")
              << ",\"has_icon\":" << (res.has_icon ? "true" : "false")
              << ",\"recommended_mode\":\"" << json_escape(res.recommended_mode) << "\""
              << ",\"reason\":\"" << json_escape(res.reason) << "\""
              << ",\"npdm\":{\"valid\":" << (res.npdm.valid ? "true" : "false")
              << ",\"is_64bit\":" << (res.npdm.is_64bit ? "true" : "false")
              << ",\"aspace\":" << res.npdm.aspace
              << ",\"sys_res_mb\":" << res.npdm.sys_res_mb
              << ",\"uses_nvdrv\":" << (res.npdm.uses_nvdrv ? "true" : "false")
              << ",\"special_svcs\":\"" << json_escape(res.npdm.special_svcs) << "\"}"
              << ",\"donor_reqs\":\"" << json_escape(res.donor_reqs_en) << "\""
              << ",\"zstd_large_count\":" << res.zstd_large_count
              << ",\"zstd_large_bytes\":" << res.zstd_large_bytes
              << ",\"zstd_large_stored\":" << res.zstd_large_stored
              << ",\"aoc_count\":" << res.aoc_count
              << ",\"programs\":[";
    for (size_t i = 0; i < res.sw1_programs.size(); ++i) {
        const auto& pe = res.sw1_programs[i];
        std::string picon_path;
        if (!icons_dir.empty() && !pe.icon.empty()) {
            std::error_code ec;
            fs::path idir = fs::u8path(icons_dir);
            fs::create_directories(idir, ec);
            fs::path ip = idir / (hex16(pe.title_id) + "_p" + std::to_string(i) + ".jpg");
            std::ofstream f(ip, std::ios::binary | std::ios::trunc);
            if (f) {
                f.write(reinterpret_cast<const char*>(pe.icon.data()), std::streamsize(pe.icon.size()));
                picon_path = ip.u8string();
            }
        }
        if (i > 0) std::cout << ",";
        std::cout << "{\"index\":" << i
                  << ",\"nca\":\"" << json_escape(pe.nca_name) << "\""
                  << ",\"title_id\":\"" << hex16(pe.title_id) << "\""
                  << ",\"content_index\":" << pe.content_index
                  << ",\"size\":" << pe.size
                  << ",\"title\":\"" << json_escape(pe.title) << "\""
                  << ",\"publisher\":\"" << json_escape(pe.publisher) << "\""
                  << ",\"version\":\"" << json_escape(pe.version) << "\""
                  << ",\"icon_path\":\"" << json_escape(picon_path) << "\"}";
    }
    std::cout << "]}\n";
    return 0;
}

int cmd_install(int argc, char** argv) {
    if (argc < 3) throw std::runtime_error("Usage: nx2-prep install <input> --sd <sd_root> [options]");
    const fs::path input_path = fs::u8path(argv[2]);
    fs::path sd_root;
    std::string mode = "auto";
    std::string fs_mode = "auto";
    std::string repack_mode = "auto";
    std::string games_dir_arg;
    std::string keys_arg;
    std::string update_arg;
    std::string program_arg;
    std::string title_override_arg;
    std::string icon_override_arg;
    std::vector<std::string> dlc_args;
    uint64_t custom_part_size = 0;
    bool force = false;

    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--sd" && i + 1 < argc) sd_root = fs::u8path(argv[++i]);
        else if (a == "--mode" && i + 1 < argc) mode = argv[++i];
        else if (a == "--fs" && i + 1 < argc) fs_mode = argv[++i];
        else if (a == "--repack-lz4b" && i + 1 < argc) repack_mode = argv[++i];
        else if (a == "--games-dir" && i + 1 < argc) games_dir_arg = argv[++i];
        else if (a == "--keys" && i + 1 < argc) keys_arg = argv[++i];
        else if (a == "--update" && i + 1 < argc) update_arg = argv[++i];
        else if (a == "--program" && i + 1 < argc) program_arg = argv[++i];
        else if (a == "--title" && i + 1 < argc) title_override_arg = argv[++i];
        else if (a == "--icon" && i + 1 < argc) icon_override_arg = argv[++i];
        else if (a == "--dlc" && i + 1 < argc) dlc_args.push_back(argv[++i]);
        else if (a == "--part-size" && i + 1 < argc) custom_part_size = std::stoull(argv[++i]);
        else if (a == "--force") force = true;
    }
    if (sd_root.empty()) throw std::runtime_error("Missing required --sd <sd_root>");

    // Sanitize optional title override (single line) and read optional custom icon bytes
    for (char& c : title_override_arg) {
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    }
    while (!title_override_arg.empty() && title_override_arg.front() == ' ') title_override_arg.erase(title_override_arg.begin());
    while (!title_override_arg.empty() && title_override_arg.back() == ' ') title_override_arg.pop_back();

    std::vector<uint8_t> custom_icon_bytes;
    if (!icon_override_arg.empty()) {
        std::ifstream icf(fs::u8path(icon_override_arg), std::ios::binary);
        if (!icf) throw std::runtime_error("Cannot read --icon file: " + icon_override_arg);
        custom_icon_bytes.assign(std::istreambuf_iterator<char>(icf), std::istreambuf_iterator<char>());
        if (custom_icon_bytes.empty()) throw std::runtime_error("Empty --icon file: " + icon_override_arg);
    }

    const auto fs_info = nx2prep::detect_filesystem(sd_root);
    bool is_fat32 = false;
    if (fs_mode == "fat32") is_fat32 = true;
    else if (fs_mode == "exfat") is_fat32 = false;
    else is_fat32 = fs_info.is_fat32;

    const uint64_t part_size = is_fat32 ? (custom_part_size ? custom_part_size : nx2link::PartedFile::kFat32PartSize) : 0;
    nx2link::set_host_large_file_support(!is_fat32);

    const std::string resolved_keys = find_prod_keys(keys_arg, sd_root);
    const auto info = inspect_container(input_path, resolved_keys);

    if (info.is_update && info.format != "nup") {
        throw std::runtime_error("Standalone Switch 1 update cannot be installed without its base game (pass --update with the base game)");
    }
    if (info.is_dlc) {
        throw std::runtime_error("Standalone DLC cannot be installed without its base game (pass --dlc with the base game)");
    }

    std::string chosen_mode = mode == "auto" ? info.recommended_mode : mode;
    if (info.format != "nup" && chosen_mode == "direct") {
        if (info.npdm.valid && !info.npdm.is_64bit) {
            throw std::runtime_error("32-bit Switch 1 games are not supported by Switch 1 Direct; use LayeredFS");
        }
        if (!program_arg.empty()) {
            throw std::runtime_error("Multi-program sub-program selection requires LayeredFS");
        }
    }

    const fs::path nlauncher_root = sd_root / "switch" / "flufinx2";
    const fs::path cache_dir = nlauncher_root / "cache";
    std::error_code ec;
    fs::create_directories(cache_dir, ec);

    // Save icon into FluFiNX2's cache/<tid>.jpg right away for Direct Load (LayeredFS handles per-program icons below)
    if (chosen_mode == "direct") {
        const uint64_t direct_tid = (info.format != "nup" && info.base_title_id) ? info.base_title_id : info.title_id;
        const std::string tid_hex = hex16(direct_tid);
        const auto& icon_src = !custom_icon_bytes.empty() ? custom_icon_bytes : info.icon;
        if (!icon_src.empty() && !tid_hex.empty()) {
            std::ofstream ic(cache_dir / (tid_hex + ".jpg"), std::ios::binary | std::ios::trunc);
            if (ic) ic.write(reinterpret_cast<const char*>(icon_src.data()), std::streamsize(icon_src.size()));
        }
    }

    if (chosen_mode == "direct" && info.format == "nup") {
        std::string games_rel = games_dir_arg;
        if (games_rel.empty()) {
            const auto mcfg = read_cfg(nlauncher_root / "menu.cfg");
            if (auto it = mcfg.find("games"); it != mcfg.end() && !it->second.empty()) games_rel = it->second;
            else games_rel = "/switch/flufinx2/input";
        }
        while (!games_rel.empty() && (games_rel.front() == '/' || games_rel.front() == '\\')) games_rel.erase(games_rel.begin());
        const fs::path games_dir = sd_root / fs::u8path(games_rel);
        fs::create_directories(games_dir, ec);

        std::string base_name = input_path.filename().u8string();
        // If user dropped a split sibling file like Game.nup.00, normalize name to Game.nup
        if (fs::is_regular_file(input_path, ec)) {
            const std::string ext = input_path.extension().u8string();
            if (ext.size() >= 3 && std::all_of(ext.begin() + 1, ext.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                base_name = input_path.stem().u8string();
            }
        }
        if (base_name.size() < 4 || nx2prep::lower_str(base_name.substr(base_name.size() - 4)) != ".nup") {
            base_name += ".nup";
        }
        const fs::path dst_nup = games_dir / fs::u8path(base_name);

        nx2link::Input in(input_path);
        NupReader nup(in);
        const auto stats = install_nup_direct(nup, dst_nup, part_size, repack_mode);

        // Persist Switch 2 Direct mode in SD:/switch/flufinx2/<tid>/game.cfg (preserving existing keys)
        if ((info.title_id >> 56) == 0x04) {
            const fs::path title_dir = nlauncher_root / hex16(info.title_id);
            fs::create_directories(title_dir, ec);
            auto gcfg = read_cfg(title_dir / "game.cfg");
            gcfg["sw2_mode"] = "direct";
            gcfg.erase("force_lfs");
            write_cfg(title_dir / "game.cfg", gcfg);
        }

        std::cout << "{\"type\":\"done\",\"mode\":\"direct\""
                  << ",\"title_id\":\"" << hex16(info.title_id) << "\""
                  << ",\"title\":\"" << json_escape(info.title) << "\""
                  << ",\"output_path\":\"" << json_escape(stats.output_path.u8string()) << "\""
                  << ",\"output_bytes\":" << stats.output_bytes
                  << ",\"repacked_files\":" << stats.repacked_files
                  << ",\"split_fat32\":" << (stats.split_fat32 ? "true" : "false")
                  << ",\"dlcs_installed\":0}\n";
        return 0;
    }

    if (chosen_mode == "direct" && info.format != "nup") {
        std::string games_rel = games_dir_arg;
        if (games_rel.empty()) {
            const auto mcfg = read_cfg(nlauncher_root / "menu.cfg");
            if (auto it = mcfg.find("games"); it != mcfg.end() && !it->second.empty()) games_rel = it->second;
            else games_rel = "/switch/flufinx2/input";
        }
        while (!games_rel.empty() && (games_rel.front() == '/' || games_rel.front() == '\\')) games_rel.erase(games_rel.begin());
        const fs::path games_dir = sd_root / fs::u8path(games_rel);

        const uint64_t direct_tid = info.base_title_id ? info.base_title_id : info.title_id;
        const std::string direct_tid_hex = hex16(direct_tid);
        const std::string effective_title = !title_override_arg.empty() ? title_override_arg : info.title;

        // Build a clean FAT32/exFAT-safe per-game subfolder so base, update and DLCs stay isolated together.
        auto sanitize_dir_name = [&](const std::string& raw) -> std::string {
            std::string out;
            out.reserve(raw.size());
            bool prev_space = false;
            for (unsigned char c : raw) {
                if (c < 0x20 || c == '<' || c == '>' || c == ':' || c == '"' ||
                    c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
                    if (!prev_space && !out.empty()) { out.push_back(' '); prev_space = true; }
                    continue;
                }
                if (c == ' ') {
                    if (!prev_space && !out.empty()) { out.push_back(' '); prev_space = true; }
                    continue;
                }
                out.push_back(char(c));
                prev_space = false;
            }
            while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
            while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
            // Truncate safely on UTF-8 boundary to <= 80 bytes
            if (out.size() > 80) {
                size_t cut = 80;
                while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
                out.resize(cut);
                while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
            }
            return out.empty() ? direct_tid_hex : out;
        };

        const fs::path game_folder = games_dir / fs::u8path(sanitize_dir_name(effective_title));
        fs::create_directories(game_folder, ec);

        auto normalize_pkg_name = [&](const fs::path& src, bool force_nsp_ext) -> std::string {
            std::string name = src.filename().u8string();
            if (fs::is_regular_file(src, ec)) {
                const std::string ext = src.extension().u8string();
                if (ext.size() >= 3 && std::all_of(ext.begin() + 1, ext.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                    name = src.stem().u8string();
                }
            }
            if (force_nsp_ext) {
                const std::string low = nx2prep::lower_str(name);
                if (low.size() >= 4 && low.substr(low.size() - 4) == ".nsz") {
                    name = name.substr(0, name.size() - 4) + ".nsp";
                } else if (low.size() < 4 || low.substr(low.size() - 4) != ".nsp") {
                    name += ".nsp";
                }
            }
            return name;
        };

        auto is_nsz_container = [](const nx2link::Input& pkg_in, const fs::path& src_path) -> bool {
            if (nx2link::detect_container_kind(src_path.filename().u8string()) == nx2link::ContainerKind::Nsz) return true;
            // Also peek PFS0 entries for any .ncz entry in case file was renamed to .nsp
            if (pkg_in.size() < 0x20) return false;
            auto ph = pkg_in.read(0, 0x10);
            if (std::memcmp(ph.data(), "PFS0", 4) != 0) return false;
            const uint32_t cnt = uint32_t(ph[4]) | uint32_t(ph[5]) << 8 | uint32_t(ph[6]) << 16 | uint32_t(ph[7]) << 24;
            const uint32_t ssz = uint32_t(ph[8]) | uint32_t(ph[9]) << 8 | uint32_t(ph[10]) << 16 | uint32_t(ph[11]) << 24;
            if (cnt == 0 || cnt > 4096 || ssz > (4u << 20)) return false;
            const uint64_t need = 0x10 + uint64_t(cnt) * 0x18 + ssz;
            if (need > pkg_in.size()) return false;
            auto tbl = pkg_in.read(0x10 + uint64_t(cnt) * 0x18, ssz);
            std::string cur;
            for (uint8_t b : tbl) {
                if (b == 0) {
                    const std::string low = nx2prep::lower_str(cur);
                    if (low.size() > 4 && low.substr(low.size() - 4) == ".ncz") return true;
                    cur.clear();
                } else {
                    cur.push_back(char(b));
                }
            }
            return false;
        };

        struct PkgTask {
            fs::path src;
            std::string role; // "base" | "update" | "dlc"
            std::string suffix;
            bool is_nsz{};
            uint64_t est_bytes{};
        };
        std::vector<PkgTask> tasks;
        auto add_task = [&](const fs::path& src, const std::string& role, const std::string& suffix) {
            nx2link::Input pin(src);
            const bool nsz = is_nsz_container(pin, src);
            tasks.push_back({src, role, suffix, nsz, pin.size()});
        };
        add_task(input_path, "base", "");
        if (!update_arg.empty()) add_task(fs::u8path(update_arg), "update", "_update");
        for (size_t i = 0; i < dlc_args.size(); ++i) {
            add_task(fs::u8path(dlc_args[i]), "dlc", "_dlc" + std::to_string(i + 1));
        }

        uint64_t grand_total_est = 0;
        for (const auto& t : tasks) grand_total_est += std::max<uint64_t>(t.est_bytes, 1);

        uint64_t total_written = 0;
        uint64_t est_done_before = 0;
        bool any_split = false;
        uint32_t decompressed_nsz = 0;
        uint32_t dlcs_installed = 0;
        fs::path primary_out_path;
        std::vector<std::string> used_names;
        const auto t0 = std::chrono::steady_clock::now();

        for (const auto& task : tasks) {
            check_cancel();
            std::string out_name = normalize_pkg_name(task.src, task.is_nsz);
            if (std::find(used_names.begin(), used_names.end(), nx2prep::lower_str(out_name)) != used_names.end()) {
                const size_t dot = out_name.rfind('.');
                if (dot != std::string::npos) out_name = out_name.substr(0, dot) + task.suffix + out_name.substr(dot);
                else out_name += task.suffix;
            }
            used_names.push_back(nx2prep::lower_str(out_name));
            const fs::path dst_pkg = game_folder / fs::u8path(out_name);
            if (task.role == "base") primary_out_path = dst_pkg;

            nx2link::Input pin(task.src);
            if (task.is_nsz) {
                uint64_t nsp_bytes = 0;
                std::string derr;
                const std::string stage = task.role == "update" ? "Decompressing update NSZ → NSP"
                                        : (task.role == "dlc" ? "Decompressing DLC NSZ → NSP" : "Decompressing NSZ → NSP");
                const bool ok = nx2link::decompress_nsz_to_nsp(
                    pin, dst_pkg, part_size, nsp_bytes,
                    [&](const std::string&, double frac) {
                        check_cancel();
                        const uint64_t cur_done = est_done_before + uint64_t(std::clamp(frac, 0.0, 1.0) * double(task.est_bytes));
                        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                        const double mbps = secs > 0.05 ? (double(total_written + uint64_t(frac * double(task.est_bytes))) / double(1u << 20)) / secs : 0.0;
                        emit_progress(stage, cur_done, grand_total_est, mbps);
                    },
                    derr);
                if (!ok) throw std::runtime_error("NSZ decompression failed (" + task.src.filename().u8string() + "): " + derr);
                total_written += nsp_bytes;
                if (part_size > 0 && nsp_bytes >= part_size) any_split = true;
                ++decompressed_nsz;
            } else {
                const uint64_t pkg_size = pin.size();
                const uint64_t eff_part = (part_size > 0 && pkg_size >= part_size) ? part_size : 0;
                nx2link::PartedFile pf;
                if (!pf.open(dst_pkg, eff_part)) {
                    throw std::runtime_error("Failed to open output container: " + dst_pkg.u8string());
                }
                const std::string stage = task.role == "update" ? "Copying Switch 1 update"
                                        : (task.role == "dlc" ? "Copying Switch 1 DLC" : "Copying Switch 1 Direct container");
                std::vector<uint8_t> buf(4u << 20);
                uint64_t pos = 0;
                uint64_t last_emit = 0;
                try {
                    while (pos < pkg_size) {
                        check_cancel();
                        const size_t take = static_cast<size_t>(std::min<uint64_t>(buf.size(), pkg_size - pos));
                        pin.read(pos, buf.data(), take);
                        if (!pf.write(buf.data(), take)) {
                            throw std::runtime_error("Write failed for " + dst_pkg.u8string());
                        }
                        pos += take;
                        if (pos - last_emit >= (8u << 20) || pos == pkg_size) {
                            last_emit = pos;
                            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                            const double mbps = secs > 0.05 ? (double(total_written + pos) / double(1u << 20)) / secs : 0.0;
                            emit_progress(stage, est_done_before + pos, grand_total_est, mbps);
                        }
                    }
                    if (!pf.close()) throw std::runtime_error("Failed closing " + dst_pkg.u8string());
                } catch (...) {
                    pf.close();
                    fs::remove_all(dst_pkg, ec);
                    throw;
                }
                total_written += pkg_size;
                if (eff_part > 0) any_split = true;
            }
            est_done_before += std::max<uint64_t>(task.est_bytes, 1);
            if (task.role == "dlc") ++dlcs_installed;
        }

        // Enable Switch 1 Direct automatically in SD:/switch/flufinx2/<tid>/game.cfg (preserving existing keys)
        const fs::path title_dir = nlauncher_root / direct_tid_hex;
        fs::create_directories(title_dir, ec);
        auto gcfg = read_cfg(title_dir / "game.cfg");
        gcfg["sw1_mode"] = "direct";
        write_cfg(title_dir / "game.cfg", gcfg);

        emit_progress("Switch 1 Direct ready", grand_total_est, grand_total_est, 0.0);
        std::cout << "{\"type\":\"done\",\"mode\":\"direct\",\"sw1_direct\":true"
                  << ",\"title_id\":\"" << direct_tid_hex << "\""
                  << ",\"title\":\"" << json_escape(effective_title) << "\""
                  << ",\"output_path\":\"" << json_escape(primary_out_path.u8string()) << "\""
                  << ",\"folder_path\":\"" << json_escape(game_folder.u8string()) << "\""
                  << ",\"output_bytes\":" << total_written
                  << ",\"repacked_files\":0"
                  << ",\"split_fat32\":" << (any_split ? "true" : "false")
                  << ",\"dlcs_installed\":" << dlcs_installed
                  << ",\"decompressed_nsz\":" << decompressed_nsz << "}\n";
        return 0;
    }

    // LayeredFS install path
    const nx2link::Sw1ProgramEntry* chosen_prog = nullptr;
    if (!program_arg.empty() && info.format != "nup") {
        for (const auto& pe : info.sw1_programs) {
            if (pe.nca_name == program_arg) { chosen_prog = &pe; break; }
        }
        if (!chosen_prog) throw std::runtime_error("Requested --program NCA not found in container: " + program_arg);
    }

    const uint64_t lfs_tid = chosen_prog ? chosen_prog->title_id : (info.base_title_id ? info.base_title_id : info.title_id);
    const std::string lfs_tid_hex = hex16(lfs_tid);
    const std::string lfs_title = !title_override_arg.empty()
                                      ? title_override_arg
                                      : (chosen_prog && !chosen_prog->title.empty() ? chosen_prog->title : info.title);
    const fs::path title_dir = nlauncher_root / lfs_tid_hex;
    const fs::path game_dir = title_dir / "game";
    fs::create_directories(title_dir, ec);

    auto apply_layered_overrides = [&]() {
        if (!title_override_arg.empty()) {
            const fs::path info_path = game_dir / "info.txt";
            std::ifstream in_f(info_path);
            if (in_f) {
                std::vector<std::string> lines;
                std::string line;
                bool replaced = false;
                while (std::getline(in_f, line)) {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (line.rfind("title=", 0) == 0) {
                        lines.push_back("title=" + title_override_arg);
                        replaced = true;
                    } else {
                        lines.push_back(line);
                    }
                }
                in_f.close();
                if (!replaced) lines.push_back("title=" + title_override_arg);
                std::ofstream out_f(info_path, std::ios::trunc);
                for (const auto& l : lines) out_f << l << "\n";
            }
        }
        if (!custom_icon_bytes.empty()) {
            std::ofstream gic(game_dir / "icon.jpg", std::ios::binary | std::ios::trunc);
            if (gic) gic.write(reinterpret_cast<const char*>(custom_icon_bytes.data()), std::streamsize(custom_icon_bytes.size()));
            if (!lfs_tid_hex.empty()) {
                std::ofstream cic(cache_dir / (lfs_tid_hex + ".jpg"), std::ios::binary | std::ios::trunc);
                if (cic) cic.write(reinterpret_cast<const char*>(custom_icon_bytes.data()), std::streamsize(custom_icon_bytes.size()));
            }
        } else if (fs::is_regular_file(game_dir / "icon.jpg", ec) && !lfs_tid_hex.empty()) {
            fs::copy_file(game_dir / "icon.jpg", cache_dir / (lfs_tid_hex + ".jpg"),
                          fs::copy_options::overwrite_existing, ec);
        } else if (!info.icon.empty() && !lfs_tid_hex.empty()) {
            std::ofstream cic(cache_dir / (lfs_tid_hex + ".jpg"), std::ios::binary | std::ios::trunc);
            if (cic) cic.write(reinterpret_cast<const char*>(info.icon.data()), std::streamsize(info.icon.size()));
        }
    };

    uint64_t written_bytes = 0;
    uint32_t dlcs_installed = 0;

    if (info.format == "nup") {
        nx2link::Input in(input_path);
        NupReader nup(in);
        nx2link::Sw1ExtractInfo ex;
        if (!force && nx2link::read_extracted_sw1_info(game_dir, ex)) {
            emit_progress("Already extracted; reusing", 1, 1, 0.0);
        } else {
            written_bytes = extract_nup_to_layered(nup, game_dir, part_size, ex);
        }
        // Extract any embedded DLC/AOC packages (kind == 2) into <title_dir>/aoc/<index:04x>/00... + .ok
        const uint64_t aoc_part = custom_part_size ? custom_part_size : nx2link::PartedFile::kFat32PartSize;
        written_bytes += extract_nup_aocs_to_layered(nup, title_dir / "aoc", aoc_part, force, dlcs_installed);
    } else {
        if (resolved_keys.empty()) throw std::runtime_error("prod.keys is required for NSP/NSZ/XCI extraction");
        nx2link::KeySet keys;
        std::string kerr;
        if (!nx2link::load_prod_keys(fs::u8path(resolved_keys), keys, kerr)) {
            throw std::runtime_error("Failed to load prod.keys: " + kerr);
        }
        nx2link::Input base_in(input_path);
        std::unique_ptr<nx2link::Input> upd_in;
        if (!update_arg.empty()) upd_in = std::make_unique<nx2link::Input>(fs::u8path(update_arg));

        if (chosen_prog) {
            nx2link::set_host_target_program_nca(
                chosen_prog->nca_name, chosen_prog->title_id,
                !title_override_arg.empty() ? title_override_arg : chosen_prog->title,
                chosen_prog->publisher, chosen_prog->version,
                !custom_icon_bytes.empty() ? custom_icon_bytes : chosen_prog->icon);
        } else {
            nx2link::clear_host_target_program_nca();
        }
        struct TargetGuard { ~TargetGuard() { nx2link::clear_host_target_program_nca(); } } target_guard;

        const uint64_t prog_total = chosen_prog ? chosen_prog->size : base_in.size();
        const auto t0 = std::chrono::steady_clock::now();
        nx2link::Sw1ExtractInfo ex;
        std::string eerr;
        const bool ok = nx2link::extract_sw1_for_layered(
            base_in, keys, game_dir, ex,
            [&](const std::string& step, double frac) {
                check_cancel();
                const uint64_t done_est = uint64_t(std::clamp(frac, 0.0, 1.0) * double(prog_total));
                const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                const double mbps = secs > 0.05 ? (double(done_est) / double(1u << 20)) / secs : 0.0;
                emit_progress(step, done_est, prog_total, mbps);
            },
            eerr, upd_in.get(), force);
        if (!ok) throw std::runtime_error(eerr.empty() ? "Switch 1 extraction failed" : eerr);
        written_bytes = prog_total;

        // Multi-program collections: if this sub-program's
        // main.npdm grants ContentOwner access to sibling Program 0 (or another sibling program) and
        // exefs/main references rom0:/... assets from it, extract those shared files into game/romfs/
        // so kaiHEN LayeredFS serves them alongside romfs.bin without duplicating unused Program 0 data.
        if (info.sw1_programs.size() > 1 && chosen_prog) {
            check_cancel();
            nx2link::SharedOverlayResult ov;
            std::string oerr;
            const auto ov_t0 = std::chrono::steady_clock::now();
            const bool ov_ok = nx2link::extract_sw1_shared_romfs_overlay(
                base_in, keys, info.sw1_programs, chosen_prog->nca_name, game_dir, ov,
                [&](const std::string& step, double frac) {
                    check_cancel();
                    const uint64_t done_est = uint64_t(std::clamp(frac, 0.0, 1.0) * double(1000));
                    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - ov_t0).count();
                    const double mbps = (secs > 0.05 && ov.bytes_extracted > 0)
                                            ? (double(ov.bytes_extracted) / double(1u << 20)) / secs
                                            : 0.0;
                    emit_progress(step, done_est, 1000, mbps);
                },
                oerr);
            if (!ov_ok) throw std::runtime_error(oerr.empty() ? "Shared Program 0 overlay extraction failed" : oerr);
            written_bytes += ov.bytes_extracted;
        }

        // Extract any attached DLCs into <title_dir>/aoc/<index>/
        const uint64_t dlc_app_id = info.base_title_id ? info.base_title_id : (lfs_tid & ~0xFFFull);
        for (const auto& dlc_path : dlc_args) {
            check_cancel();
            nx2link::Input dlc_in(fs::u8path(dlc_path));
            uint32_t dlc_idx = 0;
            std::string derr;
            const uint64_t dlc_part = custom_part_size ? custom_part_size : nx2link::PartedFile::kFat32PartSize;
            const bool dok = nx2link::extract_aoc_for_layered(
                dlc_in, keys, title_dir / "aoc", dlc_app_id, dlc_idx,
                [&](const std::string& step, double frac) {
                    check_cancel();
                    const uint64_t ddone = uint64_t(std::clamp(frac, 0.0, 1.0) * double(dlc_in.size()));
                    emit_progress(step, ddone, dlc_in.size(), 0.0);
                },
                derr, dlc_part);
            if (!dok) throw std::runtime_error("DLC failed (" + dlc_path + "): " + derr);
            ++dlcs_installed;
        }
    }

    // Mark force_lfs=1 in game.cfg when a 04... Switch 2 title is installed for LayeredFS (and clear sw2_mode)
    if ((lfs_tid >> 56) == 0x04) {
        auto gcfg = read_cfg(title_dir / "game.cfg");
        gcfg["force_lfs"] = "1";
        gcfg.erase("sw2_mode");
        write_cfg(title_dir / "game.cfg", gcfg);
    }

    apply_layered_overrides();

    std::cout << "{\"type\":\"done\",\"mode\":\"layeredfs\""
              << ",\"title_id\":\"" << lfs_tid_hex << "\""
              << ",\"title\":\"" << json_escape(lfs_title) << "\""
              << ",\"output_path\":\"" << json_escape(game_dir.u8string()) << "\""
              << ",\"output_bytes\":" << written_bytes
              << ",\"repacked_files\":0"
              << ",\"split_fat32\":" << (is_fat32 ? "true" : "false")
              << ",\"dlcs_installed\":" << dlcs_installed << "}\n";
    return 0;
}

int cmd_test_lz4() {
    auto verify_roundtrip = [](const std::vector<uint8_t>& src, const char* name) {
        std::vector<uint8_t> comp(src.size() + 16, 0);
        const size_t csz = nx2prep::lz4_compress_block(src.data(), src.size(), comp.data(), src.size());
        if (csz > 0) {
            std::vector<uint8_t> back(src.size(), 0xAA);
            if (nx2_lz4_decompress_safe(comp.data(), csz, back.data(), back.size()) != 0 || back != src) {
                throw std::runtime_error(std::string("LZ4 roundtrip mismatch on ") + name);
            }
        }
    };
    verify_roundtrip(std::vector<uint8_t>(65536, 0), "zeros-64k");
    {
        std::vector<uint8_t> pat(65536);
        for (size_t i = 0; i < pat.size(); ++i) pat[i] = uint8_t((i * 7 + (i / 17)) & 0x1F);
        verify_roundtrip(pat, "repeating-64k");
    }
    {
        std::vector<uint8_t> rng(65536);
        uint32_t s = 0x12345678u;
        for (size_t i = 0; i < rng.size(); ++i) {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            rng[i] = uint8_t(s);
        }
        verify_roundtrip(rng, "random-incompressible-64k");
    }
    {
        std::vector<uint8_t> mixed(50000);
        for (size_t i = 0; i < 20000; ++i) mixed[i] = uint8_t("NLauncherSwitch2"[i & 15]);
        uint32_t s = 0xDEADBEEFu;
        for (size_t i = 20000; i < 35000; ++i) { s = s * 1664525u + 1013904223u; mixed[i] = uint8_t(s >> 24); }
        for (size_t i = 35000; i < 50000; ++i) mixed[i] = uint8_t(i % 3);
        verify_roundtrip(mixed, "mixed-50k");
    }
    verify_roundtrip(std::vector<uint8_t>{'H','e','l','l','o'}, "tiny-5b");
    std::cout << "PASS: LZ4 block compressor verified against nx2_lz4_decompress_safe\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    try {
        if (argc < 2) {
            std::cerr << "Usage: nx2-prep <fs-info|inspect|install|test-lz4> ...\n";
            return 2;
        }
        const std::string cmd = argv[1];
        if (cmd == "fs-info") return cmd_fs_info(argc, argv);
        if (cmd == "inspect") return cmd_inspect(argc, argv);
        if (cmd == "install") return cmd_install(argc, argv);
        if (cmd == "test-lz4") return cmd_test_lz4();
        throw std::runtime_error("Unknown command: " + cmd);
    } catch (const std::exception& e) {
        std::cout << "{\"type\":\"error\",\"message\":\"" << json_escape(e.what()) << "\"}\n" << std::flush;
        return 1;
    }
}
