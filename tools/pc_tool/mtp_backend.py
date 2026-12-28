# SPDX-License-Identifier: MIT
"""MTP transport backend for FluFiNX2 PC Prep.

Supports:
  - Linux KDE: `kioclient` / `kioclient5` (`mtp:/<Device>/<Storage>/...`)
  - Linux GNOME/GVFS: FUSE mount under `/run/user/<uid>/gvfs/mtp:*` (native filesystem path!)
  - Windows: Windows Portable Devices (WPD) via PowerShell `Shell.Application`
"""
from __future__ import annotations

import json
import os
import pathlib
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass
from typing import Callable


@dataclass
class MtpTarget:
    uri: str          # e.g. "mtp:/Nintendo Switch 2/SD Card" or "wpd://Nintendo Switch 2/SD Card"
    label: str        # human-readable label
    backend: str      # "kio" | "gvfs" | "wpd"
    local_mount: pathlib.Path | None = None  # populated for GVFS FUSE mounts


def is_mtp_uri(target: str) -> bool:
    t = target.strip().lower()
    return t.startswith("mtp:/") or t.startswith("wpd://")


def _kio_bin() -> str | None:
    return shutil.which("kioclient") or shutil.which("kioclient5")


def _run_kio(args: list[str], timeout: float | None = 30.0) -> subprocess.CompletedProcess[bytes]:
    kio = _kio_bin()
    if not kio:
        raise RuntimeError("kioclient is not installed")
    cmd = [kio, "--noninteractive", *args]
    return subprocess.run(cmd, capture_output=True, timeout=timeout)


def _join_mtp(base_uri: str, rel: str) -> str:
    base = base_uri.rstrip("/")
    rel_clean = rel.strip("/")
    return f"{base}/{rel_clean}" if rel_clean else base


def _kio_ls(uri: str, timeout: float = 10.0) -> list[str]:
    proc = _run_kio(["ls", uri], timeout=timeout)
    if proc.returncode != 0:
        return []
    out = proc.stdout.decode("utf-8", errors="replace")
    entries: list[str] = []
    for line in out.splitlines():
        name = line.strip()
        if not name or name in (".", ".."):
            continue
        # Ignore Qt/D-Bus diagnostic lines if any ever leak to stdout
        if name.startswith("qt.") or name.startswith("kf."):
            continue
        entries.append(name)
    return entries


def detect_mtp_targets() -> list[MtpTarget]:
    """Detects connected Switch / MTP SD storages without blocking for long."""
    targets: list[MtpTarget] = []

    # 1) Linux GVFS FUSE mount (GNOME/XFCE/Cinnamon): already a real POSIX directory!
    if sys.platform.startswith("linux"):
        uid = os.getuid()
        gvfs_dir = pathlib.Path(f"/run/user/{uid}/gvfs")
        if gvfs_dir.is_dir():
            try:
                for dev in sorted(gvfs_dir.iterdir()):
                    if not dev.name.startswith("mtp:"):
                        continue
                    for stor in sorted(dev.iterdir()):
                        if stor.is_dir():
                            targets.append(
                                MtpTarget(
                                    uri=str(stor),
                                    label=f"{stor.name} (MTP/GVFS)",
                                    backend="gvfs",
                                    local_mount=stor,
                                )
                            )
            except PermissionError:
                pass

    # 2) Linux KDE kio-mtp (`kioclient`)
    if sys.platform.startswith("linux") and _kio_bin():
        try:
            devices = _kio_ls("mtp:/", timeout=6.0)
            for dev in devices:
                storages = _kio_ls(f"mtp:/{dev}/", timeout=6.0)
                if not storages:
                    # Freshly-plugged Switch MTP sessions can take a moment to expose storages
                    time.sleep(0.4)
                    storages = _kio_ls(f"mtp:/{dev}/", timeout=6.0)
                for stor in storages:
                    uri = f"mtp:/{dev}/{stor}"
                    targets.append(MtpTarget(uri=uri, label=f"{dev} · {stor} (MTP)", backend="kio"))
        except Exception:
            pass

    # 3) Windows WPD via PowerShell Shell.Application
    if os.name == "nt":
        ps_script = r"""
$shell = New-Object -ComObject Shell.Application
$pc = $shell.NameSpace(17)
foreach ($item in $pc.Items()) {
    if ($item.Path -like '::*' -or $item.Type -match 'Portable|Switch|MTP') {
        $devFolder = $item.GetFolder
        if ($devFolder) {
            foreach ($stor in $devFolder.Items()) {
                if ($stor.Name -match 'SD|Card|External|MicroSD|Internal') {
                    Write-Output ($item.Name + "|" + $stor.Name)
                }
            }
        }
    }
}
"""
        try:
            proc = subprocess.run(
                ["powershell", "-NoProfile", "-Command", ps_script],
                capture_output=True,
                text=True,
                timeout=8.0,
            )
            if proc.returncode == 0:
                for line in proc.stdout.splitlines():
                    if "|" in line:
                        dev, stor = line.strip().split("|", 1)
                        uri = f"wpd://{dev}/{stor}"
                        targets.append(MtpTarget(uri=uri, label=f"{dev} · {stor} (MTP)", backend="wpd"))
        except Exception:
            pass

    # Prefer entries mentioning Switch / SD Card first
    targets.sort(
        key=lambda t: (
            "switch" not in t.uri.lower(),
            "sd" not in t.uri.lower(),
            t.uri.lower(),
        )
    )
    return targets


def read_mtp_file(base_uri: str, rel_path: str, timeout: float = 15.0) -> bytes | None:
    """Reads a small file (menu.cfg, prod.keys, library_v2.txt, icons) from an MTP SD card root."""
    if base_uri.startswith("mtp:/") and _kio_bin():
        url = _join_mtp(base_uri, rel_path)
        try:
            proc = _run_kio(["cat", url], timeout=timeout)
            if proc.returncode == 0 and proc.stdout:
                return proc.stdout
        except Exception:
            return None
    return None


def read_mtp_file_head(base_uri: str, rel_path: str, max_bytes: int = 8192, timeout: float = 10.0) -> bytes | None:
    """Streams at most `max_bytes` from an MTP file and terminates early (avoids downloading huge files)."""
    if not (base_uri.startswith("mtp:/") and _kio_bin()):
        return None
    kio = _kio_bin()
    assert kio is not None
    url = _join_mtp(base_uri, rel_path)
    proc = subprocess.Popen(
        [kio, "--noninteractive", "cat", url],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        assert proc.stdout is not None
        data = proc.stdout.read(max_bytes)
        return data if data else None
    except Exception:
        return None
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=min(3.0, timeout))
            except subprocess.TimeoutExpired:
                proc.kill()


def list_mtp_dir(base_uri: str, rel_path: str = "", timeout: float = 12.0) -> list[str]:
    """Lists immediate entry names inside `base_uri/rel_path` over MTP."""
    if base_uri.startswith("mtp:/") and _kio_bin():
        return _kio_ls(_join_mtp(base_uri, rel_path), timeout=timeout)
    return []


def stat_mtp_entry(base_uri: str, rel_path: str, timeout: float = 10.0) -> tuple[bool, bool, int]:
    """Returns `(exists, is_dir, size_bytes)` for `base_uri/rel_path` over MTP."""
    if not (base_uri.startswith("mtp:/") and _kio_bin()):
        return (False, False, 0)
    url = _join_mtp(base_uri, rel_path)
    try:
        proc = _run_kio(["stat", url], timeout=timeout)
    except Exception:
        return (False, False, 0)
    if proc.returncode != 0:
        return (False, False, 0)
    is_dir = False
    size = 0
    for line in proc.stdout.decode("utf-8", errors="replace").splitlines():
        parts = line.strip().split(None, 1)
        if len(parts) != 2:
            continue
        k, v = parts[0].upper(), parts[1].strip()
        if k == "SIZE":
            try:
                size = int(v)
            except ValueError:
                pass
        elif k == "MIME_TYPE" and "directory" in v.lower():
            is_dir = True
        elif k == "FILE_TYPE" and v.startswith("004"):
            is_dir = True
    return (True, is_dir, size)


def remove_mtp_path(base_uri: str, rel_path: str, timeout: float = 180.0) -> None:
    """Recursively removes a file or folder at `base_uri/rel_path` over MTP."""
    rel_clean = rel_path.strip("/")
    if not rel_clean:
        raise RuntimeError("Refusing to remove MTP root")
    if base_uri.startswith("mtp:/") and _kio_bin():
        url = _join_mtp(base_uri, rel_clean)
        proc = _run_kio(["rm", url], timeout=timeout)
        if proc.returncode != 0:
            err = proc.stderr.decode("utf-8", errors="replace").strip()
            # Ignore already-absent path cleanly
            if "does not exist" in err.lower() or "noentry" in err.lower():
                return
            raise RuntimeError(err or f"kioclient rm failed (exit {proc.returncode}) for {rel_clean}")
        return
    raise RuntimeError(f"MTP removal is not supported for URI: {base_uri}")


def get_mtp_storage_space(base_uri: str, timeout: float = 5.0) -> tuple[int, int]:
    """Queries `(total_bytes, free_bytes)` for an MTP storage root.

    - Linux KDE (`mtp:/<Device>/<Storage>`): queries `org.kde.kiod6`/`org.kde.kiod5` `/modules/kmtpd` via `busctl`.
    - Windows WPD (`wpd://<Device>/<Storage>`): queries `Shell.Application` `System.Capacity` / `System.FreeSpace`.
    Returns `(0, 0)` if unavailable.
    """
    if base_uri.startswith("mtp:/") and sys.platform.startswith("linux"):
        rest = base_uri[len("mtp:/") :].strip("/")
        if "/" not in rest:
            return (0, 0)
        dev_name, stor_name = rest.split("/", 1)
        stor_name = stor_name.split("/", 1)[0]
        busctl = shutil.which("busctl")
        if not busctl:
            return (0, 0)

        def call_json(service: str, obj: str, iface: str, method: str, is_prop: bool = False):
            cmd = [busctl, "--user", "--json=short", "get-property" if is_prop else "call", service, obj, iface, method]
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
            if proc.returncode != 0 or not proc.stdout.strip():
                return None
            return json.loads(proc.stdout).get("data")

        for service in ("org.kde.kiod6", "org.kde.kiod5"):
            try:
                devs_data = call_json(service, "/modules/kmtpd", "org.kde.kmtp.Daemon", "listDevices")
                if not devs_data or not isinstance(devs_data[0], list):
                    continue
                for dev_obj in devs_data[0]:
                    fn = call_json(service, dev_obj, "org.kde.kmtp.Device", "friendlyName", is_prop=True)
                    if str(fn or "").strip().lower() != dev_name.lower():
                        continue
                    stors_data = call_json(service, dev_obj, "org.kde.kmtp.Device", "listStorages")
                    if not stors_data or not isinstance(stors_data[0], list):
                        continue
                    for stor_obj in stors_data[0]:
                        desc = call_json(service, stor_obj, "org.kde.kmtp.Storage", "description", is_prop=True)
                        if str(desc or "").strip().lower() != stor_name.lower():
                            continue
                        total = int(call_json(service, stor_obj, "org.kde.kmtp.Storage", "maxCapacity", is_prop=True) or 0)
                        free = int(call_json(service, stor_obj, "org.kde.kmtp.Storage", "freeSpaceInBytes", is_prop=True) or 0)
                        if total > 0:
                            return (total, max(0, min(free, total)))
            except Exception:
                continue
        return (0, 0)

    if base_uri.startswith("wpd://") and os.name == "nt":
        rest = base_uri[len("wpd://") :].strip("/")
        if "/" not in rest:
            return (0, 0)
        dev_name, stor_name = rest.split("/", 1)
        ps = r"""
param([string]$DevName, [string]$StorName)
$shell = New-Object -ComObject Shell.Application
$pc = $shell.NameSpace(17)
$dev = $pc.Items() | Where-Object { $_.Name -eq $DevName } | Select-Object -First 1
if (-not $dev) { exit 1 }
$stor = $dev.GetFolder.Items() | Where-Object { $_.Name -eq $StorName } | Select-Object -First 1
if (-not $stor) { exit 1 }
$cap = $stor.ExtendedProperty("System.Capacity")
$free = $stor.ExtendedProperty("System.FreeSpace")
Write-Output "$cap|$free"
"""
        try:
            proc = subprocess.run(
                ["powershell", "-NoProfile", "-Command", ps, "-DevName", dev_name, "-StorName", stor_name],
                capture_output=True,
                text=True,
                timeout=timeout,
            )
            if proc.returncode == 0 and "|" in proc.stdout:
                c_str, f_str = proc.stdout.strip().split("|", 1)
                total, free = int(c_str), int(f_str)
                if total > 0:
                    return (total, max(0, min(free, total)))
        except Exception:
            pass
    return (0, 0)


def inspect_mtp_sd(base_uri: str, cache_dir: pathlib.Path) -> dict:
    """Reads menu.cfg games folder, storage capacity, and caches prod.keys from the Switch over MTP."""
    games_dir = "/switch/flufinx2/input"
    cfg_raw = read_mtp_file(base_uri, "switch/flufinx2/menu.cfg")
    if cfg_raw:
        for line in cfg_raw.decode("utf-8", errors="replace").splitlines():
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            if k.strip() == "games" and v.strip():
                games_dir = v.strip()
                break

    cached_keys = ""
    for rel in ("switch/prod.keys", "switch/flufinx2/prod.keys", "switch/n-launcher/prod.keys"):
        raw = read_mtp_file(base_uri, rel)
        if raw and b"header_key" in raw.lower():
            cache_dir.mkdir(parents=True, exist_ok=True)
            dst = cache_dir / "mtp_prod.keys"
            dst.write_bytes(raw)
            cached_keys = str(dst)
            break

    total_bytes, free_bytes = get_mtp_storage_space(base_uri)

    return {
        "type": "fs_info",
        "fs_type": "mtp",
        "is_mtp": True,
        # Over MTP we cannot probe raw FAT32 vs exFAT magic directly; default to FAT32-safe
        # (<4 GiB split parts work seamlessly on BOTH FAT32 and exFAT in FluFiNX2 + kaiHEN).
        "is_fat32": True,
        "free_bytes": free_bytes,
        "total_bytes": total_bytes,
        "games_dir": games_dir,
        "prod_keys": cached_keys,
    }


def _kio_mkdir_p(base_uri: str, rel_dir: str, created_cache: set[str]) -> None:
    rel_clean = rel_dir.strip("/")
    if not rel_clean or rel_clean in created_cache:
        return
    parts = [p for p in rel_clean.split("/") if p]
    cur = ""
    for part in parts:
        cur = f"{cur}/{part}" if cur else part
        if cur in created_cache:
            continue
        url = _join_mtp(base_uri, cur)
        # Check if parent already contains this directory or just call mkdir (ignoring already-exists)
        _run_kio(["mkdir", url], timeout=20.0)
        created_cache.add(cur)


def _kio_upload_file(
    local_file: pathlib.Path,
    dest_uri: str,
    cancel_check: Callable[[], bool],
    proc_holder: list[subprocess.Popen[bytes] | None],
) -> None:
    kio = _kio_bin()
    if not kio:
        raise RuntimeError("kioclient is not available for MTP transfer")

    # Switch 2 MTP rejects --overwrite on existing files with Access Denied; delete first cleanly.
    _run_kio(["remove", dest_uri], timeout=20.0)
    if cancel_check():
        raise RuntimeError("canceled")

    proc = subprocess.Popen(
        [kio, "--noninteractive", "copy", str(local_file), dest_uri],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    proc_holder[0] = proc
    try:
        while proc.poll() is None:
            if cancel_check():
                proc.terminate()
                try:
                    proc.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    proc.kill()
                raise RuntimeError("canceled")
            time.sleep(0.15)
        rc = proc.returncode
        stderr_txt = (proc.stderr.read() if proc.stderr else b"").decode("utf-8", errors="replace").strip()
        if rc != 0:
            raise RuntimeError(stderr_txt or f"kioclient copy failed (exit {rc}) for {local_file.name}")
    finally:
        proc_holder[0] = None


def _wpd_upload_tree(
    local_root: pathlib.Path,
    base_uri: str,
    progress_cb: Callable[[str, int, int, float], None],
    cancel_check: Callable[[], bool],
) -> None:
    """Uploads local_root contents into Windows WPD device (`wpd://<Device>/<Storage>`)."""
    rest = base_uri[len("wpd://") :].strip("/")
    if "/" not in rest:
        raise RuntimeError("Invalid WPD URI (expected wpd://Device/Storage)")
    dev_name, stor_name = rest.split("/", 1)

    files = sorted(p for p in local_root.rglob("*") if p.is_file())
    total_bytes = sum(p.stat().st_size for p in files)
    done_bytes = 0
    t0 = time.monotonic()

    # Copy top-level folders via PowerShell Shell.Application CopyHere (16 = Yes to all)
    ps = r"""
param([string]$DevName, [string]$StorName, [string]$LocalRoot)
$shell = New-Object -ComObject Shell.Application
$pc = $shell.NameSpace(17)
$dev = $pc.Items() | Where-Object { $_.Name -eq $DevName } | Select-Object -First 1
if (-not $dev) { throw "MTP device not found: $DevName" }
$stor = $dev.GetFolder.Items() | Where-Object { $_.Name -eq $StorName } | Select-Object -First 1
if (-not $stor) { throw "MTP storage not found: $StorName" }
$dest = $stor.GetFolder
$src = $shell.NameSpace($LocalRoot)
foreach ($item in $src.Items()) {
    $dest.CopyHere($item, 16)
}
"""
    if cancel_check():
        raise RuntimeError("canceled")
    progress_cb("MTP upload (Windows WPD)…", 0, max(1, total_bytes), 0.0)
    proc = subprocess.run(
        ["powershell", "-NoProfile", "-Command", ps, "-DevName", dev_name, "-StorName", stor_name, "-LocalRoot", str(local_root)],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError(proc.stderr.strip() or "Windows WPD copy failed")
    done_bytes = total_bytes
    secs = max(0.05, time.monotonic() - t0)
    progress_cb("MTP upload complete", done_bytes, max(1, total_bytes), (done_bytes / (1024 * 1024)) / secs)


def upload_tree_to_mtp(
    local_root: pathlib.Path,
    base_uri: str,
    progress_cb: Callable[[str, int, int, float], None],
    cancel_check: Callable[[], bool],
    proc_holder: list[subprocess.Popen[bytes] | None] | None = None,
) -> int:
    """Uploads all files under `local_root` into the MTP SD card `base_uri`.

    Returns total bytes uploaded.
    """
    if base_uri.startswith("wpd://"):
        _wpd_upload_tree(local_root, base_uri, progress_cb, cancel_check)
        return sum(p.stat().st_size for p in local_root.rglob("*") if p.is_file())

    if not base_uri.startswith("mtp:/"):
        raise RuntimeError(f"Unsupported MTP URI: {base_uri}")

    holder = proc_holder if proc_holder is not None else [None]
    files = sorted(p for p in local_root.rglob("*") if p.is_file())
    total_bytes = sum(p.stat().st_size for p in files)
    done_bytes = 0
    created_dirs: set[str] = set()
    t0 = time.monotonic()

    for idx, fpath in enumerate(files, 1):
        if cancel_check():
            raise RuntimeError("canceled")
        rel = fpath.relative_to(local_root).as_posix()
        rel_dir = fpath.parent.relative_to(local_root).as_posix()
        if rel_dir and rel_dir != ".":
            _kio_mkdir_p(base_uri, rel_dir, created_dirs)

        fsize = fpath.stat().st_size
        secs = max(0.05, time.monotonic() - t0)
        mbps = (done_bytes / (1024 * 1024)) / secs if done_bytes > 0 else 0.0
        progress_cb(f"MTP ({idx}/{len(files)}): {rel}", done_bytes, max(1, total_bytes), mbps)

        dest_uri = _join_mtp(base_uri, rel)
        _kio_upload_file(fpath, dest_uri, cancel_check, holder)

        done_bytes += fsize
        secs = max(0.05, time.monotonic() - t0)
        mbps = (done_bytes / (1024 * 1024)) / secs
        progress_cb(f"MTP ({idx}/{len(files)}): {rel}", done_bytes, max(1, total_bytes), mbps)

    return total_bytes


def upload_single_file_to_mtp(
    local_file: pathlib.Path,
    base_uri: str,
    rel_dest: str,
    progress_cb: Callable[[str, int, int, float], None],
    cancel_check: Callable[[], bool],
    proc_holder: list[subprocess.Popen[bytes] | None] | None = None,
) -> int:
    """Uploads one file directly to `base_uri/rel_dest` without creating a local staging copy."""
    if not base_uri.startswith("mtp:/"):
        raise RuntimeError(f"Direct single-file upload only supported for kio mtp:/ URIs: {base_uri}")
    holder = proc_holder if proc_holder is not None else [None]
    fsize = local_file.stat().st_size
    rel_clean = rel_dest.strip("/")
    rel_dir = rel_clean.rsplit("/", 1)[0] if "/" in rel_clean else ""
    created: set[str] = set()
    if rel_dir:
        _kio_mkdir_p(base_uri, rel_dir, created)
    t0 = time.monotonic()
    progress_cb(f"MTP: {local_file.name}", 0, max(1, fsize), 0.0)
    _kio_upload_file(local_file, _join_mtp(base_uri, rel_clean), cancel_check, holder)
    secs = max(0.05, time.monotonic() - t0)
    progress_cb(f"MTP: {local_file.name}", fsize, max(1, fsize), (fsize / (1024 * 1024)) / secs)
    return fsize


def choose_staging_root(source_path: pathlib.Path, needed_bytes: int) -> pathlib.Path:
    """Chooses a disk-backed (non-tmpfs) staging directory with maximum available free space."""
    candidates: list[pathlib.Path] = []
    # 1) Same drive as the source game (usually a large HDD/SSD, never RAM tmpfs!)
    src_parent = source_path.parent if source_path.is_file() else source_path.parent
    if src_parent.exists():
        candidates.append(src_parent / ".nx2prep-staging")
    # 2) User cache directory (~/.cache/flufinx2-prep/staging)
    candidates.append(pathlib.Path.home() / ".cache" / "flufinx2-prep" / "staging")

    best: pathlib.Path | None = None
    best_free = -1
    for cand in candidates:
        probe = cand.parent
        try:
            probe.mkdir(parents=True, exist_ok=True)
            # Verify writable
            free = shutil.disk_usage(probe).free
            if free > best_free:
                best_free = free
                best = cand
        except OSError:
            continue
    if best is None:
        best = pathlib.Path.home() / ".cache" / "flufinx2-prep" / "staging"
    if needed_bytes > 0 and best_free >= 0 and best_free < needed_bytes:
        # Still return the largest-free candidate; nx2-prep will report clear error if space runs out
        pass
    return best
