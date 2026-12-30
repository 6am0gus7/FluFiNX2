#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Synthetic host tests for the PC preparation engine (tools/pc_tool/nx2_prep.cpp)."""
from __future__ import annotations

import hashlib
import json
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
EXE = pathlib.Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else ROOT / "build" / "pc_tool" / "nx2-prep"
PROBE = pathlib.Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else ROOT / "build" / "probe"


def zstd_raw(data: bytes) -> bytes:
    """Builds a valid multi-block Zstd frame using raw uncompressed blocks (no external zstd needed)."""
    out = bytearray(b"\x28\xb5\x2f\xfd")
    # Single-segment frame with 4-byte FCS
    out.append(0xA0)
    out.extend(struct.pack("<I", len(data)))
    chunk_max = 128 * 1024 - 1
    pos = 0
    while True:
        chunk = data[pos : pos + chunk_max]
        pos += len(chunk)
        last = 1 if pos >= len(data) else 0
        # Block header: last(1) | type=0(raw)(2) | size(21)
        hdr = (len(chunk) << 3) | last
        out.extend(hdr.to_bytes(3, "little"))
        out.extend(chunk)
        if last:
            break
    return bytes(out)


def make_nso() -> tuple[bytes, str]:
    text = bytearray(256)
    struct.pack_into("<I", text, 4, 0x20)
    struct.pack_into("<II", text, 0x10, 0xD40006C1, 0xD40003E1)
    text[0x20:0x24] = b"MOD0"
    struct.pack_into("<6i", text, 0x24, 0x1020 - 0x20, 0x3000 - 0x20, 0x4000 - 0x20, 0, 0, 0x3000 - 0x20)
    segs = [bytes(text), bytes(64), b"DATA" + bytes(12)]
    h = bytearray(256)
    h[:4] = b"NSO0"
    struct.pack_into("<I", h, 12, 0x38)
    struct.pack_into("<I", h, 0x3C, 0x1000)
    payload = bytearray()
    for i, (mem, seg) in enumerate(zip([0, 0x1000, 0x2000], segs)):
        struct.pack_into("<III", h, 16 + i * 16, 256 + len(payload), mem, len(seg))
        struct.pack_into("<I", h, 0x60 + 4 * i, len(seg))
        h[0xA0 + i * 32 : 0xC0 + i * 32] = hashlib.sha256(seg).digest()
        payload.extend(seg)
    image = segs[0] + bytes(0x1000 - 256) + segs[1] + bytes(0x1000 - 64) + segs[2]
    return bytes(h) + bytes(payload), hashlib.sha256(image).hexdigest()


def make_npdm(is_64bit: bool = True, aspace: int = 3, sys_res_mb: int = 16, services: list[str] | None = None) -> bytes:
    sac = bytearray()
    for svc in services or []:
        sb = svc.encode("ascii")
        assert 1 <= len(sb) <= 8
        sac.append(len(sb) - 1)
        sac.extend(sb)
    aci_off = 0x80
    sac_off = 0x40
    buf = bytearray(aci_off + sac_off + len(sac))
    buf[0:4] = b"META"
    buf[0x0C] = (1 if is_64bit else 0) | ((aspace & 7) << 1)
    struct.pack_into("<I", buf, 0x14, sys_res_mb << 20)
    struct.pack_into("<I", buf, 0x70, aci_off)
    buf[aci_off : aci_off + 4] = b"ACI0"
    struct.pack_into("<II", buf, aci_off + 0x28, sac_off, len(sac))
    buf[aci_off + sac_off :] = sac
    return bytes(buf)


def make_meta_tlv(title: str, publisher: str, version: str, icon: bytes, npdm: bytes) -> bytes:
    facts = [
        (0, npdm),
        (2, icon),
        (3, version.encode("utf-8") + b"\x00"),
        (4, title.encode("utf-8") + b"\x00"),
        (5, publisher.encode("utf-8") + b"\x00"),
    ]
    out = bytearray()
    for kind, data in facts:
        if not data:
            continue
        out.extend(struct.pack("<HHI", kind, 0, len(data)))
        out.extend(data)
    return bytes(out)


def make_nup(packages: list[dict]) -> bytes:
    """Builds a spec-compliant NUP v1 container from package specs.

    Each package dict has:
      title_id: int, kind: int (0=base, 1=update, 2=dlc), version: int,
      exefs: {name: (raw_bytes, codec)}, romfs: {rel_path: (raw_bytes, codec)},
      meta_tlv: bytes (optional)
    """
    pool = bytearray()

    def intern(name: str) -> tuple[int, int]:
        b = name.encode("utf-8")
        at = len(pool)
        pool.extend(b)
        return at, len(b)

    dirs: list[tuple[int, int, int, int]] = []  # (name_off, name_len, first_child, child_count)
    dir_children: list[list[tuple[str, object]]] = []  # placeholder tree
    files: list[tuple[int, int, bytes, int]] = []  # (name_off, name_len, raw_bytes, codec)

    # First reserve root directory 0
    pkg_dir_indices: list[tuple[int, int]] = []  # (exefs_dir, romfs_dir)

    def build_dir_tree(file_map: dict[str, tuple[bytes, int]]) -> int:
        if not file_map:
            return 0xFFFFFFFF
        root_node: dict = {"dirs": {}, "files": {}}
        for rel, val in file_map.items():
            parts = rel.split("/")
            cur = root_node
            for dname in parts[:-1]:
                cur = cur["dirs"].setdefault(dname, {"dirs": {}, "files": {}})
            cur["files"][parts[-1]] = val

        def emit_node(node: dict, name: str) -> int:
            idx = len(dirs)
            no, nl = intern(name) if name else (0, 0)
            dirs.append((no, nl, 0, 0))
            dir_children.append([])
            ch_list: list[tuple[str, int]] = []
            for dn, sub in sorted(node["dirs"].items()):
                sub_idx = emit_node(sub, dn)
                ch_list.append(("dir", sub_idx))
            for fn, (raw, codec) in sorted(node["files"].items()):
                f_idx = len(files)
                fno, fnl = intern(fn)
                files.append((fno, fnl, raw, codec))
                ch_list.append(("file", f_idx))
            dir_children[idx] = ch_list  # type: ignore[assignment]
            return idx

        return emit_node(root_node, "root")

    # Root dir 0 (unused placeholder so indices match typical NUPs)
    dirs.append((0, 0, 0, 0))
    dir_children.append([])
    for pk in packages:
        ed = build_dir_tree(pk.get("exefs", {}))
        rd = build_dir_tree(pk.get("romfs", {}))
        pkg_dir_indices.append((ed, rd))

    children: list[int] = []
    dir_count = len(dirs)
    for idx in range(dir_count):
        first = len(children)
        for kind, ref in dir_children[idx]:  # type: ignore[misc]
            children.append(ref if kind == "dir" else dir_count + ref)  # type: ignore[operator]
        no, nl, _, _ = dirs[idx]
        dirs[idx] = (no, nl, first, len(dir_children[idx]))

    table_size = 0x30 + len(packages) * 0x40 + len(dirs) * 0x18 + len(files) * 0x50
    pool_at = table_size + len(children) * 4
    toc = bytearray(pool_at + len(pool))
    toc[0:4] = b"TOC\x01"
    struct.pack_into("<IQQQQ", toc, 4, len(packages), len(dirs), len(files), pool_at, len(pool))

    blob_at = 0x80 + len(toc)
    payload = bytearray()

    for i, pk in enumerate(packages):
        ed, rd = pkg_dir_indices[i]
        meta_tlv = pk.get("meta_tlv", b"")
        meta_at = blob_at + len(payload) if meta_tlv else 0
        payload.extend(meta_tlv)
        struct.pack_into(
            "<QIIIIBB",
            toc,
            0x30 + i * 0x40,
            pk["title_id"],
            0,
            ed,
            rd,
            pk.get("version", 0),
            pk.get("kind", 0),
            0,
        )
        struct.pack_into("<QI", toc, 0x30 + i * 0x40 + 0x20, meta_at, len(meta_tlv))

    at = 0x30 + len(packages) * 0x40
    for d in dirs:
        struct.pack_into("<IIII", toc, at, *d)
        at += 0x18

    for no, nl, raw, codec in files:
        stored = zstd_raw(raw) if codec == 1 else raw
        struct.pack_into("<IIQQQ", toc, at, no, nl, len(raw), blob_at + len(payload), len(stored))
        toc[at + 32 : at + 64] = hashlib.sha256(raw).digest()
        toc[at + 64] = codec
        at += 0x50
        payload.extend(stored)

    for i, ch in enumerate(children):
        struct.pack_into("<I", toc, table_size + 4 * i, ch)
    toc[pool_at:] = pool

    hdr = bytearray(0x80)
    hdr[0:4] = b"NUP\x01"
    struct.pack_into("<QQ", hdr, 8, 0x80, len(toc))
    hdr[0x18:0x38] = hashlib.sha256(toc).digest()
    struct.pack_into("<QQI", hdr, 0x38, blob_at, blob_at + len(payload), len(packages))
    return bytes(hdr) + bytes(toc) + bytes(payload)


def run_prep(*args: str) -> dict:
    proc = subprocess.run([str(EXE), *args], capture_output=True, text=True, encoding="utf-8")
    lines = [l for l in proc.stdout.strip().splitlines() if l.strip()]
    if not lines:
        raise AssertionError(f"Empty output (rc={proc.returncode}): stderr={proc.stderr}")
    last = json.loads(lines[-1])
    if proc.returncode != 0:
        raise AssertionError(f"nx2-prep failed (rc={proc.returncode}): {last} stderr={proc.stderr}")
    return last


class PcToolTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory(prefix="nx2prep_test_")
        self.root = pathlib.Path(self.tmp.name)

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_lz4_self_test(self) -> None:
        proc = subprocess.run([str(EXE), "test-lz4"], capture_output=True, text=True, check=True)
        self.assertIn("PASS", proc.stdout)

    def test_fs_info_and_menu_cfg(self) -> None:
        sd = self.root / "sd"
        cfg = sd / "switch" / "flufinx2" / "menu.cfg"
        cfg.parent.mkdir(parents=True)
        cfg.write_text("games=/games/sw2\nlanguage=es\n", encoding="utf-8")
        info = run_prep("fs-info", str(sd))
        self.assertEqual(info["type"], "fs_info")
        self.assertEqual(info["games_dir"], "/games/sw2")
        self.assertGreater(info["total_bytes"], 0)

    def test_inspect_auto_detection_modes(self) -> None:
        nso_bytes, _ = make_nso()
        fake_jpg = b"\xff\xd8\xff\xe0FAKEJPEG\xff\xd9"

        # 1) Native Switch 2 NUP -> direct
        npdm_sw2 = make_npdm(is_64bit=True, aspace=3, sys_res_mb=64, services=["fsp-srv", "hid"])
        p_sw2 = self.root / "native_sw2.nup"
        p_sw2.write_bytes(make_nup([{
            "title_id": 0x0400AA0000001000,
            "kind": 0,
            "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_sw2, 0)},
            "romfs": {"data/big.bin": (b"ABCD1234" * 20000, 1)},
            "meta_tlv": make_meta_tlv("Nebula Drift SW2", "Test Studio", "1.2.0", fake_jpg, npdm_sw2),
        }]))
        icon_out = self.root / "icon.jpg"
        r = run_prep("inspect", str(p_sw2), "--icon-out", str(icon_out))
        self.assertEqual(r["recommended_mode"], "direct")
        self.assertEqual(r["reason"], "sw2_native")
        self.assertEqual(r["title"], "Nebula Drift SW2")
        self.assertEqual(r["version"], "1.2.0")
        self.assertTrue(r["has_icon"])
        self.assertEqual(icon_out.read_bytes(), fake_jpg)

        # 2) Switch 2 Edition NUP whose main.npdm requires Switch 1 nvdrv -> layeredfs
        npdm_nvdrv = make_npdm(is_64bit=True, aspace=3, sys_res_mb=16, services=["fsp-srv", "nvdrv"])
        p_nvdrv = self.root / "sw2_ed_nvdrv.nup"
        p_nvdrv.write_bytes(make_nup([{
            "title_id": 0x0400BB0000002000,
            "kind": 0,
            "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_nvdrv, 0)},
            "romfs": {"a.txt": (b"hello", 0)},
            "meta_tlv": make_meta_tlv("Hybrid Edition", "Studio", "2.0.0", fake_jpg, npdm_nvdrv),
        }]))
        r2 = run_prep("inspect", str(p_nvdrv))
        self.assertEqual(r2["recommended_mode"], "layeredfs")
        self.assertEqual(r2["reason"], "npdm_nvdrv")
        self.assertTrue(r2["npdm"]["uses_nvdrv"])

        # 3) Multi-program Switch 2 Edition (Program 0 SW1 nvdrv + Program 1 SW2 native) -> picks Program 1 -> direct!
        p_multi = self.root / "multi_prog_sw2.nup"
        p_multi.write_bytes(make_nup([
            {
                "title_id": 0x0400CC0000003000,
                "kind": 0,
                "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_nvdrv, 0)},
                "romfs": {"old.bin": (b"sw1", 0)},
            },
            {
                "title_id": 0x0400CC0000003001,
                "kind": 0,
                "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_sw2, 0)},
                "romfs": {"new.bin": (b"sw2", 0)},
                "meta_tlv": make_meta_tlv("MultiProg SW2", "Studio", "2.0.0", fake_jpg, npdm_sw2),
            },
        ]))
        r3 = run_prep("inspect", str(p_multi))
        self.assertEqual(r3["title_id"], "0400cc0000003001")
        self.assertEqual(r3["recommended_mode"], "direct")
        self.assertEqual(r3["reason"], "sw2_native")

        # 4) Switch 1 01... NUP -> layeredfs
        p_sw1 = self.root / "sw1_game.nup"
        p_sw1.write_bytes(make_nup([{
            "title_id": 0x0100DD0000004000,
            "kind": 0,
            "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_nvdrv, 0)},
            "romfs": {"file.bin": (b"sw1data", 0)},
            "meta_tlv": make_meta_tlv("Classic SW1", "Studio", "1.0.0", fake_jpg, npdm_nvdrv),
        }]))
        r4 = run_prep("inspect", str(p_sw1))
        self.assertEqual(r4["recommended_mode"], "layeredfs")
        self.assertEqual(r4["reason"], "sw1_title_id")

    def test_direct_install_repack_lz4b_exfat_and_fat32_split(self) -> None:
        nso_bytes, nso_sha = make_nso()
        npdm_sw2 = make_npdm(is_64bit=True, aspace=3, sys_res_mb=64, services=["fsp-srv"])
        fake_jpg = b"\xff\xd8\xff\xe0ICON\xff\xd9"
        # Two RomFS files compressed in Zstd (> 64 KiB so --repack-lz4b always converts them):
        # big_a is highly compressible; big_b includes pseudo-random bytes so the repacked NUP
        # is > 96 KiB and genuinely spans >= 3 parts under --part-size 32768.
        big_a = (b"Switch2FastStreamingBlock!!" * 6000) + bytes(range(256)) * 50  # ~175 KB
        rng_chunks = b"".join(hashlib.sha256(f"blk-{i}".encode()).digest() for i in range(3000))  # 96 KB
        big_b = (b"HEADER_REPEAT_" * 500) + rng_chunks
        src = self.root / "StellarTest.nup"
        src.write_bytes(make_nup([{
            "title_id": 0x0400EE0000005000,
            "kind": 0,
            "exefs": {"main": (nso_bytes, 1), "main.npdm": (npdm_sw2, 0)},
            "romfs": {"a.bin": (big_a, 1), "sub/b.bin": (big_b, 1)},
            "meta_tlv": make_meta_tlv("Stellar Test", "Dev", "1.0.0", fake_jpg, npdm_sw2),
        }]))

        # A) exFAT single-file install with LZ4B repacking
        sd_exfat = self.root / "sd_exfat"
        sd_exfat.mkdir()
        done_exfat = run_prep(
            "install", str(src), "--sd", str(sd_exfat),
            "--mode", "auto", "--fs", "exfat", "--repack-lz4b", "always"
        )
        self.assertEqual(done_exfat["mode"], "direct")
        self.assertEqual(done_exfat["repacked_files"], 2)
        self.assertFalse(done_exfat["split_fat32"])
        out_nup = pathlib.Path(done_exfat["output_path"])
        self.assertTrue(out_nup.is_file())
        self.assertTrue((sd_exfat / "switch" / "flufinx2" / "cache" / "0400ee0000005000.jpg").is_file())
        gcfg_direct = (sd_exfat / "switch" / "flufinx2" / "0400ee0000005000" / "game.cfg").read_text(encoding="utf-8")
        self.assertIn("sw2_mode=direct", gcfg_direct)
        self.assertNotIn("force_lfs=", gcfg_direct)

        # Verify repacked NUP with FluFiNX2's own probe AND inspect (0 Zstd large files left!)
        if PROBE.is_file():
            pr = subprocess.run([str(PROBE), str(out_nup), "--prepare"], capture_output=True, text=True, check=True)
            self.assertIn(nso_sha, pr.stdout)
        # Also verify extracting the repacked LZ4B NUP back to LayeredFS produces exact RomFS contents!
        sd_verify = self.root / "sd_verify"
        sd_verify.mkdir()
        vdone = run_prep("install", str(out_nup), "--sd", str(sd_verify), "--mode", "layeredfs", "--fs", "exfat")
        romfs_bin = pathlib.Path(vdone["output_path"]) / "romfs.bin"
        romfs_bytes = romfs_bin.read_bytes()
        self.assertIn(big_a, romfs_bytes)
        self.assertIn(big_b, romfs_bytes)

        # B) FAT32 split install with tiny custom --part-size (32 KiB) so header/TOC & LZ4B tables cross part boundaries!
        sd_fat32 = self.root / "sd_fat32"
        sd_fat32.mkdir()
        done_fat32 = run_prep(
            "install", str(src), "--sd", str(sd_fat32),
            "--mode", "auto", "--fs", "fat32", "--repack-lz4b", "always", "--part-size", "32768"
        )
        self.assertTrue(done_fat32["split_fat32"])
        split_dir = pathlib.Path(done_fat32["output_path"])
        self.assertTrue(split_dir.is_dir())
        parts = sorted(p.name for p in split_dir.iterdir())
        self.assertGreaterEqual(len(parts), 3)
        self.assertEqual(parts[0], "00")
        if PROBE.is_file():
            pr2 = subprocess.run([str(PROBE), str(split_dir), "--prepare"], capture_output=True, text=True, check=True)
            self.assertIn(nso_sha, pr2.stdout)

    def test_layeredfs_nup_install_exfat_and_fat32_preserves_metadata(self) -> None:
        nso_bytes, _ = make_nso()
        npdm_nvdrv = make_npdm(is_64bit=True, aspace=3, sys_res_mb=32, services=["fsp-srv", "nvdrv", "bt"])
        fake_jpg = b"\xff\xd8\xff\xe0SW2ED\xff\xd9"
        payload = b"LayeredFSData0123456789" * 4000
        src = self.root / "HybridTitle.nup"
        src.write_bytes(make_nup([{
            "title_id": 0x0400FF0000006000,
            "kind": 0,
            "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_nvdrv, 0)},
            "romfs": {"assets/voice.bin": (payload, 1)},
            "meta_tlv": make_meta_tlv("Synthetic Hybrid Edition", "Synthetic Studio", "2.1.0", fake_jpg, npdm_nvdrv),
        }]))

        # FAT32 split extraction (--part-size 32768 forces romfs.bin/00, 01...)
        sd = self.root / "sd_lfs"
        sd.mkdir()
        done = run_prep("install", str(src), "--sd", str(sd), "--mode", "auto", "--fs", "fat32", "--part-size", "32768")
        self.assertEqual(done["mode"], "layeredfs")
        game_dir = sd / "switch" / "flufinx2" / "0400ff0000006000" / "game"
        self.assertTrue((game_dir / "exefs" / "main").is_file())
        self.assertTrue((game_dir / "exefs" / "sdk.stub").is_file())
        self.assertTrue((game_dir / "icon.jpg").is_file())
        self.assertTrue((sd / "switch" / "flufinx2" / "cache" / "0400ff0000006000.jpg").is_file())
        self.assertTrue((game_dir / "romfs.bin").is_dir())
        self.assertTrue((game_dir / "romfs.bin" / "00").is_file())

        # Verify info.txt has full title/publisher/version/NPDM metadata
        info_txt = (game_dir / "info.txt").read_text(encoding="utf-8")
        self.assertIn("title=Synthetic Hybrid Edition", info_txt)
        self.assertIn("publisher=Synthetic Studio", info_txt)
        self.assertIn("version=2.1.0", info_txt)
        self.assertIn("sys_res_mb=32", info_txt)
        self.assertIn("special_svcs=bt", info_txt)

        # Verify game.cfg has force_lfs=1 and no sw2_mode for 04... Switch 2 title in LayeredFS mode
        gcfg = (sd / "switch" / "flufinx2" / "0400ff0000006000" / "game.cfg").read_text(encoding="utf-8")
        self.assertIn("force_lfs=1", gcfg)
        self.assertNotIn("sw2_mode=", gcfg)

        # Reinstalling the same title in Direct mode clears force_lfs and persists sw2_mode=direct
        done_dir = run_prep("install", str(src), "--sd", str(sd), "--mode", "direct", "--fs", "exfat")
        self.assertEqual(done_dir["mode"], "direct")
        gcfg2 = (sd / "switch" / "flufinx2" / "0400ff0000006000" / "game.cfg").read_text(encoding="utf-8")
        self.assertIn("sw2_mode=direct", gcfg2)
        self.assertNotIn("force_lfs=", gcfg2)

        # Reinstalling back in LayeredFS mode restores force_lfs=1 and clears sw2_mode
        done_lfs2 = run_prep("install", str(src), "--sd", str(sd), "--mode", "layeredfs", "--fs", "exfat")
        self.assertEqual(done_lfs2["mode"], "layeredfs")
        gcfg3 = (sd / "switch" / "flufinx2" / "0400ff0000006000" / "game.cfg").read_text(encoding="utf-8")
        self.assertIn("force_lfs=1", gcfg3)
        self.assertNotIn("sw2_mode=", gcfg3)

    def test_direct_nup_with_embedded_update_uses_base_title_id_for_cfg(self) -> None:
        nso_bytes, _ = make_nso()
        npdm_sw2 = make_npdm(is_64bit=True, aspace=3, sys_res_mb=64, services=["fsp-srv", "hid"])
        fake_jpg = b"\xff\xd8\xff\xe0UPDTEST\xff\xd9"
        src = self.root / "Sw2WithUpdate.nup"
        src.write_bytes(make_nup([
            {
                "title_id": 0x0400AB0000007000,
                "kind": 0,
                "version": 0,
                "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_sw2, 0)},
                "romfs": {"base.bin": (b"BASE" * 256, 0)},
                "meta_tlv": make_meta_tlv("Synthetic SW2 Base", "Test Pub", "1.0.0", fake_jpg, npdm_sw2),
            },
            {
                "title_id": 0x0400AB0000007800,
                "kind": 1,
                "version": 0x10000,
                "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_sw2, 0)},
                "romfs": {"patch.bin": (b"PATCH" * 256, 0)},
                "meta_tlv": make_meta_tlv("Synthetic SW2 Base", "Test Pub", "1.1.0", fake_jpg, npdm_sw2),
            },
        ]))
        insp = run_prep("inspect", str(src))
        self.assertEqual(insp["title_id"], "0400ab0000007000")
        sd = self.root / "sd_sw2_upd"
        sd.mkdir()
        done = run_prep("install", str(src), "--sd", str(sd), "--mode", "direct", "--fs", "exfat")
        self.assertEqual(done["title_id"], "0400ab0000007000")
        self.assertTrue((sd / "switch" / "flufinx2" / "cache" / "0400ab0000007000.jpg").is_file())
        gcfg = (sd / "switch" / "flufinx2" / "0400ab0000007000" / "game.cfg").read_text(encoding="utf-8")
        self.assertIn("sw2_mode=direct", gcfg)
        self.assertFalse((sd / "switch" / "flufinx2" / "0400ab0000007800").exists())

    def test_layeredfs_nup_extracts_embedded_aocs(self) -> None:
        nso_bytes, _ = make_nso()
        npdm_sw2 = make_npdm(is_64bit=True, aspace=3, sys_res_mb=96, services=["fsp-srv", "hid"])
        fake_jpg = b"\xff\xd8\xff\xe0DLCTEST\xff\xd9"
        base_data = b"BaseGameData" * 512
        dlc1_v0 = b"OldExpansionData" * 512
        dlc1_v1 = b"UpdatedExpansionData" * 512
        dlc99_data = b"VoicePack99Data" * 1024

        src = self.root / "WithEmbeddedDLCs.nup"
        src.write_bytes(make_nup([
            {
                "title_id": 0x0400DD0000008001,
                "kind": 0,
                "version": 0x110000,
                "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_sw2, 0)},
                "romfs": {"main/data.bin": (base_data, 1)},
                "meta_tlv": make_meta_tlv("Synthetic RPG With DLC", "Test Pub", "3.0.1", fake_jpg, npdm_sw2),
            },
            {
                "title_id": 0x0100DD0000009001,
                "kind": 2,
                "version": 0,
                "romfs": {"exp/story.bin": (dlc1_v0, 1)},
            },
            {
                "title_id": 0x0100DD0000009001,
                "kind": 2,
                "version": 0x30000,
                "romfs": {"exp/story.bin": (dlc1_v1, 1)},
            },
            {
                "title_id": 0x0100DD0000009063,
                "kind": 2,
                "version": 0,
                "romfs": {"audio/jp.bin": (dlc99_data, 1)},
            },
        ]))

        # Inspect should report aoc_count == 2 (indices 0001 and 0063)
        insp = run_prep("inspect", str(src))
        self.assertEqual(insp["aoc_count"], 2)

        # Forced LayeredFS install should extract BOTH game/ and aoc/0001/00 + aoc/0063/00 with .ok markers
        sd = self.root / "sd_nup_aoc"
        sd.mkdir()
        done = run_prep("install", str(src), "--sd", str(sd), "--mode", "layeredfs", "--fs", "exfat")
        self.assertEqual(done["mode"], "layeredfs")
        self.assertEqual(done["dlcs_installed"], 2)

        aoc_root = sd / "switch" / "flufinx2" / "0400dd0000008000" / "aoc"
        self.assertTrue((aoc_root / "0001" / "00").is_file())
        self.assertTrue((aoc_root / "0001" / ".ok").is_file())
        self.assertTrue((aoc_root / "0063" / "00").is_file())
        self.assertTrue((aoc_root / "0063" / ".ok").is_file())

        # Verify RomFS header (0x50) and latest version payload inside extracted AOC images
        aoc1 = (aoc_root / "0001" / "00").read_bytes()
        self.assertEqual(struct.unpack_from("<Q", aoc1, 0)[0], 0x50)
        self.assertIn(dlc1_v1, aoc1)
        self.assertNotIn(dlc1_v0, aoc1)

        aoc99 = (aoc_root / "0063" / "00").read_bytes()
        self.assertEqual(struct.unpack_from("<Q", aoc99, 0)[0], 0x50)
        self.assertIn(dlc99_data, aoc99)

        # Re-running without --force should reuse both game and AOCs cleanly
        done2 = run_prep("install", str(src), "--sd", str(sd), "--mode", "layeredfs", "--fs", "exfat")
        self.assertEqual(done2["dlcs_installed"], 2)

    def test_backend_localization_and_mtp_helpers(self) -> None:
        sys.path.insert(0, str(ROOT / "tools" / "pc_tool"))
        import mtp_backend
        import n_launcher_prep

        # Ensure Portuguese sw1_container strings translate cleanly into English and Spanish
        pt_prog = "Extraindo RomFS (FAT32) · 45% · 120 / 260 MB · 12 arqs"
        en_prog = n_launcher_prep.localize_backend_text(pt_prog, "en")
        es_prog = n_launcher_prep.localize_backend_text(pt_prog, "es")
        self.assertEqual(en_prog, "Extracting RomFS (FAT32) · 45% · 120 / 260 MB · 12 files")
        self.assertEqual(es_prog, "Extrayendo RomFS (FAT32) · 45% · 120 / 260 MB · 12 archs")

        pt_err = "Failed to read container metadata: Coloque prod.keys em /switch/prod.keys"
        self.assertIn("Place prod.keys", n_launcher_prep.localize_backend_text(pt_err, "en"))
        self.assertIn("Coloca prod.keys", n_launcher_prep.localize_backend_text(pt_err, "es"))

        req = "Requires: Switch 2 (Native) · SysRes 16 MB · Save 32 MB"
        self.assertEqual(
            n_launcher_prep.localize_backend_text(req, "es"),
            "Requiere: Switch 2 (Nativo) · SysRes 16 MB · Guardado 32 MB",
        )
        self.assertEqual(
            n_launcher_prep.localize_backend_text(req, "pt"),
            "Requer: Switch 2 (Nativo) · SysRes 16 MB · Save 32 MB",
        )

        # MTP URI detection and disk-backed staging helper
        self.assertTrue(mtp_backend.is_mtp_uri("mtp:/Nintendo Switch 2/SD Card"))
        self.assertTrue(mtp_backend.is_mtp_uri("wpd://Nintendo Switch 2/SD Card"))
        self.assertFalse(mtp_backend.is_mtp_uri("/mnt/sd"))

        fake_src = self.root / "Game.nup"
        fake_src.write_bytes(b"test")
        staging = mtp_backend.choose_staging_root(fake_src, 1024)
        self.assertTrue(staging.parent.exists())

        # Settings persistence round-trip
        cfg_path = self.root / "cfg" / "settings.json"
        saved_keys = self.root / "prod.keys"
        saved_keys.write_text("header_key = 00\n", encoding="utf-8")
        payload = {
            "language": "es",
            "fs_mode": "fat32",
            "repack_mode": "always",
            "auto_start": True,
            "prod_keys": str(saved_keys),
            "last_sd": "mtp:/Nintendo Switch 2/SD Card",
        }
        n_launcher_prep.save_gui_settings(payload, cfg_path)
        loaded = n_launcher_prep.load_gui_settings(cfg_path)
        self.assertEqual(loaded, payload)

    def test_sd_manager_scan_and_safe_uninstall_preserves_saves(self) -> None:
        sys.path.insert(0, str(ROOT / "tools" / "pc_tool"))
        import sd_manager

        # Verify defense-in-depth save protection guard
        for protected in (
            "switch/flufinx2/0400aa0000008001/save",
            "switch/flufinx2/0400aa0000008001/save/slot0.sav",
            "switch/flufinx2/0100bb0000000000/lfs-save",
            "switch/flufinx2/0100bb0000000000/lfs-save.bak",
            "nx2/.donor-saves/0400cc000000e000",
            "switch/flufinx2/0400aa0000008001",
            "switch/flufinx2",
        ):
            self.assertTrue(sd_manager.is_protected_save_path(protected), protected)

        sd = self.root / "sd_mgr"
        games_dir = sd / "Games" / "Switch2"
        nl_dir = sd / "switch" / "flufinx2"
        cache_dir = nl_dir / "cache"
        content_dir = nl_dir / "content"
        games_dir.mkdir(parents=True)
        cache_dir.mkdir(parents=True)
        content_dir.mkdir(parents=True)

        (nl_dir / "menu.cfg").write_text("games=/Games/Switch2\n", encoding="utf-8")

        nso_bytes, _ = make_nso()
        npdm_sw2 = make_npdm(is_64bit=True, aspace=3, sys_res_mb=64, services=["fsp-srv", "hid"])
        shared_blob = b"SharedAssetBlob" * 200
        excl_blob = b"ExclusiveGame1Blob" * 200
        other_blob = b"ExclusiveGame2Blob" * 200
        shared_sha = hashlib.sha256(shared_blob).hexdigest()
        excl_sha = hashlib.sha256(excl_blob).hexdigest()

        # Two Direct Load NUPs sharing one RomFS file hash + one exclusive hash
        nup1 = games_dir / "GameOne.nup"
        nup1.write_bytes(make_nup([{
            "title_id": 0x0400111100000001,
            "kind": 0,
            "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_sw2, 0)},
            "romfs": {"shared.bin": (shared_blob, 0), "only1.bin": (excl_blob, 0)},
        }]))
        nup2 = games_dir / "GameTwo.nup"
        nup2.write_bytes(make_nup([{
            "title_id": 0x0400222200000001,
            "kind": 0,
            "exefs": {"main": (nso_bytes, 0), "main.npdm": (npdm_sw2, 0)},
            "romfs": {"shared.bin": (shared_blob, 0), "only2.bin": (other_blob, 0)},
        }]))

        # Create content/<sha256> caches (one exclusive to GameOne, one shared with GameTwo)
        (content_dir / excl_sha).mkdir()
        (content_dir / excl_sha / "data").write_bytes(b"C" * 4096)
        (content_dir / shared_sha).mkdir()
        (content_dir / shared_sha / "data").write_bytes(b"S" * 4096)

        # Direct Load metadata, save (MUST BE PRESERVED!), log.txt, icon
        g1_dir = nl_dir / "0400111100000001"
        (g1_dir / "save").mkdir(parents=True)
        (g1_dir / "save" / "progress.sav").write_bytes(b"MY_SAVE_DATA")
        (g1_dir / "log.txt").write_text(
            "[game] sdmc:/Games/Switch2/GameOne.nup: the game 0400111100000001, of 1 package(s) and 2 add-on content package(s)\n"
            '[game] display version from NUP: "1.5.0"\n'
            "[game] 3 of them are kept block-compressed (LZ4B): streaming\n",
            encoding="utf-8",
        )
        (g1_dir / "running").write_text("1", encoding="utf-8")
        (cache_dir / "0400111100000001.jpg").write_bytes(b"\xff\xd8\xff\xe0ICON1\xff\xd9" + b"\x00" * 32)
        (cache_dir / "library_v2.txt").write_text(
            f"/Games/Switch2/GameOne.nup\t{nup1.stat().st_size}\t123\t0400111100000001\tSynthetic Direct One\tPub\t1.5.0\t2 added contents\t\n"
            f"/Games/Switch2/GameTwo.nup\t{nup2.stat().st_size}\t456\t0400222200000001\tSynthetic Direct Two\tPub\t1.0.0\t\t\n",
            encoding="utf-8",
        )

        # Active LayeredFS game mounted in kaihen/contents/<donor> with saves=0 + lfs-save + aoc DLC
        lfs_tid = "0100bb0000000000"
        lfs_dir = nl_dir / lfs_tid
        (lfs_dir / "game").mkdir(parents=True)
        (lfs_dir / "game" / "info.txt").write_text("title=Synthetic Layered Game\nversion=1.0.1\n", encoding="utf-8")
        (lfs_dir / "aoc" / "0001").mkdir(parents=True)
        (lfs_dir / "aoc" / "0001" / "00").write_bytes(b"D" * 2048)
        (lfs_dir / "aoc" / "0001" / ".ok").write_text("ok", encoding="utf-8")
        (lfs_dir / "lfs-save").mkdir(parents=True)
        (lfs_dir / "lfs-save" / "slot.bin").write_bytes(b"LFS_SAVE_KEEP")
        (lfs_dir / "layered-log.txt").write_text("log", encoding="utf-8")
        (cache_dir / f"{lfs_tid}.jpg").write_bytes(b"\xff\xd8\xff\xe0ICONL\xff\xd9" + b"\x00" * 32)
        donor_dir = sd / "kaihen" / "contents" / "0400cc000000e000"
        donor_dir.mkdir(parents=True)
        (donor_dir / "romfs.bin").write_bytes(b"R" * 8192)
        (sd / "nx2-flow").mkdir(parents=True)
        (sd / "nx2-flow" / ".layered").write_text(
            f"nx2-flow layered 1\nhome\tsdmc:/switch/flufinx2/{lfs_tid}/game\nfolder\t0400cc000000e000\nsaves\t0\n",
            encoding="utf-8",
        )

        # Scan SD
        icon_cache = self.root / "icon_cache"
        summary = sd_manager.scan_installed_games(str(sd), EXE, icon_cache)
        self.assertEqual(len(summary.games), 3)
        by_tid = {g.title_id: g for g in summary.games}

        g1 = by_tid["0400111100000001"]
        self.assertEqual(g1.mode, "direct")
        self.assertEqual(g1.title, "Synthetic Direct One")
        self.assertEqual(g1.dlc_count, 2)
        self.assertTrue(g1.is_lz4b)
        self.assertTrue(g1.has_save)
        self.assertEqual(g1.exclusive_cache_count, 1)
        self.assertIn(f"switch/flufinx2/content/{excl_sha}", g1.delete_paths)
        self.assertNotIn(f"switch/flufinx2/content/{shared_sha}", g1.delete_paths)

        glfs = by_tid[lfs_tid]
        self.assertEqual(glfs.mode, "layeredfs")
        self.assertEqual(glfs.active_in_donor, "0400cc000000e000")
        self.assertEqual(glfs.dlc_count, 1)
        self.assertTrue(glfs.has_save)
        self.assertEqual(glfs.blocked_reason, "")

        # Uninstall GameOne -> removes NUP, exclusive cache, log, icon; keeps save/ and shared cache!
        sd_manager.uninstall_game(str(sd), g1)
        self.assertFalse(nup1.exists())
        self.assertFalse((content_dir / excl_sha).exists())
        self.assertTrue((content_dir / shared_sha).exists())  # shared with GameTwo!
        self.assertTrue((g1_dir / "save" / "progress.sav").is_file())
        self.assertEqual((g1_dir / "save" / "progress.sav").read_bytes(), b"MY_SAVE_DATA")
        self.assertFalse((g1_dir / "log.txt").exists())
        self.assertFalse((cache_dir / "0400111100000001.jpg").exists())

        # Uninstall active LayeredFS game -> removes donor mount, .layered, game/, aoc/; keeps lfs-save/!
        sd_manager.uninstall_game(str(sd), glfs)
        self.assertFalse(donor_dir.exists())
        self.assertFalse((sd / "nx2-flow" / ".layered").exists())
        self.assertFalse((lfs_dir / "game").exists())
        self.assertFalse((lfs_dir / "aoc").exists())
        self.assertTrue((lfs_dir / "lfs-save" / "slot.bin").is_file())
        self.assertEqual((lfs_dir / "lfs-save" / "slot.bin").read_bytes(), b"LFS_SAVE_KEEP")

        # If .layered has saves=1 (donor saves swapped), uninstall MUST be blocked!
        (lfs_dir / "game").mkdir(parents=True)
        donor_dir.mkdir(parents=True)
        (sd / "nx2-flow" / ".layered").write_text(
            f"nx2-flow layered 1\nhome\tsdmc:/switch/flufinx2/{lfs_tid}/game\nfolder\t0400cc000000e000\nsaves\t1\n",
            encoding="utf-8",
        )
        summary2 = sd_manager.scan_installed_games(str(sd), EXE, icon_cache)
        glfs_blocked = [g for g in summary2.games if g.title_id == lfs_tid][0]
        self.assertEqual(glfs_blocked.blocked_reason, "donor_saves_active")
        with self.assertRaises(RuntimeError):
            sd_manager.uninstall_game(str(sd), glfs_blocked)

    # ------------------------------------------------------------------
    # Pure-Python AES-128 helpers for synthetic Switch 1 NSP/NSZ fixtures
    # ------------------------------------------------------------------
    @staticmethod
    def _aes_sbox() -> bytes:
        return bytes([
            0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
            0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
            0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
            0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
            0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
            0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
            0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
            0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
            0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
            0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
            0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
            0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
            0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
            0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
            0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
            0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16,
        ])

    @classmethod
    def _aes_expand(cls, key: bytes) -> list[bytes]:
        sbox = cls._aes_sbox()
        rcon = (0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36)
        rk = bytearray(key)
        for i in range(4, 44):
            t = bytearray(rk[(i - 1) * 4 : i * 4])
            if i % 4 == 0:
                t = bytearray([sbox[t[1]] ^ rcon[i // 4], sbox[t[2]], sbox[t[3]], sbox[t[0]]])
            prev = rk[(i - 4) * 4 : (i - 3) * 4]
            rk.extend(prev[j] ^ t[j] for j in range(4))
        return [bytes(rk[r * 16 : (r + 1) * 16]) for r in range(11)]

    @classmethod
    def _aes_enc_block(cls, rks: list[bytes], block: bytes) -> bytes:
        sbox = cls._aes_sbox()
        s = bytearray(block[i] ^ rks[0][i] for i in range(16))
        for r in range(1, 11):
            for i in range(16):
                s[i] = sbox[s[i]]
            s[1], s[5], s[9], s[13] = s[5], s[9], s[13], s[1]
            s[2], s[10], s[6], s[14] = s[10], s[2], s[14], s[6]
            s[15], s[11], s[7], s[3] = s[11], s[7], s[3], s[15]
            if r < 10:
                for c in range(4):
                    o = c * 4
                    a0, a1, a2, a3 = s[o], s[o + 1], s[o + 2], s[o + 3]
                    x = a0 ^ a1 ^ a2 ^ a3
                    xt = lambda v: ((v << 1) ^ (0x1B if (v & 0x80) else 0)) & 0xFF
                    s[o] ^= x ^ xt(a0 ^ a1)
                    s[o + 1] ^= x ^ xt(a1 ^ a2)
                    s[o + 2] ^= x ^ xt(a2 ^ a3)
                    s[o + 3] ^= x ^ xt(a3 ^ a0)
            rk = rks[r]
            for i in range(16):
                s[i] ^= rk[i]
        return bytes(s)

    @classmethod
    def _aes_xts_encrypt(cls, key32: bytes, data: bytes) -> bytes:
        rk_data = cls._aes_expand(key32[:16])
        rk_tweak = cls._aes_expand(key32[16:])
        out = bytearray(data)
        for sec in range(len(out) // 0x200):
            tweak = bytearray(b"\x00" * 8 + sec.to_bytes(8, "big"))
            tweak = bytearray(cls._aes_enc_block(rk_tweak, bytes(tweak)))
            base = sec * 0x200
            for b in range(0, 0x200, 16):
                blk = bytes(out[base + b + i] ^ tweak[i] for i in range(16))
                enc = cls._aes_enc_block(rk_data, blk)
                for i in range(16):
                    out[base + b + i] = enc[i] ^ tweak[i]
                carry = 0
                for i in range(16):
                    nxt = (tweak[i] >> 7) & 1
                    tweak[i] = ((tweak[i] << 1) | carry) & 0xFF
                    carry = nxt
                if carry:
                    tweak[0] ^= 0x87
        return bytes(out)

    @classmethod
    def _aes_ctr_crypt(cls, key16: bytes, upper_ctr_be: bytes, nca_off: int, data: bytes) -> bytes:
        rks = cls._aes_expand(key16)
        out = bytearray(data)
        blk = nca_off >> 4
        assert (nca_off & 15) == 0
        for off in range(0, len(out), 16):
            iv = upper_ctr_be + blk.to_bytes(8, "big")
            ks = cls._aes_enc_block(rks, iv)
            n = min(16, len(out) - off)
            for i in range(n):
                out[off + i] ^= ks[i]
            blk += 1
        return bytes(out)

    @staticmethod
    def _make_pfs0(entries: list[tuple[str, bytes]]) -> bytes:
        str_tab = bytearray()
        offs: list[int] = []
        for name, _ in entries:
            offs.append(len(str_tab))
            str_tab.extend(name.encode("utf-8") + b"\x00")
        while (0x10 + len(entries) * 0x18 + len(str_tab)) & 0x1F:
            str_tab.append(0)
        hdr = bytearray(0x10 + len(entries) * 0x18 + len(str_tab))
        hdr[0:4] = b"PFS0"
        struct.pack_into("<III", hdr, 4, len(entries), len(str_tab), 0)
        rel = 0
        for i, (_, data) in enumerate(entries):
            struct.pack_into("<QQII", hdr, 0x10 + i * 0x18, rel, len(data), offs[i], 0)
            rel += len(data)
        hdr[0x10 + len(entries) * 0x18 :] = str_tab
        return bytes(hdr) + b"".join(d for _, d in entries)

    @staticmethod
    def _make_flat_romfs(files: list[tuple[str, bytes]]) -> bytes:
        data_blob = bytearray()
        fmeta = bytearray()
        f_off = 0
        for idx, (name, payload) in enumerate(files):
            nb = name.encode("utf-8")
            rec_sz = (0x20 + len(nb) + 3) & ~3
            next_sib = (len(fmeta) + rec_sz) if idx + 1 < len(files) else 0xFFFFFFFF
            rec = bytearray(rec_sz)
            struct.pack_into("<IIQQII", rec, 0, 0, next_sib, f_off, len(payload), 0xFFFFFFFF, len(nb))
            rec[0x20 : 0x20 + len(nb)] = nb
            fmeta.extend(rec)
            data_blob.extend(payload)
            f_off += len(payload)
        dmeta = bytearray(0x18)
        struct.pack_into("<IIIIII", dmeta, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF, 0 if files else 0xFFFFFFFF, 0xFFFFFFFF, 0)
        dhash = struct.pack("<I", 0)
        fhash = struct.pack("<I", 0 if files else 0xFFFFFFFF)
        hdr = bytearray(0x50)
        struct.pack_into("<Q", hdr, 0x00, 0x50)
        pos = 0x50
        struct.pack_into("<QQ", hdr, 0x08, pos, len(dhash)); pos += len(dhash)
        struct.pack_into("<QQ", hdr, 0x18, pos, len(dmeta)); pos += len(dmeta)
        struct.pack_into("<QQ", hdr, 0x28, pos, len(fhash)); pos += len(fhash)
        struct.pack_into("<QQ", hdr, 0x38, pos, len(fmeta)); pos += len(fmeta)
        data_off = (pos + 0x1F) & ~0x1F
        struct.pack_into("<Q", hdr, 0x48, data_off)
        out = bytearray(hdr + dhash + dmeta + fhash + fmeta)
        out.extend(b"\x00" * (data_off - len(out)))
        out.extend(data_blob)
        return bytes(out)

    @classmethod
    def _build_synthetic_sw1_nca(
        cls,
        header_key: bytes,
        kak_app0: bytes,
        body_key: bytes,
        title_id: int,
        ctype: int,
        exefs_pfs0: bytes | None = None,
        romfs_img: bytes | None = None,
    ) -> tuple[bytes, list[tuple[int, int, bytes]]]:
        """Returns (encrypted_nca_bytes, list of (offset, size, upper_ctr_be) for encrypted sections)."""
        hdr = bytearray(0x4000)
        hdr[0x200:0x204] = b"NCA3"
        hdr[0x205] = ctype
        hdr[0x206] = 1
        struct.pack_into("<Q", hdr, 0x210, title_id)
        # Encrypted key area slot 2 at +0x320 = AES-ECB-encrypt(kak_app0, body_key)
        hdr[0x320:0x330] = cls._aes_enc_block(cls._aes_expand(kak_app0), body_key)

        body = bytearray()
        enc_sections: list[tuple[int, int, bytes]] = []
        sec_idx = 0
        cur_off = 0x4000

        if exefs_pfs0 is not None:
            padded = exefs_pfs0 + b"\x00" * (((len(exefs_pfs0) + 0x1FF) & ~0x1FF) - len(exefs_pfs0))
            mstart = cur_off // 0x200
            mend = (cur_off + len(padded)) // 0x200
            struct.pack_into("<II", hdr, 0x240 + sec_idx * 0x10, mstart, mend)
            fsh = 0x400 + sec_idx * 0x200
            hdr[fsh + 0] = 2
            hdr[fsh + 2] = 1  # PFS0/ExeFS
            hdr[fsh + 3] = 2  # PFS0 hash type
            hdr[fsh + 4] = 3  # AES-CTR
            struct.pack_into("<QQ", hdr, fsh + 0x40, 0, len(exefs_pfs0))
            ctr_le = bytes([1, 2, 3, 4, 5, 6, 7, 8])
            hdr[fsh + 0x140 : fsh + 0x148] = ctr_le
            ctr_be = ctr_le[::-1]
            body.extend(cls._aes_ctr_crypt(body_key, ctr_be, cur_off, padded))
            enc_sections.append((cur_off, len(padded), ctr_be))
            cur_off += len(padded)
            sec_idx += 1

        if romfs_img is not None:
            padded = romfs_img + b"\x00" * (((len(romfs_img) + 0x1FF) & ~0x1FF) - len(romfs_img))
            mstart = cur_off // 0x200
            mend = (cur_off + len(padded)) // 0x200
            struct.pack_into("<II", hdr, 0x240 + sec_idx * 0x10, mstart, mend)
            fsh = 0x400 + sec_idx * 0x200
            hdr[fsh + 0] = 2
            hdr[fsh + 2] = 0  # RomFS
            hdr[fsh + 3] = 3  # IVFC
            hdr[fsh + 4] = 3  # AES-CTR
            hdr[fsh + 0x08 : fsh + 0x0C] = b"IVFC"
            struct.pack_into("<QQ", hdr, fsh + 0x90, 0, len(romfs_img))
            ctr_le = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88])
            hdr[fsh + 0x140 : fsh + 0x148] = ctr_le
            ctr_be = ctr_le[::-1]
            body.extend(cls._aes_ctr_crypt(body_key, ctr_be, cur_off, padded))
            enc_sections.append((cur_off, len(padded), ctr_be))
            cur_off += len(padded)
            sec_idx += 1

        enc_hdr = cls._aes_xts_encrypt(header_key, bytes(hdr[:0xC00])) + bytes(hdr[0xC00:])
        return enc_hdr + bytes(body), enc_sections

    @classmethod
    def _build_synthetic_control_nca(
        cls, header_key: bytes, kak_app0: bytes, body_key: bytes, title_id: int, title: str, version: str
    ) -> bytes:
        nacp = bytearray(0x4000)
        tb = title.encode("utf-8")
        nacp[0 : len(tb)] = tb
        pb = b"FluFiTestPub"
        nacp[0x200 : 0x200 + len(pb)] = pb
        vb = version.encode("utf-8")
        nacp[0x3060 : 0x3060 + len(vb)] = vb
        icon = b"\xff\xd8\xff\xe0" + b"SYNTH_SW1_ICON" + b"\x00" * 80 + b"\xff\xd9"
        romfs = cls._make_flat_romfs([("control.nacp", bytes(nacp)), ("icon_AmericanEnglish.dat", icon)])
        nca, _ = cls._build_synthetic_sw1_nca(header_key, kak_app0, body_key, title_id, 2, romfs_img=romfs)
        return nca

    def test_09_sw1_direct_64bit_32bit_and_sd_manager(self) -> None:
        header_key = bytes(range(1, 33))
        kak_app0 = bytes(range(0x10, 0x20))
        body_key = bytes(range(0x40, 0x50))
        keys_path = self.root / "prod.keys"
        keys_path.write_text(
            f"header_key = {header_key.hex()}\n"
            f"key_area_key_application_00 = {kak_app0.hex()}\n",
            encoding="utf-8",
        )

        # Build 64-bit base SW1 NSP, 32-bit base SW1 NSP, Update NSP, and DLC NSP
        tid64 = 0x0100ABCD00001000
        nso, _ = make_nso()
        exefs64 = self._make_pfs0([("main", nso), ("main.npdm", make_npdm(is_64bit=True, aspace=3))])
        romfs64 = self._make_flat_romfs([("hello.txt", b"SW1_DIRECT_PAYLOAD" * 600)])
        prog64, _ = self._build_synthetic_sw1_nca(header_key, kak_app0, body_key, tid64, 0, exefs64, romfs64)
        ctrl64 = self._build_synthetic_control_nca(header_key, kak_app0, body_key, tid64, "Synthetic SW1 Hero", "1.0.0")
        nsp64 = self.root / "Synthetic_SW1_Hero.nsp"
        nsp64.write_bytes(self._make_pfs0([("prog64.nca", prog64), ("ctrl64.nca", ctrl64)]))

        tid32 = 0x0100ABCD00002000
        exefs32 = self._make_pfs0([("main", nso), ("main.npdm", make_npdm(is_64bit=False, aspace=1))])
        prog32, _ = self._build_synthetic_sw1_nca(header_key, kak_app0, body_key, tid32, 0, exefs32, romfs64)
        ctrl32 = self._build_synthetic_control_nca(header_key, kak_app0, body_key, tid32, "Synthetic SW1 32bit", "1.0.0")
        nsp32 = self.root / "Synthetic_SW1_32bit.nsp"
        nsp32.write_bytes(self._make_pfs0([("prog32.nca", prog32), ("ctrl32.nca", ctrl32)]))

        upd_tid = tid64 | 0x800
        ctrl_upd = self._build_synthetic_control_nca(header_key, kak_app0, body_key, upd_tid, "Synthetic SW1 Hero", "1.2.0")
        nsp_upd = self.root / "Synthetic_SW1_Hero_v1.2.0.nsp"
        nsp_upd.write_bytes(self._make_pfs0([("ctrl_upd.nca", ctrl_upd)]))

        dlc_tid = (tid64 + 0x1000) | 0x001
        dlc_romfs = self._make_flat_romfs([("dlc.bin", b"DLC_CONTENT" * 100)])
        dlc_nca, _ = self._build_synthetic_sw1_nca(header_key, kak_app0, body_key, dlc_tid, 4, romfs_img=dlc_romfs)
        nsp_dlc = self.root / "Synthetic_SW1_Hero_DLC1.nsp"
        nsp_dlc.write_bytes(self._make_pfs0([("dlc1.nca", dlc_nca)]))

        # 1) Inspect 64-bit -> auto recommends Direct SW1
        ev64 = run_prep("inspect", str(nsp64), "--keys", str(keys_path))
        self.assertEqual(ev64["format"], "nsp")
        self.assertEqual(ev64["recommended_mode"], "direct")
        self.assertEqual(ev64["reason"], "sw1_direct")
        self.assertTrue(ev64["npdm"]["valid"])
        self.assertTrue(ev64["npdm"]["is_64bit"])

        # 2) Inspect 32-bit -> auto recommends LayeredFS and direct install is refused
        ev32 = run_prep("inspect", str(nsp32), "--keys", str(keys_path))
        self.assertEqual(ev32["recommended_mode"], "layeredfs")
        self.assertEqual(ev32["reason"], "npdm_32bit")
        self.assertFalse(ev32["npdm"]["is_64bit"])

        sd = self.root / "sd_sw1_direct"
        (sd / "switch" / "flufinx2").mkdir(parents=True)
        (sd / "switch" / "flufinx2" / "menu.cfg").write_text("games=/Games/Switch2\n", encoding="utf-8")
        (sd / "switch" / "prod.keys").write_text(keys_path.read_text(encoding="utf-8"), encoding="utf-8")

        proc_bad = subprocess.run(
            [str(EXE), "install", str(nsp32), "--sd", str(sd), "--mode", "direct", "--keys", str(keys_path)],
            capture_output=True, text=True, encoding="utf-8",
        )
        self.assertNotEqual(proc_bad.returncode, 0)
        self.assertIn("32-bit", json.loads(proc_bad.stdout.strip().splitlines()[-1])["message"])

        # Pre-seed an existing save and per-game mode=docked setting to verify both are preserved!
        tid_hex = f"{tid64:016x}"
        tid_dir = sd / "switch" / "flufinx2" / tid_hex
        (tid_dir / "save").mkdir(parents=True)
        (tid_dir / "save" / "slot.bin").write_bytes(b"KEEP_SW1_DIRECT_SAVE")
        (tid_dir / "game.cfg").write_text("mode=docked\n", encoding="utf-8")

        # 3) Install 64-bit SW1 + update + DLC in Auto mode with small FAT32 part size (tests splitting too!)
        done = run_prep(
            "install", str(nsp64),
            "--sd", str(sd),
            "--mode", "auto",
            "--fs", "fat32",
            "--part-size", "16384",
            "--keys", str(keys_path),
            "--update", str(nsp_upd),
            "--dlc", str(nsp_dlc),
        )
        self.assertEqual(done["type"], "done")
        self.assertEqual(done["mode"], "direct")
        self.assertTrue(done["sw1_direct"])
        self.assertTrue(done["split_fat32"])
        self.assertEqual(done["dlcs_installed"], 1)

        game_folder = sd / "Games" / "Switch2" / "Synthetic SW1 Hero"
        self.assertTrue(game_folder.is_dir())
        base_out = game_folder / "Synthetic_SW1_Hero.nsp"
        self.assertTrue(base_out.is_dir())  # split into 00, 01...
        self.assertTrue((base_out / "00").is_file() and (base_out / "01").is_file())
        self.assertTrue((game_folder / "Synthetic_SW1_Hero_v1.2.0.nsp").exists())
        self.assertTrue((game_folder / "Synthetic_SW1_Hero_DLC1.nsp").exists())

        # game.cfg preserved mode=docked and added sw1_mode=direct
        gcfg = (tid_dir / "game.cfg").read_text(encoding="utf-8")
        self.assertIn("mode=docked", gcfg)
        self.assertIn("sw1_mode=direct", gcfg)
        self.assertTrue((sd / "switch" / "flufinx2" / "cache" / f"{tid_hex}.jpg").is_file())

        # 4) sd_manager discovers the subfolder SW1 Direct game + groups update & DLC, and uninstall preserves save!
        sys.path.insert(0, str(ROOT / "tools" / "pc_tool"))
        import sd_manager

        summary = sd_manager.scan_installed_games(str(sd), EXE, self.root / "ic_sw1")
        self.assertEqual(len(summary.games), 1, summary.games)
        g = summary.games[0]
        self.assertEqual(g.mode, "direct")
        self.assertEqual(g.platform, "sw1")
        self.assertEqual(g.title_id, tid_hex)
        self.assertEqual(g.dlc_count, 1)
        self.assertEqual(g.version, "1.2.0")
        self.assertTrue(g.has_save)
        self.assertEqual(g.game_folder_rel, "Games/Switch2/Synthetic SW1 Hero")

        sd_manager.uninstall_game(str(sd), g)
        self.assertFalse(game_folder.exists())
        self.assertTrue((tid_dir / "save" / "slot.bin").is_file())
        self.assertEqual((tid_dir / "save" / "slot.bin").read_bytes(), b"KEEP_SW1_DIRECT_SAVE")

    def test_10_sw1_direct_nsz_decompress_and_roundtrip(self) -> None:
        header_key = bytes(range(1, 33))
        kak_app0 = bytes(range(0x10, 0x20))
        body_key = bytes(range(0x60, 0x70))
        keys_path = self.root / "prod_nsz.keys"
        keys_path.write_text(
            f"header_key = {header_key.hex()}\n"
            f"key_area_key_application_00 = {kak_app0.hex()}\n",
            encoding="utf-8",
        )

        tid = 0x0100CAFE00001000
        nso, _ = make_nso()
        exefs_raw = self._make_pfs0([("main", nso), ("main.npdm", make_npdm(is_64bit=True, aspace=3))])
        exefs_pad = exefs_raw + b"\x00" * (((len(exefs_raw) + 0x1FF) & ~0x1FF) - len(exefs_raw))
        romfs_raw = self._make_flat_romfs([("verify.txt", b"NSZ_ROUNDTRIP_OK_1234567890" * 500)])
        romfs_pad = romfs_raw + b"\x00" * (((len(romfs_raw) + 0x1FF) & ~0x1FF) - len(romfs_raw))

        # Build the reference encrypted NCA first, then wrap it as a standard NCZ (NCZSECTN + NCZBLOCK + zstd_raw)
        ref_nca, enc_secs = self._build_synthetic_sw1_nca(header_key, kak_app0, body_key, tid, 0, exefs_raw, romfs_raw)
        plain_body = exefs_pad + romfs_pad
        assert len(ref_nca) == 0x4000 + len(plain_body)

        ncz_sectn = bytearray(b"NCZSECTN" + struct.pack("<Q", len(enc_secs)))
        for off, sz, ctr_be in enc_secs:
            ncz_sectn.extend(struct.pack("<QQQQ", off, sz, 3, 0))
            ncz_sectn.extend(body_key)
            ncz_sectn.extend(ctr_be + b"\x00" * 8)

        # Split plaintext into 16 KiB NCZBLOCK chunks compressed with zstd_raw
        block_exp = 14  # 16384 B
        block_sz = 1 << block_exp
        comp_blocks: list[bytes] = []
        for pos in range(0, len(plain_body), block_sz):
            comp_blocks.append(zstd_raw(plain_body[pos : pos + block_sz]))
        ncz_block = bytearray(b"NCZBLOCK")
        ncz_block.extend(bytes([2, 1, 0, block_exp]))
        ncz_block.extend(struct.pack("<IQ", len(comp_blocks), len(plain_body)))
        for cb in comp_blocks:
            ncz_block.extend(struct.pack("<I", len(cb)))

        ncz_bytes = ref_nca[:0x4000] + bytes(ncz_sectn) + bytes(ncz_block) + b"".join(comp_blocks)
        ctrl_nca = self._build_synthetic_control_nca(header_key, kak_app0, body_key, tid, "Synthetic NSZ Title", "2.0.0")
        nsz_path = self.root / "Synthetic_NSZ_Title.nsz"
        nsz_bytes = self._make_pfs0([("prog.ncz", ncz_bytes), ("ctrl.nca", ctrl_nca)])
        nsz_path.write_bytes(nsz_bytes)
        orig_sha = hashlib.sha256(nsz_bytes).hexdigest()

        # 1) Inspect NSZ -> auto recommends Direct SW1 with sw1_direct_nsz reason
        ev = run_prep("inspect", str(nsz_path), "--keys", str(keys_path))
        self.assertEqual(ev["format"], "nsz")
        self.assertEqual(ev["recommended_mode"], "direct")
        self.assertEqual(ev["reason"], "sw1_direct_nsz")
        self.assertTrue(ev["npdm"]["valid"] and ev["npdm"]["is_64bit"])

        # 2) Install NSZ in Auto mode (FAT32 split) -> original NSZ preserved, output NSP split & bit-exact!
        sd = self.root / "sd_nsz"
        (sd / "switch" / "flufinx2").mkdir(parents=True)
        (sd / "switch" / "flufinx2" / "menu.cfg").write_text("games=/Games/Switch2\n", encoding="utf-8")
        done = run_prep(
            "install", str(nsz_path),
            "--sd", str(sd),
            "--mode", "auto",
            "--fs", "fat32",
            "--part-size", "16384",
            "--keys", str(keys_path),
        )
        self.assertEqual(done["mode"], "direct")
        self.assertEqual(done["decompressed_nsz"], 1)
        self.assertTrue(done["split_fat32"])
        # Original NSZ is 100% untouched!
        self.assertEqual(hashlib.sha256(nsz_path.read_bytes()).hexdigest(), orig_sha)

        out_nsp = pathlib.Path(done["output_path"])
        self.assertEqual(out_nsp.name, "Synthetic_NSZ_Title.nsp")
        self.assertTrue(out_nsp.is_dir())  # split parts 00, 01...

        # 3) Roundtrip inspect + full LayeredFS decryption on the generated split .nsp!
        ev_r = run_prep("inspect", str(out_nsp), "--keys", str(keys_path))
        self.assertEqual(ev_r["format"], "nsp")
        self.assertEqual(ev_r["title_id"], f"{tid:016x}")
        self.assertEqual(ev_r["title"], "Synthetic NSZ Title")
        self.assertTrue(ev_r["npdm"]["is_64bit"])

        sd_verify = self.root / "sd_nsz_roundtrip_verify"
        run_prep(
            "install", str(out_nsp),
            "--sd", str(sd_verify),
            "--mode", "layeredfs",
            "--fs", "exfat",
            "--keys", str(keys_path),
        )
        gdir = sd_verify / "switch" / "flufinx2" / f"{tid:016x}" / "game"
        self.assertEqual((gdir / "exefs" / "main").read_bytes(), nso)
        self.assertIn(b"NSZ_ROUNDTRIP_OK_1234567890", (gdir / "romfs.bin").read_bytes())


if __name__ == "__main__":
    unittest.main()
