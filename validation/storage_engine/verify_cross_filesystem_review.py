"""Validate stateless media discovery and read-only exFAT staging on a real volume.
Never formats a disk or modifies existing files; fixtures are owned by this run.
"""
import argparse
import ctypes
import hashlib
import json
import os
import struct
import subprocess
import tempfile
import wave
from pathlib import Path


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def filesystem(path):
    root = Path(path).resolve(strict=True).anchor
    name = ctypes.create_unicode_buffer(32)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    call = kernel.GetVolumeInformationW
    call.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32,
                     ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                     ctypes.c_wchar_p, ctypes.c_uint32]
    call.restype = ctypes.c_int
    if not call(root, None, 0, None, None, None, name, len(name)):
        raise ctypes.WinError(ctypes.get_last_error())
    return name.value


def run(cli, *args, good=True):
    command = [str(cli), *map(str, args)]
    result = subprocess.run(command, capture_output=True, timeout=180)
    if good:
        require(result.returncode == 0,
                f"{args[0]} failed: {result.returncode}: {result.stderr[-4000:]!r}")
    else:
        require(result.returncode != 0, f"{args[0]} unexpectedly succeeded")
    return result.stdout


def bmp(path):
    width, height = 32, 24
    raster = bytes((30, 90, 180)) * width * height
    path.write_bytes(struct.pack("<2sIHHI", b"BM", 54 + len(raster), 0, 0, 54)
                     + struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0,
                                   len(raster), 0, 0, 0, 0) + raster)


def fixtures(folder):
    bmp(folder / "Photo.BMP")
    with wave.open(str(folder / "Audio.WAV"), "wb") as audio:
        audio.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
        audio.writeframes(struct.pack("<h", 1000) * 16000)
    (folder / "unrelated.txt").write_text("not media", encoding="utf-8")
    return {p.name: digest(p) for p in folder.iterdir() if p.is_file()}


def check_inventory(cli, folder, expected):
    rows = [json.loads(line) for line in run(cli, "review-inventory-jsonl", folder).splitlines()]
    footer = rows.pop()
    require(footer["kind"] == "footer" and footer["complete"] and footer["files"] == 2,
            "Incomplete review inventory")
    require(all(r["review_only"] and r["mutation_authorized"] is False for r in [*rows, footer]),
            "Review inventory crossed authorization boundary")
    require(all("identity" not in row for row in rows), "Reusable identity leaked")
    require({r["path"]: r["sha256"] for r in rows} ==
            {k: v for k, v in expected.items() if k != "unrelated.txt"}, "Inventory content mismatch")
    require({r["media"] for r in rows} == {"image", "audio"}, "Format classification mismatch")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("cli", "worker", "workspace-parent", "output"):
        p.add_argument("--" + key, type=Path, required=True)
    p.add_argument("--exfat-root", type=Path)
    a = p.parse_args()
    require(os.name == "nt", "Windows qualification required")
    require(not a.output.exists(), "Evidence already exists")
    cli, worker = a.cli.resolve(strict=True), a.worker.resolve(strict=True)
    parent = a.workspace_parent.resolve(strict=True)
    require(filesystem(parent).upper() == "NTFS", "Private staging workspace must be NTFS")
    result = {"ntfs": False, "exfat": False, "mutation_authorized": False}
    with tempfile.TemporaryDirectory(prefix="media-storage-", dir=parent) as tmp:
        root = Path(tmp)
        workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        local = root / "local"
        local.mkdir()
        expected = fixtures(local)
        check_inventory(cli, local, expected)
        prefix = (workspace, worker, worker.stat().st_size, digest(worker))
        baseline = json.loads(run(cli, "image-quality-appcontainer", *prefix, local / "Photo.BMP"))
        require(baseline["complete"] and baseline["source_sha256"] == expected["Photo.BMP"],
                "NTFS source evidence")
        result["ntfs"] = True
        if a.exfat_root:
            volume = a.exfat_root.resolve(strict=True)
            require(filesystem(volume).lower() == "exfat", "Explicit test root is not exFAT")
            with tempfile.TemporaryDirectory(prefix="media-exfat-", dir=volume) as remote_tmp:
                remote = Path(remote_tmp)
                remote_expected = fixtures(remote)
                check_inventory(cli, remote, remote_expected)
                require(remote_expected == expected, "Cross-volume fixture mismatch")
                failed = run(cli, "inventory-jsonl", remote, good=False)
                require(not any(json.loads(line).get("complete") for line in failed.splitlines()),
                        "Stable identity inventory published a completed exFAT result")
                observation = json.loads(run(cli, "image-quality-appcontainer", *prefix, remote / "Photo.BMP"))
                require(observation["complete"] and observation["source_sha256"] == expected["Photo.BMP"]
                        and observation["mutation_authorized"] is False and observation["quality"] == baseline["quality"],
                        "exFAT snapshot differs from NTFS quality")
                compare = json.loads(run(cli, "image-reference-quality-appcontainer", *prefix,
                                         local / "Photo.BMP", remote / "Photo.BMP"))
                require(compare["identical_luma"], "Cross-filesystem image comparison mismatch")
                for name, sha in remote_expected.items():
                    require(digest(remote / name) == sha, "Source content changed")
                require(not list(workspace.rglob("media-snapshot-*")), "Snapshot directory leaked")
                result["exfat"] = True
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print("NTFS STORAGE QUALIFICATION: PASS")
    print("EXFAT STORAGE QUALIFICATION: " + ("PASS" if result["exfat"] else "NOT RUN (no real exFAT root)"))


if __name__ == "__main__":
    main()
