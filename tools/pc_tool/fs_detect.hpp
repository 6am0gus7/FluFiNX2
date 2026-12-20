// SPDX-License-Identifier: MIT
// Cross-platform filesystem type (FAT32 vs exFAT/other) and free-space detection.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/statfs.h>
#include <sys/statvfs.h>
#elif defined(__APPLE__)
#include <sys/mount.h>
#include <sys/param.h>
#endif

namespace nx2prep {

struct FsInfo {
    std::string fs_type{"unknown"};
    bool is_fat32{false};
    uint64_t free_bytes{0};
    uint64_t total_bytes{0};
};

inline std::string lower_str(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

#ifdef __linux__
inline std::string unescape_mount_path(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 3 < raw.size() &&
            raw[i + 1] >= '0' && raw[i + 1] <= '7' &&
            raw[i + 2] >= '0' && raw[i + 2] <= '7' &&
            raw[i + 3] >= '0' && raw[i + 3] <= '7') {
            int val = (raw[i + 1] - '0') * 64 + (raw[i + 2] - '0') * 8 + (raw[i + 3] - '0');
            out.push_back(static_cast<char>(val));
            i += 3;
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}
#endif

inline FsInfo detect_filesystem(const std::filesystem::path& target_path) {
    namespace fs = std::filesystem;
    FsInfo info;
    std::error_code ec;

    fs::path probe = target_path;
    while (!probe.empty() && !fs::exists(probe, ec)) {
        fs::path parent = probe.parent_path();
        if (parent == probe) break;
        probe = parent;
    }
    if (probe.empty()) probe = fs::current_path(ec);
    fs::path canon = fs::weakly_canonical(probe, ec);
    if (!ec && !canon.empty()) probe = canon;

    auto sp = fs::space(probe, ec);
    if (!ec) {
        info.free_bytes = sp.available;
        info.total_bytes = sp.capacity;
    }

#ifdef _WIN32
    std::wstring root = probe.root_path().wstring();
    if (!root.empty()) {
        if (root.back() != L'\\') root.push_back(L'\\');
        wchar_t fs_name[64]{};
        if (GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fs_name, 64)) {
            std::string narrow;
            for (wchar_t wc : fs_name) {
                if (!wc) break;
                narrow.push_back(static_cast<char>(wc & 0x7Fu));
            }
            info.fs_type = lower_str(narrow);
            info.is_fat32 = (info.fs_type == "fat32" || info.fs_type == "fat" || info.fs_type == "fat16");
        }
    }
#elif defined(__linux__)
    // 1) Check /proc/self/mounts for longest matching mountpoint (exact kernel fs type: vfat, exfat, fuseblk, ext4...)
    std::string best_mp;
    std::string best_fstype;
    std::string probe_str = probe.string();
    std::ifstream mounts("/proc/self/mounts");
    std::string line;
    while (std::getline(mounts, line)) {
        std::istringstream iss(line);
        std::string dev, mp_raw, fstype;
        if (!(iss >> dev >> mp_raw >> fstype)) continue;
        std::string mp = unescape_mount_path(mp_raw);
        if (mp.empty()) continue;
        bool match = (mp == "/") ||
                     (probe_str == mp) ||
                     (probe_str.size() > mp.size() && probe_str.rfind(mp, 0) == 0 && probe_str[mp.size()] == '/');
        if (match && mp.size() >= best_mp.size()) {
            best_mp = mp;
            best_fstype = lower_str(fstype);
        }
    }
    if (!best_fstype.empty()) {
        if (best_fstype == "vfat" || best_fstype == "msdos" || best_fstype == "fat32") {
            info.fs_type = "fat32";
            info.is_fat32 = true;
        } else if (best_fstype == "exfat") {
            info.fs_type = "exfat";
            info.is_fat32 = false;
        } else {
            info.fs_type = best_fstype;
            info.is_fat32 = false;
        }
    }
    // 2) Confirm via statfs magic if still unknown or fuseblk
    struct statfs sfs{};
    if (statfs(probe_str.c_str(), &sfs) == 0) {
        const unsigned long magic = static_cast<unsigned long>(sfs.f_type);
        if (magic == 0x4d44ul) { // MSDOS_SUPER_MAGIC
            info.fs_type = "fat32";
            info.is_fat32 = true;
        } else if (magic == 0x2011BAB0ul) { // EXFAT_SUPER_MAGIC
            info.fs_type = "exfat";
            info.is_fat32 = false;
        }
    }
#elif defined(__APPLE__)
    struct statfs sfs{};
    if (statfs(probe.string().c_str(), &sfs) == 0) {
        info.fs_type = lower_str(sfs.f_fstypename);
        if (info.fs_type == "msdos" || info.fs_type == "fat32") {
            info.fs_type = "fat32";
            info.is_fat32 = true;
        } else if (info.fs_type == "exfat") {
            info.is_fat32 = false;
        }
    }
#endif
    return info;
}

} // namespace nx2prep
