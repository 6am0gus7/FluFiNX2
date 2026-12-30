# FluFiNX2 · PC Prep (`tools/pc_tool`)

Desktop drag-and-drop & CLI utility to prepare Nintendo Switch 2 / Switch 1 backups directly on your PC for **FluFiNX2** — avoiding the **2× SD card space peak** during on-console LayeredFS extraction and eliminating Switch 2 SD cache duplication (`content/<sha256>/`) via streaming **Zstd → LZ4B** repacking.

## Features

- **Automatic Direct Load vs LayeredFS detection:**
  - `.nsp`, `.xci`, `.nsz` → **LayeredFS** (with optional Switch 1 BKTR update merge and DLC extraction into `aoc/<index>/`, using your `prod.keys`).
  - **Multi-program Switch 1 collections** (multiple Program NCAs inside one `.nsp`/`.xci`/`.nsz`) automatically expand into individual selectable game cards so each sub-game can be extracted to its own Title ID folder and launched independently. When a sub-program's `main.npdm` grants `ContentOwnerIds` access to a sibling program (e.g. Program 0) and `exefs/main` references external mount assets (such as `rom0:/...`), PC Prep automatically extracts only those referenced non-conflicting shared files into `game/romfs/`.
  - `.nup` with Title ID `01...` (Switch 1) → **LayeredFS**.
  - `.nup` with Title ID `04...` (Switch 2) → inspects `exefs/main.npdm` (including multi-program ranking `04...001 > 04...000`):
    - Native Switch 2 titles → **Direct Load** (`.nup` copied to the games folder read from `menu.cfg`; automatically sets `sw2_mode=direct` in `game.cfg`).
    - Switch 2 Editions whose effective `main.npdm` relies on Switch 1 `nvdrv` graphics (or 32-bit) → **LayeredFS** (automatically sets `force_lfs=1` in `game.cfg`).
  - Every queued game also has a manual mode override (`Auto` / `Direct Load` / `LayeredFS`).
- **Automatic FAT32 vs exFAT detection** (Linux, Windows, macOS):
  - **FAT32:** automatically splits outputs ≥ 4 GiB into `00`, `01`, … parts (`0xFFFF0000` bytes, compatible with FluFiNX2 and kaiHEN `20261201.1+`).
  - **exFAT / NTFS / ext4:** writes a single contiguous `.nup` or `romfs.bin`.
- **Zero-temp-file Zstd → LZ4B streaming repacking** (for Direct Load `.nup`s):
  - Detects RomFS files > 64 MiB compressed with Zstd (codec 1) and repacks them to streaming 64 KiB **LZ4B** (codec 2) on the fly while verifying every file's SHA-256 — so FluFiNX2 needs **zero `content/` SD cache** and boots immediately.
- **Complete LayeredFS metadata:** writes `exefs/` (with `.stub` files), `romfs.bin`, embedded `.nup` DLC packages into `aoc/<index>/` (with `.ok` markers), complete `info.txt` (including `title`, `publisher`, `version`, and `main.npdm` donor requirements), and `cache/<title_id>.jpg` icon.
- **Direct USB MTP transfer:**
  - Automatically detects a Switch 2 connected over USB MTP (`kioclient` on Linux KDE, GVFS on Linux GNOME/XFCE, WPD on Windows) in **Detect SD / MTP**, reads `menu.cfg` and caches `prod.keys` directly from the Switch, prepares files in disk-backed staging (never `/tmp` RAM), streams them over MTP, and cleans up automatically (or uploads single Direct Load `.nup`s directly without staging).
- **Installed Games Manager tab (SD & USB MTP):**
  - Lists all installed Direct Load (`.nup`, single or split) and LayeredFS (`game/`, `aoc/`, and active `/kaihen/contents/<donor>` mounts) games with icons, sizes, versions, DLC counts, and LZ4B/save badges, and lets you safely delete a game's files (plus exclusive `content/` caches on local SD) while **always preserving `save/`, `lfs-save/`, `lfs-save.bak/`, and `.donor-saves/`**.
- **Custom Title & Cover Art editing:**
  - Click any game's cover icon or **Edit** (in the install queue or Installed Games tab) to set a custom display title (LayeredFS) and custom cover image (auto-cropped to 256×256 JPEG) via file picker, drag-and-drop (file or image, including KDE/Wayland), or **Ctrl+V** paste — updating `game/info.txt`, `game/icon.jpg`, and `cache/<title_id>.jpg` without touching saves.
- **Drag-and-drop GUI** in Español, English, and Português (supports single files, split `00, 01…` folders, automatic Base + Update + DLC pairing, and persistent settings).

## Quick start

### Requirements
- A C++17 compiler (`g++` or `clang++`) + `gcc` (for vendored `third_party/zstd/zstddeclib.c`). Zero external C/C++ libraries are required.
- Python 3.10+ with `PySide6` (or `PyQt6`) for the desktop GUI:
  ```sh
  python3 -m pip install PySide6
  ```

### Launch the GUI
```sh
python3 tools/pc_tool/n_launcher_prep.py
```
The GUI automatically builds `build/pc_tool/nx2-prep` on first launch.

### Standalone CLI usage
```sh
# Build the native C++ engine
python3 tools/pc_tool/build_pc_tool.py

# Inspect a backup (single file or split folder)
build/pc_tool/nx2-prep inspect /path/to/game.nup

# Check target SD filesystem, free space, menu.cfg games folder, and prod.keys
build/pc_tool/nx2-prep fs-info /path/to/sd

# Install to SD (auto-detects Direct Load vs LayeredFS, FAT32 vs exFAT, and Zstd -> LZ4B)
build/pc_tool/nx2-prep install /path/to/game.nup --sd /path/to/sd

# Switch 1 NSP with update, DLC, and optional custom title/cover
build/pc_tool/nx2-prep install /path/to/base.nsp --update /path/to/upd.nsp --dlc /path/to/dlc.nsp --title "Custom Title" --icon /path/to/cover.jpg --sd /path/to/sd
```

## Synthetic tests

```sh
python3 tools/pc_tool/build_pc_tool.py
python3 tests/test_pc_tool.py build/pc_tool/nx2-prep build/probe
```
