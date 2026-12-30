# SPDX-License-Identifier: MIT
"""Installed-games scanner and save-preserving uninstaller for FluFiNX2 PC Prep.

Works identically on:
  - Local mounted Switch SD cards (and GNOME GVFS MTP mounts)
  - USB MTP targets via `mtp_backend` (`mtp:/Nintendo Switch 2/SD Card`)

Guarantees that user saves (`save/`, `lfs-save/`, `lfs-save.bak/`, `.donor-saves/`)
are NEVER included in deletion paths or removed.
"""
from __future__ import annotations

import json
import pathlib
import re
import shutil
import struct
import subprocess
import tempfile
from dataclasses import dataclass, field
from typing import Callable

import mtp_backend

_HEX16_RE = re.compile(r"^[0-9a-f]{16}$")
_HEX4_RE = re.compile(r"^[0-9a-f]{4}$")
_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
_LOG_GAME_RE = re.compile(
    r"\[game\]\s+sdmc:/([^:]+):\s+the game\s+([0-9a-fA-F]{16}),\s+of\s+\d+\s+package\(s\)(?:\s+and\s+(\d+)\s+add-on content)?",
    re.IGNORECASE,
)
_LOG_VER_RE = re.compile(r'\[game\]\s+display version from NUP:\s+"([^"]*)"')
_LOG_LZ4B_RE = re.compile(r"\[game\]\s+(\d+)\s+of them are kept block-compressed \(LZ4B\)")

_PROTECTED_SEGMENTS = frozenset({"save", "lfs-save", "lfs-save.bak", ".donor-saves"})
_PROTECTED_ROOTS = frozenset({
    "",
    ".",
    "switch",
    "switch/flufinx2",
    "switch/flufinx2/compat",
    "switch/flufinx2/cache",
    "switch/flufinx2/content",
    "switch/flufinx2/logs",
    "switch/n-launcher",
    "kaihen",
    "kaihen/contents",
    "nx2",
    "nx2-flow",
})


def is_protected_save_path(rel_path: str) -> bool:
    """Defense-in-depth guard: returns True for any save path or critical root."""
    norm = rel_path.replace("\\", "/").strip("/")
    low = norm.lower()
    if low in _PROTECTED_ROOTS:
        return True
    parts = [p for p in low.split("/") if p]
    if any(p in ("..", ".") for p in parts):
        return True
    if any(p in _PROTECTED_SEGMENTS for p in parts):
        return True
    # Protect bare <tid> directory itself from recursive deletion (only delete it if proven empty)
    if len(parts) == 3 and parts[0] == "switch" and parts[1] in ("flufinx2", "n-launcher") and _HEX16_RE.match(parts[2]):
        return True
    return False


@dataclass
class InstalledGame:
    mode: str  # "direct" | "layeredfs"
    title_id: str  # 16-hex lowercase or ""
    title: str
    publisher: str = ""
    version: str = ""
    extra_info: str = ""
    size_bytes: int = 0
    split_parts: int = 0
    primary_rel: str = ""  # e.g. "Games/Switch2/XC2.nup" or "switch/flufinx2/<tid>/game"
    delete_paths: list[str] = field(default_factory=list)
    preserved_saves: list[str] = field(default_factory=list)
    active_in_donor: str = ""  # donor tid if mounted in kaihen/contents/<donor>
    blocked_reason: str = ""   # e.g. "donor_saves_active"
    icon_path: pathlib.Path | None = None
    exclusive_cache_count: int = 0
    exclusive_cache_bytes: int = 0
    dlc_count: int = 0
    is_lz4b: bool = False
    tid_dir_rel: str = ""      # e.g. "switch/flufinx2/<tid>" for optional empty-dir cleanup
    platform: str = "sw2"      # "sw2" | "sw1"
    game_folder_rel: str = ""  # optional per-game subfolder under games_dir for empty-dir cleanup

    @property
    def has_save(self) -> bool:
        return bool(self.preserved_saves)


@dataclass
class ScanSummary:
    games: list[InstalledGame] = field(default_factory=list)
    games_dir: str = "switch/flufinx2/input"
    content_cache_count: int = 0
    total_bytes: int = 0


class _SdFs:
    """Minimal unified adapter over a local POSIX/Windows SD root or an MTP URI."""

    def __init__(self, target: str):
        self.target = target.strip()
        self.is_mtp = mtp_backend.is_mtp_uri(self.target)
        self.root = None if self.is_mtp else pathlib.Path(self.target)

    def _local(self, rel: str) -> pathlib.Path:
        assert self.root is not None
        rel_clean = rel.replace("\\", "/").strip("/")
        return self.root / rel_clean if rel_clean else self.root

    def list_dir(self, rel: str) -> list[str]:
        if self.is_mtp:
            return mtp_backend.list_mtp_dir(self.target, rel)
        p = self._local(rel)
        if not p.is_dir():
            return []
        try:
            return sorted(child.name for child in p.iterdir())
        except OSError:
            return []

    def stat(self, rel: str) -> tuple[bool, bool, int]:
        if self.is_mtp:
            return mtp_backend.stat_mtp_entry(self.target, rel)
        p = self._local(rel)
        try:
            if not p.exists():
                return (False, False, 0)
            if p.is_dir():
                return (True, True, 0)
            return (True, False, p.stat().st_size)
        except OSError:
            return (False, False, 0)

    def read_bytes(self, rel: str, max_bytes: int = 0) -> bytes | None:
        if self.is_mtp:
            if max_bytes > 0:
                return mtp_backend.read_mtp_file_head(self.target, rel, max_bytes=max_bytes)
            return mtp_backend.read_mtp_file(self.target, rel)
        p = self._local(rel)
        try:
            if not p.is_file():
                return None
            with p.open("rb") as f:
                return f.read(max_bytes) if max_bytes > 0 else f.read()
        except OSError:
            return None

    def write_bytes(self, rel: str, data: bytes) -> None:
        rel_clean = rel.replace("\\", "/").strip("/")
        if self.is_mtp:
            with tempfile.NamedTemporaryFile(prefix="nlauncher_meta_", delete=False) as tf:
                tf.write(data)
                tmp_path = pathlib.Path(tf.name)
            try:
                mtp_backend.upload_single_file_to_mtp(
                    tmp_path,
                    self.target,
                    rel_clean,
                    lambda *_a: None,
                    lambda: False,
                    [None],
                )
            finally:
                try:
                    tmp_path.unlink(missing_ok=True)
                except OSError:
                    pass
            return
        p = self._local(rel_clean)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)

    def remove(self, rel: str) -> None:
        if self.is_mtp:
            mtp_backend.remove_mtp_path(self.target, rel)
            return
        p = self._local(rel)
        if not p.exists() and not p.is_symlink():
            return
        if p.is_dir() and not p.is_symlink():
            shutil.rmtree(p)
        else:
            p.unlink()

    def local_dir_size(self, rel: str) -> int:
        assert not self.is_mtp
        p = self._local(rel)
        if not p.exists():
            return 0
        if p.is_file():
            return p.stat().st_size
        total = 0
        for item in p.rglob("*"):
            try:
                if item.is_file():
                    total += item.stat().st_size
            except OSError:
                pass
        return total

    def split_or_file_size(self, rel: str) -> tuple[int, int]:
        """Returns `(size_bytes, split_parts)` for a file or split `00, 01...` folder."""
        exists, is_dir, size = self.stat(rel)
        if not exists:
            return (0, 0)
        if not is_dir:
            return (size, 1)
        if not self.is_mtp:
            parts = [c for c in self.list_dir(rel) if c.isdigit()]
            return (self.local_dir_size(rel), len(parts))
        entries = self.list_dir(rel)
        parts = [c for c in entries if c.isdigit()]
        total = 0
        for part in parts:
            ok, p_is_dir, psz = self.stat(f"{rel}/{part}")
            if ok and not p_is_dir:
                total += psz
        return (total, len(parts))


def _parse_kv_text(raw: bytes | None) -> dict[str, str]:
    out: dict[str, str] = {}
    if not raw:
        return out
    for line in raw.decode("utf-8", errors="replace").splitlines():
        s = line.strip()
        if not s or s.startswith("#") or "=" not in s:
            continue
        k, v = s.split("=", 1)
        out[k.strip()] = v.strip()
    return out


def _parse_library_v2(raw: bytes | None) -> dict[str, dict[str, str | int]]:
    """Parses FluFiNX2's `/switch/flufinx2/cache/library_v2.txt` TSV cache."""
    entries: dict[str, dict[str, str | int]] = {}
    if not raw:
        return entries
    for line in raw.decode("utf-8", errors="replace").splitlines():
        if not line.strip():
            continue
        cols = line.split("\t")
        if len(cols) < 5:
            continue
        rel = cols[0].replace("\\", "/").strip("/")
        try:
            size = int(cols[1].strip())
        except ValueError:
            size = 0
        tid = cols[3].strip().lower()
        title = cols[4].strip()
        publisher = cols[5].strip() if len(cols) > 5 else ""
        version = cols[6].strip() if len(cols) > 6 else ""
        summary = cols[7].strip() if len(cols) > 7 else ""
        entries[rel.lower()] = {
            "rel": rel,
            "size": size,
            "title_id": tid if _HEX16_RE.match(tid) else "",
            "title": title,
            "publisher": publisher,
            "version": version,
            "summary": summary,
        }
    return entries


def _parse_active_layered(raw: bytes | None) -> dict[str, str]:
    """Parses `/nx2-flow/.layered` tab-separated active LayeredFS descriptor."""
    out: dict[str, str] = {}
    if not raw:
        return out
    for line in raw.decode("utf-8", errors="replace").splitlines():
        if "\t" not in line:
            continue
        k, v = line.split("\t", 1)
        out[k.strip()] = v.strip()
    return out


def _read_local_nup_file_hashes(nup_path: pathlib.Path) -> set[str]:
    """Reads all SHA-256 hex digests from a local NUP's TOC (single or split folder) in milliseconds."""
    parts: list[pathlib.Path]
    if nup_path.is_dir():
        parts = sorted(p for p in nup_path.iterdir() if p.is_file() and p.name.isdigit())
    elif nup_path.is_file():
        parts = [nup_path]
    else:
        return set()
    if not parts:
        return set()

    def read_at(off: int, length: int) -> bytes:
        buf = bytearray()
        cur = off
        rem = length
        for pt in parts:
            sz = pt.stat().st_size
            if cur >= sz:
                cur -= sz
                continue
            take = min(rem, sz - cur)
            with pt.open("rb") as f:
                f.seek(cur)
                buf.extend(f.read(take))
            rem -= take
            cur = 0
            if rem <= 0:
                break
        return bytes(buf)

    hdr = read_at(0, 0x80)
    if len(hdr) < 0x80 or hdr[:4] != b"NUP\x01":
        return set()
    toc_at, toc_sz = struct.unpack_from("<QQ", hdr, 8)
    if toc_sz < 0x30 or toc_sz > 64 * 1024 * 1024:
        return set()
    toc = read_at(toc_at, toc_sz)
    if len(toc) < toc_sz or toc[:4] != b"TOC\x01":
        return set()
    pkg_cnt = struct.unpack_from("<I", toc, 4)[0]
    dir_cnt, file_cnt = struct.unpack_from("<QQ", toc, 8)
    files_off = 0x30 + pkg_cnt * 0x40 + dir_cnt * 0x18
    if files_off + file_cnt * 0x50 > len(toc):
        return set()
    hashes: set[str] = set()
    for i in range(file_cnt):
        rec_off = files_off + i * 0x50
        hashes.add(toc[rec_off + 32 : rec_off + 64].hex())
    return hashes


def _count_dlcs_from_summary(summary: str) -> int:
    m = re.search(r"(\d+)\s+added content", summary, re.IGNORECASE)
    return int(m.group(1)) if m else 0


def _ensure_icon(fs: _SdFs, tid: str, cache_dir: pathlib.Path, fallback_rel: str = "") -> pathlib.Path | None:
    if not tid and not fallback_rel:
        return None
    cache_dir.mkdir(parents=True, exist_ok=True)
    if tid:
        dst = cache_dir / f"sd_{tid}.jpg"
        if dst.is_file() and dst.stat().st_size > 0:
            return dst
        raw = fs.read_bytes(f"switch/flufinx2/cache/{tid}.jpg")
        if raw and len(raw) > 16:
            dst.write_bytes(raw)
            return dst
    if fallback_rel:
        key = tid or str(abs(hash(fallback_rel)))
        dst = cache_dir / f"sd_{key}.jpg"
        if dst.is_file() and dst.stat().st_size > 0:
            return dst
        raw = fs.read_bytes(fallback_rel)
        if raw and len(raw) > 16:
            dst.write_bytes(raw)
            return dst
    return None


def scan_installed_games(
    target: str,
    exe: pathlib.Path | None,
    cache_dir: pathlib.Path,
    progress_cb: Callable[[str], None] | None = None,
) -> ScanSummary:
    """Scans a local Switch SD card or USB MTP target and returns all Direct Load and LayeredFS games."""
    fs = _SdFs(target)
    summary = ScanSummary()
    if progress_cb:
        progress_cb("menu.cfg")

    mcfg = _parse_kv_text(fs.read_bytes("switch/flufinx2/menu.cfg"))
    games_dir = mcfg.get("games", "/switch/flufinx2/input").replace("\\", "/").strip("/")
    if not games_dir:
        games_dir = "switch/flufinx2/input"
    summary.games_dir = games_dir

    lib_map = _parse_library_v2(fs.read_bytes("switch/flufinx2/cache/library_v2.txt"))
    active_layered = _parse_active_layered(fs.read_bytes("nx2-flow/.layered"))
    active_home = active_layered.get("home", "").replace("\\", "/")
    active_donor = active_layered.get("folder", "").strip()
    active_saves_flag = active_layered.get("saves", "0").strip()
    active_tid = ""
    m_home = re.search(r"switch/flufinx2/([0-9a-fA-F]{16})/game", active_home)
    if m_home:
        active_tid = m_home.group(1).lower()

    # 1) Inspect /switch/flufinx2/ title folders (LayeredFS games, saves, Direct Load logs)
    if progress_cb:
        progress_cb("switch/flufinx2")
    nl_entries = fs.list_dir("switch/flufinx2")
    if "content" in nl_entries:
        content_entries = [c for c in fs.list_dir("switch/flufinx2/content") if _SHA256_RE.match(c.lower())]
        summary.content_cache_count = len(content_entries)
    else:
        content_entries = []

    saves_by_tid: dict[str, list[str]] = {}
    tid_children: dict[str, set[str]] = {}
    log_by_nup_rel: dict[str, dict[str, object]] = {}
    layered_games: list[InstalledGame] = []
    layered_tids: set[str] = set()

    for name in nl_entries:
        tid = name.lower()
        if not _HEX16_RE.match(tid):
            continue
        tid_rel = f"switch/flufinx2/{name}"
        children = set(fs.list_dir(tid_rel))
        tid_children[tid] = children

        saves: list[str] = []
        for sname in ("save", "lfs-save", "lfs-save.bak"):
            if sname in children:
                saves.append(f"{tid_rel}/{sname}")
        if saves:
            saves_by_tid[tid] = saves

        # Check if this title has a LayeredFS installation
        is_active = (tid == active_tid and bool(active_donor))
        if "game" in children or is_active:
            layered_tids.add(tid)
            info_kv = _parse_kv_text(fs.read_bytes(f"{tid_rel}/game/info.txt"))
            title = info_kv.get("title", "").strip() or tid.upper()
            publisher = info_kv.get("publisher", "").strip()
            version = info_kv.get("version", "").strip()

            dlc_count = 0
            aoc_size = 0
            if "aoc" in children:
                aoc_subs = [c for c in fs.list_dir(f"{tid_rel}/aoc") if _HEX4_RE.match(c.lower())]
                dlc_count = len(aoc_subs)
                if not fs.is_mtp:
                    aoc_size = fs.local_dir_size(f"{tid_rel}/aoc")
                else:
                    for sub in aoc_subs:
                        sz, _ = fs.split_or_file_size(f"{tid_rel}/aoc/{sub}")
                        aoc_size += sz

            game_size = 0
            split_parts = 0
            if not fs.is_mtp:
                if "game" in children:
                    game_size += fs.local_dir_size(f"{tid_rel}/game")
                if is_active:
                    game_size += fs.local_dir_size(f"kaihen/contents/{active_donor}")
                rb_ok, rb_dir, _ = fs.stat(f"{tid_rel}/game/romfs.bin")
                if rb_ok and rb_dir:
                    split_parts = len([c for c in fs.list_dir(f"{tid_rel}/game/romfs.bin") if c.isdigit()])
                elif is_active:
                    rb_ok2, rb_dir2, _ = fs.stat(f"kaihen/contents/{active_donor}/romfs.bin")
                    if rb_ok2 and rb_dir2:
                        split_parts = len([c for c in fs.list_dir(f"kaihen/contents/{active_donor}/romfs.bin") if c.isdigit()])
            else:
                # Fast MTP size estimate from romfs.bin (+ optional loose romfs/ overlay + active donor)
                if "game" in children:
                    rsz, rparts = fs.split_or_file_size(f"{tid_rel}/game/romfs.bin")
                    game_size += rsz
                    if rparts > 1:
                        split_parts = rparts
                    ov_ok, ov_dir, _ = fs.stat(f"{tid_rel}/game/romfs")
                    if ov_ok and ov_dir:
                        for entry in fs.list_dir(f"{tid_rel}/game/romfs")[:32]:
                            eok, edir, esz = fs.stat(f"{tid_rel}/game/romfs/{entry}")
                            if eok and not edir:
                                game_size += esz
                if is_active:
                    rsz, rparts = fs.split_or_file_size(f"kaihen/contents/{active_donor}/romfs.bin")
                    game_size += rsz
                    if rparts > 1:
                        split_parts = max(split_parts, rparts)
                    ov_ok, ov_dir, _ = fs.stat(f"kaihen/contents/{active_donor}/romfs")
                    if ov_ok and ov_dir:
                        for entry in fs.list_dir(f"kaihen/contents/{active_donor}/romfs")[:32]:
                            eok, edir, esz = fs.stat(f"kaihen/contents/{active_donor}/romfs/{entry}")
                            if eok and not edir:
                                game_size += esz

            del_paths: list[str] = []
            blocked = ""
            if is_active:
                if active_saves_flag != "0":
                    blocked = "donor_saves_active"
                else:
                    del_paths.append(f"kaihen/contents/{active_donor}")
                    del_paths.append("nx2-flow/.layered")
            if "game" in children:
                del_paths.append(f"{tid_rel}/game")
            if "aoc" in children:
                del_paths.append(f"{tid_rel}/aoc")
            for extra_f in ("game.cfg", "layered-log.txt"):
                if extra_f in children:
                    del_paths.append(f"{tid_rel}/{extra_f}")

            icon_p = _ensure_icon(fs, tid, cache_dir, f"{tid_rel}/game/icon.jpg")
            layered_games.append(
                InstalledGame(
                    mode="layeredfs",
                    title_id=tid,
                    title=title,
                    publisher=publisher,
                    version=version,
                    size_bytes=game_size + aoc_size,
                    split_parts=split_parts,
                    primary_rel=f"{tid_rel}/game",
                    delete_paths=del_paths,
                    preserved_saves=list(saves),
                    active_in_donor=active_donor if is_active else "",
                    blocked_reason=blocked,
                    icon_path=icon_p,
                    dlc_count=dlc_count,
                    tid_dir_rel=tid_rel,
                )
            )

        # Read first 4 KiB of log.txt to link Direct Load NUPs + LZ4B info
        if "log.txt" in children:
            head = fs.read_bytes(f"{tid_rel}/log.txt", max_bytes=4096)
            if head:
                txt = head.decode("utf-8", errors="replace")
                mg = _LOG_GAME_RE.search(txt)
                if mg:
                    nup_rel = mg.group(1).replace("\\", "/").strip("/")
                    mv = _LOG_VER_RE.search(txt)
                    ml = _LOG_LZ4B_RE.search(txt)
                    log_by_nup_rel[nup_rel.lower()] = {
                        "title_id": mg.group(2).lower(),
                        "dlc_count": int(mg.group(3)) if mg.group(3) else 0,
                        "version": mv.group(1) if mv else "",
                        "is_lz4b": bool(ml and int(ml.group(1)) > 0),
                    }

    # 2) Inspect <games_dir> (and 1 level of per-game subfolders) for Direct Load containers (.nup/.nsp/.xci/.nsz)
    if progress_cb:
        progress_cb(games_dir)
    direct_games: list[InstalledGame] = []
    direct_tids: set[str] = set()
    local_nup_hashes: dict[int, set[str]] = {}

    _CONTAINER_EXTS = (".nup", ".nsp", ".xci", ".nsz")

    def _is_container_name(name: str) -> bool:
        low = name.lower()
        return any(low.endswith(ext) for ext in _CONTAINER_EXTS)

    # Collect (rel_path, display_name, subfolder_rel) for top-level and 1-level subfolders
    candidates: list[tuple[str, str, str]] = []
    for entry in fs.list_dir(games_dir):
        rel = f"{games_dir}/{entry}"
        if _is_container_name(entry):
            candidates.append((rel, entry, ""))
            continue
        if entry.startswith("."):
            continue
        ok, is_dir, _ = fs.stat(rel)
        if ok and is_dir:
            for sub in fs.list_dir(rel):
                if _is_container_name(sub):
                    candidates.append((f"{rel}/{sub}", sub, rel))

    # Locate prod.keys on local SD (for inspecting uncached SW1 containers when needed)
    local_keys = ""
    if not fs.is_mtp and fs.root is not None:
        for kcand in (
            fs.root / "switch" / "prod.keys",
            fs.root / "switch" / "flufinx2" / "prod.keys",
            fs.root / "switch" / "n-launcher" / "prod.keys",
            pathlib.Path.home() / ".switch" / "prod.keys",
        ):
            if kcand.is_file():
                local_keys = str(kcand)
                break

    def _sw1_app_from_dlc_tid(dlc_tid: str) -> str:
        if not _HEX16_RE.match(dlc_tid):
            return ""
        v = int(dlc_tid, 16)
        base = v & ~0xFFF
        return f"{base - 0x1000:016x}" if base > 0x1000 else ""

    sw1_aux: list[dict[str, object]] = []  # standalone updates/DLCs to merge into their base game

    for rel, entry, sub_rel in candidates:
        low_entry = entry.lower()
        is_nup = low_entry.endswith(".nup")
        key = rel.lower()
        lib = lib_map.get(key, {})
        log_info = log_by_nup_rel.get(key, {})

        tid = str(lib.get("title_id") or log_info.get("title_id") or "").lower()
        if not tid:
            m_tid = re.search(r"\[([0-9a-fA-F]{16})\]", entry)
            if m_tid:
                tid = m_tid.group(1).lower()
        title = str(lib.get("title") or "")
        publisher = str(lib.get("publisher") or "")
        version = str(lib.get("version") or log_info.get("version") or "")
        extra = str(lib.get("summary") or "")
        role = extra.lower() if not is_nup and extra.lower() in ("update", "dlc") else "base"
        dlc_count = max(_count_dlcs_from_summary(extra), int(log_info.get("dlc_count") or 0))
        is_lz4b = bool(log_info.get("is_lz4b", False)) if is_nup else False
        size_bytes = int(lib.get("size") or 0)
        split_parts = 0

        exists, is_dir, fsize = fs.stat(rel)
        if not exists:
            continue
        if is_dir:
            parts = [c for c in fs.list_dir(rel) if c.isdigit()]
            split_parts = len(parts)
            if size_bytes == 0:
                size_bytes, split_parts = fs.split_or_file_size(rel)
        else:
            split_parts = 1
            if size_bytes == 0:
                size_bytes = fsize

        # On local SD, inspect any uncached container with nx2-prep for exact title/title_id/role/version
        if not fs.is_mtp and (not tid or not title or (not is_nup and role == "base" and not lib)) and exe and exe.is_file():
            try:
                icon_out = cache_dir / f"insp_{abs(hash(rel))}.jpg"
                icmd = [str(exe), "inspect", str(fs._local(rel)), "--icon-out", str(icon_out)]
                if not is_nup and local_keys:
                    icmd.extend(["--keys", local_keys])
                proc = subprocess.run(
                    icmd,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    timeout=15.0,
                )
                lines = (proc.stdout or "").strip().splitlines()
                if proc.returncode == 0 and lines:
                    insp = json.loads(lines[-1])
                    if insp.get("type") == "inspect":
                        if not is_nup and insp.get("is_update"):
                            role = "update"
                            tid = str(insp.get("base_title_id") or insp.get("title_id") or tid).lower()
                        elif not is_nup and insp.get("is_dlc"):
                            role = "dlc"
                            tid = str(insp.get("base_title_id") or insp.get("title_id") or tid).lower()
                        else:
                            tid = str(insp.get("base_title_id") or insp.get("title_id") or tid).lower() if not is_nup else str(insp.get("title_id") or tid).lower()
                        title = str(insp.get("title") or title)
                        publisher = str(insp.get("publisher") or publisher)
                        version = str(insp.get("version") or version)
                        if is_nup:
                            dlc_count = max(dlc_count, int(insp.get("aoc_count") or 0))
                            if int(insp.get("zstd_large_count", 0)) == 0 and size_bytes > 0:
                                is_lz4b = True
            except Exception:
                pass

        # Fallback heuristic for uncached Switch 1 update/DLC filenames (e.g. over MTP before first console scan)
        if not is_nup and role == "base":
            if _HEX16_RE.match(tid) and tid.endswith("800"):
                role = "update"
                tid = f"{int(tid, 16) & ~0xFFF:016x}"
            elif "[upd]" in low_entry or "[update]" in low_entry or "_update." in low_entry:
                role = "update"
            elif "[dlc]" in low_entry or "_dlc" in low_entry:
                role = "dlc"

        if not is_nup and role in ("update", "dlc"):
            app_tid = tid
            if role == "dlc" and _HEX16_RE.match(tid) and not (tid.endswith("000") and int(tid, 16) & 0x1000 == 0):
                # library_v2 stores DLC base id (app + 0x1000)
                if lib:
                    app_tid = _sw1_app_from_dlc_tid(tid) or tid
            sw1_aux.append({
                "rel": rel,
                "sub_rel": sub_rel,
                "role": role,
                "app_tid": app_tid,
                "size": size_bytes,
                "version": version,
            })
            continue

        if not title:
            title = pathlib.Path(sub_rel).name if sub_rel else entry
        if tid:
            direct_tids.add(tid)

        del_paths = [rel]
        tid_rel = f"switch/flufinx2/{tid}" if tid else ""
        if tid and tid not in layered_tids:
            ch = tid_children.get(tid, set())
            for f in ("running", "log.txt", "game.cfg"):
                if f in ch:
                    del_paths.append(f"{tid_rel}/{f}")

        icon_p = _ensure_icon(fs, tid, cache_dir)
        if icon_p is None and not fs.is_mtp:
            cand = cache_dir / f"insp_{abs(hash(rel))}.jpg"
            if cand.is_file() and cand.stat().st_size > 0:
                icon_p = cand

        g = InstalledGame(
            mode="direct",
            title_id=tid,
            title=title,
            publisher=publisher,
            version=version,
            extra_info=extra,
            size_bytes=size_bytes,
            split_parts=split_parts,
            primary_rel=rel,
            delete_paths=del_paths,
            preserved_saves=list(saves_by_tid.get(tid, [])),
            icon_path=icon_p,
            dlc_count=dlc_count,
            is_lz4b=is_lz4b,
            tid_dir_rel=tid_rel,
            platform="sw2" if is_nup else "sw1",
            game_folder_rel=sub_rel,
        )
        idx = len(direct_games)
        direct_games.append(g)

        if is_nup and not fs.is_mtp and content_entries:
            try:
                local_nup_hashes[idx] = _read_local_nup_file_hashes(fs._local(rel))
            except Exception:
                local_nup_hashes[idx] = set()

    # Merge Switch 1 update/DLC packages into their owning Direct base game (by Title ID or shared per-game subfolder)
    for aux in sw1_aux:
        aux_rel = str(aux["rel"])
        aux_sub = str(aux["sub_rel"])
        aux_tid = str(aux["app_tid"])
        aux_role = str(aux["role"])
        aux_sz = int(aux["size"])
        aux_ver = str(aux["version"])
        owner: InstalledGame | None = None
        for g in direct_games:
            if g.platform != "sw1":
                continue
            if aux_tid and g.title_id == aux_tid:
                owner = g
                break
            if aux_sub and g.game_folder_rel == aux_sub:
                owner = g
                break
        if owner is not None:
            owner.size_bytes += aux_sz
            if aux_rel not in owner.delete_paths:
                owner.delete_paths.append(aux_rel)
            if aux_role == "dlc":
                owner.dlc_count += 1
            elif aux_role == "update" and aux_ver:
                owner.version = aux_ver

    # 3) On local SD, match exclusive content/<sha256> caches per Direct Load NUP
    if not fs.is_mtp and content_entries and direct_games:
        hash_owners: dict[str, list[int]] = {}
        for idx, hset in local_nup_hashes.items():
            for h in hset:
                hash_owners.setdefault(h, []).append(idx)
        for cname in content_entries:
            owners = hash_owners.get(cname.lower(), [])
            if len(owners) == 1:
                owner = direct_games[owners[0]]
                crel = f"switch/flufinx2/content/{cname}"
                owner.delete_paths.append(crel)
                owner.exclusive_cache_count += 1
                owner.exclusive_cache_bytes += fs.local_dir_size(crel)

    # 4) Attach cache/<tid>.jpg to delete_paths ONLY when <tid> isn't shared across both modes
    for g in direct_games:
        if g.title_id and g.title_id not in layered_tids:
            c_rel = f"switch/flufinx2/cache/{g.title_id}.jpg"
            if fs.stat(c_rel)[0]:
                g.delete_paths.append(c_rel)
    for g in layered_games:
        if g.title_id and g.title_id not in direct_tids:
            c_rel = f"switch/flufinx2/cache/{g.title_id}.jpg"
            if fs.stat(c_rel)[0]:
                g.delete_paths.append(c_rel)

    # 5) Final defense-in-depth sanitization of delete_paths
    all_games = direct_games + layered_games
    for g in all_games:
        g.delete_paths = [p for p in g.delete_paths if not is_protected_save_path(p)]
    all_games.sort(key=lambda g: (g.title.lower(), g.mode, g.primary_rel.lower()))

    summary.games = all_games
    summary.total_bytes = sum(g.size_bytes + g.exclusive_cache_bytes for g in all_games)
    return summary


def uninstall_game(
    target: str,
    game: InstalledGame,
    progress_cb: Callable[[str, int, int], None] | None = None,
) -> list[str]:
    """Deletes all non-save game files for `game` while strictly preserving saves.

    Returns the list of removed relative paths.
    """
    if game.blocked_reason:
        raise RuntimeError(f"Uninstall blocked: {game.blocked_reason}")
    for p in game.delete_paths:
        if is_protected_save_path(p):
            raise RuntimeError(f"Safety refusal: protected save/root path in delete list: {p}")

    fs = _SdFs(target)
    removed: list[str] = []
    total = len(game.delete_paths)
    for idx, rel in enumerate(game.delete_paths, 1):
        if progress_cb:
            progress_cb(rel, idx - 1, max(1, total))
        fs.remove(rel)
        removed.append(rel)
        if progress_cb:
            progress_cb(rel, idx, max(1, total))

    # Remove per-game subfolder under games_dir if it is now 100% empty
    if game.game_folder_rel and not is_protected_save_path(game.game_folder_rel):
        remaining_gf = fs.list_dir(game.game_folder_rel)
        if not remaining_gf and fs.stat(game.game_folder_rel)[0]:
            fs.remove(game.game_folder_rel)
            removed.append(game.game_folder_rel)

    # Only remove <tid> container directory if it is now 100% empty (no save/, no lfs-save/, nothing left!)
    if game.tid_dir_rel:
        remaining = fs.list_dir(game.tid_dir_rel)
        if not remaining and fs.stat(game.tid_dir_rel)[0]:
            fs.remove(game.tid_dir_rel)
            removed.append(game.tid_dir_rel)

    return removed


def update_installed_game_metadata(
    target: str,
    game: InstalledGame,
    cache_dir: pathlib.Path,
    new_title: str | None = None,
    new_icon_bytes: bytes | None = None,
) -> InstalledGame:
    """Updates an installed game's title (LayeredFS info.txt) and/or cover icon on SD or MTP.

    Never touches save directories. Returns the updated InstalledGame instance.
    """
    fs = _SdFs(target)
    tid = (game.title_id or "").strip().lower()

    if new_title is not None and game.mode == "layeredfs" and tid:
        clean_title = " ".join(new_title.replace("\r", " ").replace("\n", " ").split()).strip()
        if not clean_title:
            raise ValueError("Title cannot be empty")
        info_rel = f"switch/flufinx2/{tid}/game/info.txt"
        raw = fs.read_bytes(info_rel)
        if raw is None:
            raise RuntimeError(f"Could not read /{info_rel}")
        lines = raw.decode("utf-8", errors="replace").splitlines()
        out_lines: list[str] = []
        replaced = False
        for line in lines:
            if line.startswith("title="):
                out_lines.append(f"title={clean_title}")
                replaced = True
            else:
                out_lines.append(line)
        if not replaced:
            out_lines.append(f"title={clean_title}")
        fs.write_bytes(info_rel, ("\n".join(out_lines) + "\n").encode("utf-8"))
        game.title = clean_title

    if new_icon_bytes:
        if not tid:
            raise RuntimeError("Cannot update cover art: game has no Title ID")
        fs.write_bytes(f"switch/flufinx2/cache/{tid}.jpg", new_icon_bytes)
        if game.mode == "layeredfs":
            fs.write_bytes(f"switch/flufinx2/{tid}/game/icon.jpg", new_icon_bytes)
        cache_dir.mkdir(parents=True, exist_ok=True)
        cached = cache_dir / f"{tid}.jpg"
        cached.write_bytes(new_icon_bytes)
        game.icon_path = cached

    return game
