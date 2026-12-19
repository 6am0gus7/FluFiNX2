# Compatibility List

Validation results apply to the specific titles, host/donor titles, and versions tested on real Nintendo Switch 2 hardware.

## Switch 2 (NUP — Generic Loader)

> [!NOTE]
> Community-validated with **Mario Kart World** as host title: *Pokopia*, *The Legend of Zelda: Ocarina of Time*, *Donkey Kong Bananza*, *Fast Fusion*, *Super Mario Bros. Wonder*, *Kirby Air Riders*, *Star Fox*, *Mario Tennis Fever*, *Kirby and the Forgotten Land SW2*, *Yoshi and the Mysterious Book*, *Stellar Blade*, *ELDEN RING Tarnished Edition*, *Xenoblade Chronicles: Definitive Edition SW2*, and *Cyberpunk 2077: Ultimate Edition* (LZ4B).

| Title | Format | Status | Version | Notes |
|---|---|---|---|---|
| **Pokopia** | Split NUP | Working | 0.0.16 | Graphics, audio, controls, saving and loading validated on console (no glitches observed). |
| **Orbitals** | NUP | Working | 0.0.16 | Launching, gameplay, saving and loading validated on console (no glitches observed); self-contained update package. |
| **The Adventures of Elliot: The Millennium Tales** | Split NUP | Working | 0.0.16 | Full game launching, gameplay, saving and loading validated on console (no glitches observed). |
| **The Legend of Zelda: Ocarina of Time** | Split NUP | Working | 0.0.16 | Opening cutscene, loading screens, gameplay, audio, saving and loading validated on console (no glitches observed; ZBIC NSO, Split Fiction host, Automatic memory). |
| **Donkey Kong Bananza** | Split NUP | Working | 0.0.17 | Validated on console after 0-byte NUP entry fix. |
| **Fast Fusion** | NUP | Working | 0.0.17 | Validated on console. |
| **Super Mario Bros. Wonder** | NUP | Working | 0.0.17 | Validated on console. |
| **Red Dead Redemption (Nintendo Switch 2 Edition)** | Split NUP | Working | 0.0.22 | Validated on console (boots past language selection into gameplay after `nn::fs::GetEntryType` save remount and path-sanitization fixes). |
| **Kirby Air Riders** | Split NUP | Working | 0.0.39 | Validated on console over *Split Fiction* (also community-reported working over *Hollow Knight: Silksong – Switch 2 Edition*); save creation and reload across boots fixed in `0.0.39` (`GetSaveDataSize` >= `256 MB` data/journal for NUPs without `control.nacp`, fixes #12 / #19). |
| **Splatoon Raiders** | NUP | Working | 0.0.27 | Community-reported working on console (launched over *Hollow Knight: Silksong – Switch 2 Edition*). |
| **Star Fox** | Split NUP | Working | 0.0.41 | Validated on console over *Split Fiction* (also community-reported working over *Mario Kart World* and *Hollow Knight: Silksong – Switch 2 Edition*); black-screen deadlock after `v0.0.37` fixed in `0.0.41` by restricting `aoc:u` DLC isolation to the root `aoc:u` session so `nn::ec::InitializePurchasedEvent` (`aoc:u.*` child interface) is not intercepted (#22). |
| **Mario Tennis Fever** | Split NUP | Working | 0.0.31 | Validated on console through tutorial gameplay (launched over *Split Fiction*) after fixing the 2-argument `manual_lookup(NULL, name)` signature for dynamically loaded `.nro` modules. |
| **The Witcher 3: Wild Hunt – Remastered** | Split NUP | Working | 0.0.31 | Validated on console into gameplay (launched over *Split Fiction*). |
| **Switch Sports Resort 2** | NUP | Working | 0.0.31 | Community-reported working on console. |
| **Drag x Drive** | NUP | Working | 0.0.34 | Validated on console over *Split Fiction*; set **Y → Per-game memory → Game memory** to **`8192 MB`** (Automatic reports `8992 MB`, which exceeds the `8874 MB` free heap and causes `SetHeapSize` to fail with `0x10801`). |
| **PRAGMATA** | NUP | Working | 0.0.35 | Validated on console over *Split Fiction* (also community-reported working over *Final Fantasy VII Remake*; thanks to `Phillyrider807`). |
| **Resident Evil 4 (`BioHazard RE:4`)** | Split NUP | Working | 0.0.36 | Validated on console over *Split Fiction* after raising the NSO/program preparation segment limit from `256 MiB` to `1024 MiB`. |
| **Yoshi and the Mysterious Book** | NUP | Working | 0.0.40 | Community-reported working and playable into gameplay (no red screen) over *Denshattack! Demo* and *Mario Kart World* (thanks to `hanlong`); host-dependent: over *Split Fiction* it boots with audio but renders a solid red screen in gameplay. |
| **Kirby and the Forgotten Land (Nintendo Switch 2 Edition + Star-Crossed World)** | NUP | Working | 0.0.37 | Community-reported working over *Mario Kart World* (`04004d300c5ae001`, reported memory `8960 MB` — automated in `0.0.37`; thanks to `@chinchila`, #17). |
| **Mario Kart World** | NUP | Working | 0.0.41 | Community-reported working at 60 FPS (v1.9.0, Automatic memory, thanks to `Phillyrider807` & `ExpertPiano2503`) over **Final Fantasy VII Rebirth** (`256 MB` Remote Memory / `80 MB` System Resource) and **The Legend of Zelda: Ocarina of Time**; requires a host title with at least **192 MB Remote Memory** and **64 MB System Resource** (crashes on lower-resource hosts like *FF7 Remake* or 48–64 MB hosts). |
| **Hyrule Warriors: Age of Imprisonment** | Split NUP | Working | 0.0.38 | Validated on console into gameplay over *Split Fiction* (`04003f40232de000`, `v196608`, Automatic memory) with the built-in `-512 MiB` NVN graphics pool reduction (`4655 → 4143 MiB` / `5050 → 4538 MiB`, based on `Kupie`'s startup pool analysis in `nx2-flow #46`). |
| **Stellar Blade** | NUP | Working | 0.0.39 | Community-reported working on console (launched over *Mario Kart World* or *The Legend of Zelda: Ocarina of Time*). |
| **Hogwarts Legacy (Nintendo Switch 2 Edition)** | NUP | Working | 0.0.42 | Community-reported working smoothly on console (sustained gameplay, menus and fast loads over *The Legend of Zelda: Ocarina of Time*; thanks to `ExpertPiano2503`). |
| **Resident Evil 7 biohazard** | NUP | Working | 0.0.42 | Community-reported working smoothly on console (sustained gameplay over *The Legend of Zelda: Ocarina of Time*; thanks to `ExpertPiano2503`). |
| **Resident Evil Village (`RE8`)** | NUP | Working | 0.0.42 | Community-reported working smoothly on console (sustained gameplay over *The Legend of Zelda: Ocarina of Time*; thanks to `ExpertPiano2503`). |
| **ELDEN RING Tarnished Edition** | NUP | Working | 0.0.45 | Community-reported working on console over **Cyberpunk 2077: Ultimate Edition**, **Mario Kart World**, and **Hogwarts Legacy (SW2 Edition)** (`0400f5802371e000`, v1.0.1) with the `v0.0.43` `>165` SVC thunk shift (#25, `@Etunts`) and the `v0.0.45` built-in 1-instruction graphics init patch (`0x02EF5E90 → 64 MiB`, fixes #35 / PR #36 by `@fsmirne`, validated on MKW & Hogwarts by `@yavahe`). |
| **Fire Emblem: Fortune's Weave** | NUP | Working | 0.0.43 | Community-reported working on console over *Final Fantasy VII Remake* (thanks to `Phillyrider807`). |
| **Super Mario Odyssey (Nintendo Switch 2 Edition)** | NUP | Working | 0.0.45 | Validated on console over *Split Fiction*. |
| **Resident Evil Requiem** | Split NUP | Working | 0.0.45 | Validated on console (`0400a58024718000`, 8-part split NUP) over *Pokémon Legends: Arceus*. |
| **Lies of P** | NUP | Working | 0.0.45 | Validated on console over *Split Fiction*. |
| **Xenoblade Chronicles: Definitive Edition (Nintendo Switch 2 Edition)** | NUP | Working | 0.0.45+ | Validated on console over *Mario Kart World* (`0400ff500e34a001`, v2.0.0, Automatic memory; gameplay, audio, rumble, `20.4 GB` `add-on content 1` upgrade pack, and saving/loading across boots) after fixing multi-program NUP layer ordering so Switch 2 Program 1 (`04...001`, 6 modules, `64 MB` Remote Memory / `96 MB` System Resource) layers over Program 0 (`04...000`, 3 Switch 1 `nvdrv` modules). |
| **Cyberpunk 2077: Ultimate Edition** | Split NUP (LZ4B) | Working | 0.0.39 | Community-reported working via Direct Loader over *Mario Kart World* and *Hogwarts Legacy (SW2 Edition)* (`0400ddb020648000`, Automatic memory; thanks to `@yavahe`) when repacked as **LZ4B** (or uncompressed `.nup`) to keep extra RAM free; standard Zstd `.nup` runs out of memory during NVN init, and requires a host with ≥128 MB Remote Memory / ≥64 MB System Resource. |

## Switch 1 (NSP / XCI / NSZ / SW1 NUP — Experimental LayeredFS)

Requires **kaiHEN `20261201.1` or newer** (recommended for `romfs.replace`, `main.npdm` overrides, `standin.nso`, and direct SD card saves; `20261128.1` minimum), `/switch/prod.keys` (for `.nsp` / `.xci` / `.nsz`; not needed for `01...` `.nup` dumps), and a compatible Switch 1 donor title.

> [!IMPORTANT]
> **Always reopen N Launcher after closing a Switch 1 (LayeredFS) game** before launching the donor host title directly from HOME, so N Launcher restores the donor's original files and original save data.

| Title | Format | Status | Version | Notes |
|---|---|---|---|---|
| **The Legend of Zelda: Link's Awakening** | SW1 · NSP (LayeredFS) | Working | 0.0.23 | Validated on console using **Pokémon Sword** or **Pokémon FireRed** as donor host (`SysRes 0 MB`); BKTR update `.nsp` patching validated on `0.0.24`. |
| **Kynseed** | SW1 · NSP (LayeredFS) | Working | 0.0.23 | Validated on console using **Pokémon Sword** as donor host (`SysRes 0 MB`). |
| **Super Mario Party** | SW1 · NSP (LayeredFS) | Working | 0.0.23 | Validated on console using **Pokémon Sword** as donor host (`SysRes 0 MB`). |
| **Scott Pilgrim EX** | SW1 · NSZ (LayeredFS) | Working | 0.0.24 | Streaming `.nsz` decompression validated on console using **Pokémon Legends: Arceus** as donor host. |
| **Pokémon Scarlet (Switch 1)** | SW1 · NSP (LayeredFS) | Working | 0.0.24 | Validated on console using **Pokémon Legends: Arceus** or **Pokémon Brilliant Diamond** as donor host (`SysRes 16 MB`). |
| **Pokémon Brilliant Diamond** | SW1 · NSP (LayeredFS) | Working | 0.0.29 | Validated on console with **kaiHEN `20261201.1`** using **Pokémon Legends: Arceus** as donor host (`romfs.replace` + `standin.nso`; direct SD card saving validated with donor save preserved intact). |
| **The Legend of Zelda: Breath of the Wild** | SW1 · NSP (LayeredFS) | Working | 0.0.30 | Validated on console with **kaiHEN `20261201.1`** (`nx2-flow v0.6.4` fixed `standin.nso`) using **Pokémon Legends: Arceus** as donor host. |
| **Another Eden Begins** | SW1 · NSP (LayeredFS) | Working | 0.0.31 | Validated on console with **kaiHEN `20261201.1`** using **Pokémon Legends: Arceus** as donor host. |
| **Metroid Prime 4: Beyond (Nintendo Switch 2 Edition)** | SW1 · Split NUP (LayeredFS) | Working | 0.0.32 | Validated on console (`010019a01e2f2000` Switch 1 binary packaged as `.nup`): auto-routed to LayeredFS extraction (`exefs/` + `romfs.bin`) and boots cleanly over a 64-bit Switch 1 donor on **kaiHEN `20261201.1`**. |
| **Super Mario Party Jamboree** | SW1 · NSP (LayeredFS) | Working | 0.0.44 | Validated on console with **kaiHEN `20261201.1`** (`Stand-in + SD saves: On`) after adding NCA compression-layer decompression for RomFS (`0x178` BKTR/LZ4 table, PR #34 by `@chinchila`). Note: re-extract if previously extracted on `0.0.43` or earlier. |
| **Pokémon Legends: Z-A (Switch 1)** | SW1 · NUP (LayeredFS) | Working | 0.0.43 | Validated on console with **kaiHEN `20261201.1`** (`Stand-in + SD saves: On`) using **Pokémon Legends: Arceus** as donor host (`0100f43008c44000`, `v2.0.2` `.nup`, `SysRes 16 MB`) after the source-built `standin.nso` upgrade (#24). |
| **1-2-Switch** | SW1 · NSP (LayeredFS) | Not working yet (donor-limited) | 0.0.23 | Extracts cleanly, but `main.npdm` requires a legacy 64-bit **`aspace=1` (36-bit / 2017)** Switch 1 donor; crashes on *Pokémon Sword* and *Let's Go, Pikachu!*. |
| **Pokémon: Let's Go, Pikachu!** | SW1 · NSP (LayeredFS) | Not working yet (donor-limited) | 0.0.23 | Extracts cleanly, but `main.npdm` requires **`bt` / `btm:u`** (Bluetooth / Poké Ball Plus) permissions; crashes on *Pokémon Sword* and *FireRed*. |
| **New Super Mario Bros. U Deluxe** | SW1 · NSZ (LayeredFS) | Not working yet (donor-limited) | 0.0.24 | Extracts cleanly with `.nsz` update `v1.0.2`, but is a 32-bit Switch 1 game (`kind=4`) and requires a **32-bit** Switch 1 donor (e.g., *Mario Kart 8 Deluxe*). |
| **The Legend of Zelda: Echoes of Wisdom** | SW1 · NSP (LayeredFS) | Working | 0.0.44 | Validated on console with **kaiHEN `20261201.1`** (`Stand-in + SD saves: On`) using **Pokémon Legends: Arceus** as donor host after adding NCA compression-layer decompression for RomFS (PR #34 by `@chinchila`). Note: re-extract if previously extracted on `0.0.43` or earlier. |
| **The Legend of Zelda: Tears of the Kingdom** | SW1 · NSP (LayeredFS) | Working | 0.0.42 | Validated on console with **kaiHEN `20261201.1`** (`Stand-in + SD saves: On`) using **Pokémon Legends: Arceus** (and community-validated over *Civilization VII* with v1.4.3 by `@chinchila`) after adding SD-backed temporary/cache storage and cross-title save handling to the source-built `standin.nso` (#23 / #24). |
| **Super Mario Odyssey** | SW1 · NSP (LayeredFS) | Working | 0.0.42 | Community-validated on console with **kaiHEN `20261201.1`** (`Stand-in + SD saves: On`) over *Civilization VII* and *Breath of the Wild* by `@chinchila` (#23 / #24). |
| **Teenage Mutant Ninja Turtles: Shredder's Revenge** | SW1 · LayeredFS | Working | 0.0.42 | Community-reported working on console over **Drift Legends 2** (thanks to `Phillyrider807`). |
| **Metroid Dread** | SW1 · LayeredFS | Working | 0.0.42 | Community-reported working on console over **Drift Legends 2** (thanks to `Phillyrider807`). |
| **MARVEL Cosmic Invasion** | SW1 · LayeredFS | Working | 0.0.42 | Community-reported working on console over **Drift Legends 2** (thanks to `Phillyrider807`). |
| **Mina the Hollower** | SW1 · LayeredFS | Working | 0.0.42 | Community-reported working on console over **Drift Legends 2** (thanks to `Phillyrider807`). |
| **Mario Kart 8 Deluxe** | SW1 · Split NSP (LayeredFS) | Not working yet | 0.0.35 | Extracts cleanly with update `v4.0.1` (64-bit, `aspace=3`, `SysRes 0 MB`, `97 MB` save), but crashes right after user selection over *Pokémon Sword* and *Pokémon Legends: Arceus* (both with `Stand-in + SD saves` On and Off). |
| **Winx Club - Moonlight Quest** | SW1 · NSP (LayeredFS) | Working | 0.0.44 | Validated on console with **kaiHEN `20261201.1`** (`Stand-in + SD saves: On`) after adding NCA compression-layer decompression for RomFS (firmware `23.x` `prod.keys`, PR #34 by `@chinchila`). Note: re-extract if previously extracted on `0.0.43` or earlier. |
| **FINAL FANTASY X/X-2 HD Remaster (+ X-2 Pack DLC)** | SW1 · NSP + DLC (LayeredFS) | Working | 0.0.44 | Community-validated on console (FW `23.0.1`, official **kaiHEN `20261201.1`**, FAT32) over *The Legend of Zelda: Breath of the Wild* with the `9.9 GB` X-2 Pack DLC served directly from SD and donor startup logo dismissal (PR #34 by `@chinchila`). |
