# N Launcher

[![Build](https://github.com/davidkalil10/n-launcher/actions/workflows/build.yml/badge.svg)](https://github.com/davidkalil10/n-launcher/actions/workflows/build.yml)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20%40davidkalil10-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/davidkalil10)

Nintendo Switch 2 homebrew for preparing and launching **Switch 2 NUP** backups and **(experimental) Switch 1 `.nsp` / `.xci` / `.nsz`** backups directly on the console, without building a separate NRO for each game on a PC. The same browser accepts **single-file NUP/NSP/XCI/NSZ** and **split folders containing `00`, `01`, …**.

<img src="docs/images/icon.jpg" alt="N Launcher application icon" width="128">

## Current status

- **In-app updates:** automatic startup checks and in-console installation through `0.0.45` have been validated. Game data, memory profiles and saves are preserved.
- **Switch 2 NUP features:** supports raw, Zstd, **LZ4B** (streaming 64 KiB block-compressed codec 2), and **ZBIC** NSOs (up to `1024 MiB` per module), multi-base NUPs, `aoc:u` DLC isolation, unified **Multi-Mod Manager** (`mods/<ModName>/romfs/` + `exefs/*.ips`/`*.ips32`), per-game memory/GPU overrides (`<folder>/told`), and automatic built-in fixes (e.g. *Kirby and the Forgotten Land SW2*, *Hyrule Warriors: Age of Imprisonment*, and *ELDEN RING Tarnished Edition*).
- **Experimental Switch 1 NSP/XCI/NSZ/NUP support:** Switch 1 `.nsp`, `.xci`, `.nsz` (using your `prod.keys`) and `01...` `.nup` dumps (no `prod.keys` needed) — single-file or split `00`/`01`/`02`… — can be extracted on-console (including NCA compression-layer RomFS decompression and SD-backed DLC packages) and launched via **official kaiHEN `20261201.1+` LayeredFS** (with direct SD saves via embedded `standin.nso`, automatic donor startup-logo dismissal, pre-launch `lfs-save.bak` backup, and FAT32 split `romfs.bin` support). Supported **64-bit Switch 1 `.nsp` / `.xci`** (single-file or split `00`/`01`…) and extracted folders can also opt into **Switch 1 Direct (experimental)** via **Y → Options → Mode**, running in place through a separate embedded runtime (`n-launcher-sw1.nro`, pinned from `nx2-flow v0.8.0`) without LayeredFS extraction or a donor title.
- **Experimental status:** N Launcher remains experimental. Compatibility and validation results apply to the individual titles, host titles and features tested.

## Confirmed compatibility

- **Switch 2 (NUP — Direct Loader):** **32 titles** confirmed working on console (including *Pokopia*, *Orbitals*, *The Adventures of Elliot*, *Zelda: Ocarina of Time*, *Donkey Kong Bananza*, *Fast Fusion*, *Super Mario Bros. Wonder*, *Red Dead Redemption SW2*, *Kirby Air Riders*, *Splatoon Raiders*, *Star Fox*, *Mario Tennis Fever*, *The Witcher 3 Remastered*, *Switch Sports Resort 2*, *Drag x Drive*, *PRAGMATA*, *Resident Evil 4*, *Resident Evil 7*, *Resident Evil Village*, *Resident Evil Requiem*, *Kirby and the Forgotten Land SW2*, *Hyrule Warriors: Age of Imprisonment*, *Hogwarts Legacy SW2 Edition*, *Stellar Blade*, *Cyberpunk 2077: Ultimate Edition* in LZ4B, *Yoshi and the Mysterious Book*, *Mario Kart World* over *FF7 Rebirth* / *OOT*, *ELDEN RING Tarnished Edition* over *Cyberpunk 2077* / *MKW* / *Hogwarts Legacy*, *Fire Emblem: Fortune's Weave* over *FF7 Remake*, *Super Mario Odyssey SW2 Edition* over *Split Fiction*, *Lies of P* over *Split Fiction*, and *Xenoblade Chronicles: Definitive Edition SW2* over *Mario Kart World*).
- **Switch 1 (NSP / XCI / NSZ / SW1 NUP — LayeredFS):** **20 titles** confirmed working on console (*The Legend of Zelda: Link's Awakening* + update, *Kynseed*, *Super Mario Party*, *Super Mario Party Jamboree*, *Scott Pilgrim EX*, *Pokémon Scarlet*, *Pokémon Brilliant Diamond*, *Pokémon Legends: Z-A*, *The Legend of Zelda: Breath of the Wild*, *The Legend of Zelda: Tears of the Kingdom*, *The Legend of Zelda: Echoes of Wisdom*, *Super Mario Odyssey*, *Another Eden Begins*, *Metroid Prime 4: Beyond SW2 Edition*, *TMNT: Shredder's Revenge*, *Metroid Dread*, *MARVEL Cosmic Invasion*, *Mina the Hollower*, *Winx Club - Moonlight Quest*, and *FINAL FANTASY X/X-2 HD Remaster* + X-2 Pack DLC).

See the full, detailed table of working and tested titles (including host/donor requirements) in **[docs/COMPATIBILITY.md](docs/COMPATIBILITY.md)**.

## Switch 1 NSP / XCI / NSZ / NUP support (Experimental — LayeredFS)

N Launcher displays Switch 1 `.nsp`, `.xci`, `.nsz` and `01...` `.nup` backups (single-file or split `00`/`01`/`02`…) alongside Switch 2 NUPs with blue **`SW1 · NSP`** / **`SW1 · XCI`** / **`SW1 · NSZ`** / **`SW1 · NUP`** badges, covers and titles.

- **Requirements:** **official kaiHEN `20261201.1` or newer** (recommended for `romfs.replace`, `main.npdm` overrides, `standin.nso` direct SD saves, and FAT32 split `romfs.bin`; `20261128.1` minimum), your console's **`prod.keys`** placed at `/switch/prod.keys` or `/switch/n-launcher/prod.keys` (not required for `01...` `.nup` dumps), and a compatible Switch 1 donor title (installed or game card, e.g. **Pokémon Legends: Arceus** or **Pokémon Sword**). On a **FAT32** SD card, a `romfs.bin` of 4 GiB or more is written as a folder of parts (`romfs.bin/00`, `01`, …); an **exFAT** card keeps it as one file.
- **Choosing a donor host:** press **Y → Donor (LayeredFS)** on any Switch 1 title to select a specific donor host (or leave on **Automatic**). Exploit entrypoints (`SmileBASIC 4`, `Seedsow Lullaby`, `Civilization VII`), `Pokémon HOME` and `Pokémon Legends: Z-A` are automatically protected from being used as donors.
- **How saves work:** with **Stand-in + SD saves: On** (default on `kaiHEN 20261201.1+`), the game reads and writes directly to `sdmc:/switch/n-launcher/<title_id>/lfs-save/` without touching the donor's save, and N Launcher creates an automatic `lfs-save.bak` backup before each launch. In donor-swap mode, N Launcher backs up the donor title's save to `sdmc:/nx2/.donor-saves/<donor_id>/` and swaps in the game's own save.

- **DLC (experimental, stand-in required):** DLC `.nsp` files in your games folder are paired with their game automatically (badge **`+DLC`**), or can be picked in **Y → Options → Select update or DLC**. On launch, each DLC's data is extracted to `sdmc:/switch/n-launcher/<title_id>/aoc/<index>/` (parts under 4 GB, on FAT32 and exFAT) and served to the game from the SD card; nothing is installed on the console. Of several files of one DLC, the newest version is used. **Y → Options → DLC: On / Off** (On by default) lets you play without DLC: the game is told it has none. Compressed DLC (`.nsz`) and DLC data patches are not supported yet. Validated on console with *FINAL FANTASY X/X-2 HD Remaster* (X-2 Pack).

- **Switch 1 Direct (experimental, opt-in per title):** open **Y → Options → Mode** on a 64-bit Switch 1 `.nsp`, `.xci` (single-file or split `00`/`01`…), or extracted folder to switch between **LayeredFS** (default) and **Direct**. Direct uses a separate embedded runtime (`/switch/n-launcher/.runtime/n-launcher-sw1.nro`) so the validated Switch 2 NUP runtime stays untouched. First-time setup requires Switch 1 compatibility modules (`compat0..2.nso`): launch hbmenu holding **R** over an installed original Switch 1 game, open N Launcher and launch a Direct title once (or reuse an existing `.nso.zst` set in `/nx2-flow/compat/` or `/switch/nx2-brerun/compat/`). Direct saves are stored in `sdmc:/switch/n-launcher/<title_id>/save/`, separate from LayeredFS (`lfs-save/`). 32-bit titles and `.nsz` games/updates require LayeredFS. Console validation of Switch 1 Direct is still pending.

> [!IMPORTANT]
> **ALWAYS reopen N Launcher after closing a Switch 1 (LayeredFS) game!**
> When you reopen N Launcher, it automatically saves your Switch 1 game's progress back to `sdmc:/switch/n-launcher/<title_id>/lfs-save/` and **restores the donor host title's original files and original save data**. Do **not** launch the donor host title directly from the HOME menu before reopening N Launcher first, or you may overwrite or lose progress on the donor title!

## Installation and updates

Download the ZIP from the [latest release](https://github.com/davidkalil10/n-launcher/releases/latest) and extract it to your SD card. The application is installed at **`/switch/n-launcher/n-launcher.nro`**. Open **N Launcher** through hbmenu with kaiHEN active. Replacing the NRO does not require rebooting or reactivating kaiHEN.

New installations are manual. **Versions 0.0.8 and earlier need a manual upgrade to 0.0.9 or newer** because their TLS connection setup can fail before downloading. From version 0.0.11, a startup check looks for new releases automatically. Review and confirm the available version before anything is downloaded or installed. Use **L — App settings** to disable startup checks, or **R — Updates** to check manually. Connection errors return to the library and do not prevent game operations. The downloaded NRO is verified before replacement, and the previous copy is kept until the new version starts and confirms the update. See [updates and recovery](docs/UPDATES.md).

Data from the old `/switch/nx2-link/` directory is migrated to `n-launcher` by renaming, without copying gigabytes of cache. You can also rename the old directory manually before extracting the ZIP. Existing settings, cache and saves are preserved. Conflicting entries in both directories are not overwritten; resolve the conflict before continuing. Use the new application after migration rather than an older diagnostic build.

## Controls

The application interface supports **Português**, **English**, and **Español**, switchable anytime under **L — App settings** (`language=pt` / `language=en` / `language=es` in `menu.cfg`).

| Button | Action |
|---|---|
| **− — Folder** | Choose the folder containing your NUPs. The selection is saved; games do not need to be moved. |
| **D-pad** | Navigate the library. |
| **A — Play** | Verify and prepare the required data, then start the generic loader. |
| **Y — Options** | Open per-game memory/GPU settings (Switch 2 NUP), toggle **Direct loader ↔ LayeredFS**, manage **Mods** (`romfs/` + `exefs/*.ips`/`*.ips32`), choose the LayeredFS donor host & `Stand-in` mode (Switch 1), prepare without launching, inspect a file or view logs. |
| **X — Refresh** | Refresh the library. |
| **ZL — USB (MTP)** | Open the USB-only standard MTP mode to transfer files between your PC and SD card over USB-C (no network). Also opens automatically when connecting a PC data cable outside the dock (toggleable in **L — App settings**), and closes automatically on cable unplug or **B**. |
| **L — App settings** | Toggle startup update checks, switch language (Português / English / Español), or opt into the **Test (Beta)** update channel. |
| **R — Updates** | Check for and install public N Launcher releases. |
| **+ — Exit** | Exit to hbmenu. |

The main NRO includes the loader. No Python installation, compiler or DLLs are needed on the console. N Launcher uses the existing kaiHEN session; it does not install system titles or modify native console saves.

Self-contained NUPs marked as updates can also be prepared, following the runtime's behavior. An incomplete update still requires its missing files; N Launcher does not supply them.

The preparer and runtime support raw, Zstd, **LZ4B** (streaming 64 KiB block-compressed codec 2), LZ4, and **ZBIC**-compressed NSO segments (up to `1024 MiB` per module). ZBIC uses the pinned runtime transcoder, followed by Zstandard decoding and the existing segment hash checks, validated on the console with *The Legend of Zelda: Ocarina of Time* (six-part split NUP).

## Per-game memory settings & Mods

Open **Y → Per-game memory** to adjust the memory reported to the game (synced directly to `<folder>/told` when manual, and cleared when reset to **Automatic**), the loader's initial reservation, and optional GPU memory override. Use left/right to change values, **A** to save, **X** to restore **Automatic** and **B** to cancel. Profiles are keyed by title ID and preserve the other fields in `game.cfg`, including the save slot.

Open **Y → Mods** on any Switch 2 or Switch 1 title to enable or disable individual mods placed under `/switch/n-launcher/<ID>/mods/<ModName>/` (automatically detecting `romfs/` and `exefs/*.ips` / `*.ips32` patches).

The default remains **Automatic**, preserving the configuration validated with Pokopia. Reserving more memory for the loader leaves less for the game, while reporting too much memory to a game may prevent it from starting. These settings apply to execution; they do not speed up cache decompression. Preparation uses bounded buffers. See [memory settings and limits](docs/MEMORY_PROFILES.md).

## SD card data and storage

NUPs and their split parts are read-only inputs. Compressed RomFS files larger than 64 MiB are prepared into an SD card cache in chunks of up to 1 GiB, with size and SHA-256 checks. First-time preparation can take several minutes and require several additional gigabytes. Updating the application does not invalidate the cache when its content and format remain unchanged.

```text
/switch/n-launcher/
  n-launcher.nro      application
  menu.cfg           library folder setting
  cache/             metadata and icons
  content/           verified, decompressed data
  <ID>/game.cfg      per-title settings
  <ID>/save/         runtime saves
  logs/              launch logs and separate updater logs
  .runtime/          embedded loader installation
```

Runtime saves are separate from native console saves and saves used by other projects. Additional save slots remain under the title's directory. Published cache entries are reused after checking their completion marker and chunk sizes; their full contents are not rehashed automatically on every launch. See [cache format and recovery](docs/CACHE.md).

## Building and automated releases

[GitHub Actions](https://github.com/davidkalil10/n-launcher/actions/workflows/build.yml) tests synthetic fixtures, builds both NROs using the pinned public SDK, and verifies the OUN0 platform 2/version 1 startup, assets and linked libraries. Code pushes generate draft test builds. Matching `v<version>` tags, or the **publish_release** workflow option on main, publish the NRO, SD ZIP, checksums and updater manifest after the checks pass.

For local Windows development:

```powershell
python -m pip install -r requirements-build.txt
./scripts/test-host.ps1 -Compiler <g++.exe>
./scripts/test-launcher.ps1 -Compiler <g++.exe>
./scripts/build-switch2.ps1 -SdkRoot <devkitpro> -SupportRoot <toolchain-DLL-directory>
python tools/package_release.py
```

For Linux or WSL, with devkitPro and [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) installed (or inside ounce-devkit's Docker image). These builds use the devkit's current packages, not the pinned Windows SDK that releases are built with:

```sh
python3 -m pip install -r requirements-build.txt
scripts/build-switch2.sh [devkitpro-root] [python]
```

No games, keys, saves or SD card logs are uploaded to CI. See [publishing a release](docs/UPDATES.md).

## Documentation

The detailed engineering notes are currently in Portuguese.

- [Updates, releases and recovery](docs/UPDATES.md)
- [Memory profiles](docs/MEMORY_PROFILES.md)
- [Architecture](docs/ARCHITECTURE.md) and [cache](docs/CACHE.md)
- [Interface](docs/INTERFACE.md), [roadmap](docs/ROADMAP.md) and [validation](docs/VALIDATION.md)
- [Decisions](docs/DECISIONS.md), [lessons learned](docs/LEARNINGS.md) and [handoff notes](docs/HANDOFF.md)

## Support

If you find **N Launcher** useful, consider buying me a coffee to support continued development and maintenance of this project and my Nintendo Switch 2 homebrew ports.

[![Support on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/davidkalil10)

**[Support David Kalil Braga on Ko-fi](https://ko-fi.com/davidkalil10)**

## Credits and licenses

Maintained by **David Kalil Braga ([@davidkalil10](https://github.com/davidkalil10))**.

- [Olmectron/nx2-flow](https://github.com/Olmectron/nx2-flow): special thanks to **Olmectron** for the original project — generic loader 0.1.7 (from release 0.2.6), ZBIC transcoder (MIT), menu components (GPL-2.0-or-later), the LayeredFS donor/save-swap architecture (`v0.3.0` / `nx2-layered`, GPL-2.0-or-later / MIT), and the Switch 1 Direct loader + `compat_core` (`v0.8.0`, MIT / GPL-2.0-or-later). Revisions and hashes are pinned in `config/flow.json` and `config/flow-sw1.json`; adaptations are generated separately.
- [ptichalouf / nx2-flow PR #44](https://github.com/Olmectron/nx2-flow/pull/44): bounded lock backoff that lets lower-priority threads finish file reads/decompression; MIT helper pinned in `config/runtime-lock-fix.json`.
- [nx2-relink](https://github.com/Olmectron/nx2-relink) and [nx-relink](https://github.com/Olmectron/nx-relink): MIT runtime and relinker; reference version 0.1.12, including the audio fix, is pinned in `config/upstream.json`.
- [Toronja](https://github.com/Olmectron/toronja), Azahar Emulator Project and PalindromicBreadLoaf: origins of the graphics components; GPL notices are preserved.
- [a55uka/nup](https://github.com/a55uka/nup): NUP format.
- [kaiHEN](https://github.com/ouncebrew/kaihen), [ounce-devkit](https://github.com/ouncebrew/ounce-devkit), [libounce](https://github.com/ouncebrew/libounce) and devkitPro: homebrew environment, loader, SDK, allocators and tools. HTTPS uses the console's native TLS service.
- [Zstandard](https://github.com/facebook/zstd): decoder 1.5.7, BSD-3-Clause.
- [Kai-MTP](https://github.com/Sank-kab/Kai-MTP) / OunceMTP: USB-only standard MTP 1.1 responder, Switch 2 `usb:ds` transport, and native `FsFile` SD I/O backend (ISC license, pinned in `config/mtp.json`, notice preserved in `third_party/kai-mtp/LICENSE`). Network, hybrid, and vendor Turbo opcodes are not included.
- [Noto Sans](https://github.com/google/fonts/tree/main/ofl/notosans): font, SIL Open Font License 1.1. Pillow is a build-only dependency.
- Community contributors: special thanks to **[@chinchila](https://github.com/chinchila)** (FAT32 split `romfs.bin` support in PR #18, Linux/WSL build script, and *Kirby and the Forgotten Land SW2* validation in #17), **Kupie** (*Hyrule Warriors: Age of Imprisonment* startup memory pool analysis in `nx2-flow #46`), and everyone reporting issues and testing games on real Switch 2 hardware.
- Eden-NX2 and David's earlier ports: toolchain and lifecycle references; no Eden emulation code was copied.

The original core and MIT runtime retain their permissive licenses. The combined graphical application is GPL-2.0-or-later, with corresponding source in this repository. Full notices are preserved under `third_party/` and included in the release ZIP. Use your own backups; validation of one title does not establish general compatibility.
