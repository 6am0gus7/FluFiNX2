// SPDX-License-Identifier: MIT
#pragma once
#include "nx2link/i18n.hpp"
#include "nx2link/input.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace nx2link {

enum class ContainerKind { Unknown, Nup, Nsp, Nsz, Xci };
enum class PlatformKind { Unknown, Switch1, Switch2 };

struct KeySet {
    bool has_header_key{};
    std::array<uint8_t, 32> header_key{};
    std::map<uint8_t, std::array<uint8_t, 16>> kak_app;
    std::map<uint8_t, std::array<uint8_t, 16>> titlekek;
};

struct Sw1Metadata {
    ContainerKind container{ContainerKind::Unknown};
    PlatformKind platform{PlatformKind::Unknown};
    uint64_t title_id{};
    uint64_t base_title_id{};
    uint64_t save_size{};
    uint64_t journal_size{};
    bool is_update{};
    bool is_dlc{};
    std::string title;
    std::string publisher;
    std::string display_version;
    std::vector<uint8_t> icon;
};

struct Sw1ExtractInfo {
    uint64_t title_id{};
    int kind{1};       // 1 = SW1 64-bit, 2 = SW2 native, 4 = SW1 32-bit
    int aspace{-1};    // address space bits (1..3) from main.npdm
    uint64_t save_size{};
    uint64_t journal_size{};
    bool romfs_is_dir{};
    uint8_t npdm_flags{};
    uint32_t sys_res_mb{};
    std::string special_svcs; // e.g. "bt,btm:u"
    std::string title;
    std::string publisher;
    std::string version;
};

using Sw1Progress = std::function<void(const std::string&, double)>;

// Extracts single or split (00, 01, ...) NSP/NSZ/XCI into out_dir (exefs/ + romfs.bin; on a FAT32 card, an image of 4 GiB or
// more becomes loose romfs/ files when each fits, else a romfs.bin folder of parts, see PartedFile).
// If update_input is provided (single or split update NSP), uses the update's ExeFS and applies its BKTR patch over base RomFS.
// If out_dir/info.txt already exists and force_reextract is false, reuses the extracted game folder immediately.
bool extract_sw1_for_layered(const Input& input, const KeySet& keys, const std::filesystem::path& out_dir,
                             Sw1ExtractInfo& info, const Sw1Progress& progress, std::string& error,
                             const Input* update_input = nullptr, bool force_reextract = false);

// Extracts a single or split (00, 01, ...) 01... NUP (Switch 1 or nvdrv-based Switch 2 Edition) into out_dir
// (exefs/ + stubs + romfs.bin + info.txt; romfs.bin a folder of parts on a FAT32 card when 4 GiB or more) for LayeredFS
// launching. Does not require prod.keys.
bool extract_nup_for_layered(const Input& input, const std::filesystem::path& out_dir,
                             Sw1ExtractInfo& info, const Sw1Progress& progress, std::string& error,
                             bool force_reextract = false);

// One output stream written as a single file, or as the parts of a folder (path/00, path/01, ...), each at most part_size
// bytes, for FAT32 cards, which hold no file of 4 GiB or more. kaiHEN 20261201+ LayeredFS reads a romfs.bin folder of
// parts as one image, and Input reads such a folder back as one stream. A part after the first is opened only when bytes
// arrive for it, so a written stream never ends with an empty part (kaiHEN refuses an image with one).
class PartedFile {
public:
    static constexpr uint64_t kFat32PartSize = 0xFFFF0000ull;
    static constexpr unsigned kMaxParts = 64;  // kaiHEN's MaxRomfsImageParts
    PartedFile() = default;
    ~PartedFile();
    PartedFile(const PartedFile&) = delete;
    PartedFile& operator=(const PartedFile&) = delete;
    // part_size 0: one file at path. Otherwise path becomes a folder (anything there before is removed).
    bool open(const std::filesystem::path& path, uint64_t part_size, bool unbuffered = false);
    bool write(const void* data, size_t size);
    bool close();
    unsigned parts() const { return parts_; }
private:
    bool next_part();
    std::filesystem::path path_;
    uint64_t part_size_ = 0, in_part_ = 0;
    unsigned parts_ = 0;
    bool unbuffered_ = false, failed_ = false;
    std::FILE* fp_ = nullptr;
};
// 0 when a file of size bytes can be made at path; else the part size to store it as a folder of parts (a FAT32 card).
uint64_t parted_size_for(const std::filesystem::path& path, uint64_t size);

// Extracts one add-on content (DLC) of a Switch 1 game from its single or split NSP (or XCI): the RomFS of its data NCA, as
// a folder of parts aoc_dir/<index, 4 hex digits>/00, 01, ... of at most part_size bytes (FAT32 keeps no file of 4 GiB), read
// by the service stand-in module (standin.c, standinAoc), and a marker aoc_dir/<index>/.ok naming the NCA, written last.
// app_id: the game's own; a DLC of another game is refused. index: the DLC's (its id's last digits). Already extracted from
// the same NCA: nothing is written. Its data NCA as NCZ (an NSZ) or patched (BKTR) is refused with `error`.
bool extract_aoc_for_layered(const Input& input, const KeySet& keys, const std::filesystem::path& aoc_dir, uint64_t app_id,
                             uint32_t& index, const Sw1Progress& progress, std::string& error,
                             uint64_t part_size = PartedFile::kFat32PartSize);
// A DLC package of the game app_id, without extracting it: its index, its data NCA's name (the .ok marker's) and its version
// (its content meta's, 0 when not read). Several packages of one DLC: the newest is the one to extract.
struct AocIdentity {
    uint32_t index{};
    std::string nca;
    uint32_t version{};
};
bool read_aoc_identity(const Input& input, const KeySet& keys, uint64_t app_id, AocIdentity& out, std::string& error);
// The application a Switch 1 DLC id belongs to: (id & ~0xFFF) - 0x1000.
inline uint64_t aoc_application_of(uint64_t aoc_id) { return (aoc_id & ~0xFFFull) - 0x1000; }

// Reads an already-extracted game folder (info.txt + main.npdm fallback for NPDM requirements).
bool read_extracted_sw1_info(const std::filesystem::path& game_dir, Sw1ExtractInfo& info);
// Human-readable one-line summary of donor requirements for the Donor Picker UI.
std::string format_sw1_donor_reqs(const Sw1ExtractInfo& info, UiLang lang);
inline std::string format_sw1_donor_reqs(const Sw1ExtractInfo& info, bool english) {
    return format_sw1_donor_reqs(info, english ? UiLang::En : UiLang::Pt);
}

ContainerKind detect_container_kind(const std::string& filename);
PlatformKind classify_title_id(uint64_t title_id);

// Loads prod.keys from path (key = hex lines). Returns false with error if unreadable or missing header_key.
bool load_prod_keys(const std::filesystem::path& path, KeySet& out, std::string& error);
// Tries /switch/prod.keys then /switch/n-launcher/prod.keys under card_root.
bool load_default_prod_keys(const std::string& card_root, KeySet& out, std::string& found_path, std::string& error);

// Parses single or split (00, 01, ...) NSP/XCI via Input and extracts Switch 1/2 metadata, NACP title/version and icon.
bool read_sw1_metadata(const Input& input, const KeySet& keys, Sw1Metadata& out, std::string& error);

// Portable AES-128 primitives exposed for unit testing (ECB, Nintendo XTS, CTR).
void aes128_ecb_decrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void aes128_ecb_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void aes128_xts_decrypt(const uint8_t key[32], uint64_t start_sector, uint8_t* data, size_t size);
void aes128_ctr_crypt(const uint8_t key[16], const uint8_t iv[16], uint8_t* data, size_t size);

#ifdef NX2_PC_TOOL
struct Sw1ProgramEntry {
    std::string nca_name;
    uint64_t title_id{};      // unique 16-hex folder/program ID for N Launcher
    uint64_t raw_title_id{};  // raw rd64(hdr + 0x210)
    uint32_t content_index{}; // rd32(hdr + 0x218)
    uint64_t size{};
    bool is_ncz{};
    std::string title;
    std::string publisher;
    std::string version;
    std::vector<uint8_t> icon;
};

struct SharedOverlayResult {
    uint32_t files_extracted{};
    uint64_t bytes_extracted{};
    std::vector<std::string> owner_programs;
};

void set_host_large_file_support(bool allow_large_files);
void set_host_target_program_nca(const std::string& nca_name, uint64_t override_title_id,
                                 const std::string& override_title, const std::string& override_publisher,
                                 const std::string& override_version, const std::vector<uint8_t>& override_icon);
void clear_host_target_program_nca();
bool list_sw1_programs(const Input& input, const KeySet& keys, std::vector<Sw1ProgramEntry>& out, std::string& error);
bool read_sw1_program_npdm(const Input& input, const KeySet& keys, std::vector<uint8_t>& out_npdm,
                           bool& out_has_sparse, std::string& error);
bool decompress_nsz_to_nsp(const Input& input, const std::filesystem::path& out_path, uint64_t part_size,
                           uint64_t& out_bytes, const Sw1Progress& progress, std::string& error);
bool extract_sw1_shared_romfs_overlay(const Input& input, const KeySet& keys,
                                      const std::vector<Sw1ProgramEntry>& all_programs,
                                      const std::string& target_nca_name,
                                      const std::filesystem::path& out_dir,
                                      SharedOverlayResult& out,
                                      const Sw1Progress& progress,
                                      std::string& error);
#endif

} // namespace nx2link
