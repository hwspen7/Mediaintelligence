"""Exercise actual Qt helper processes against the same professional engine.
The fixture directory and all workspace data are disposable.
"""
import argparse
import hashlib
import json
import os
import struct
import subprocess
import tempfile
from pathlib import Path
from PIL import Image, ImageCms


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args, env):
    result = subprocess.run(list(map(str, args)), capture_output=True, env=env, timeout=240)
    require(result.returncode == 0, f"{args[1]} failed: {result.returncode}: {result.stderr[-4000:]!r}")
    return json.loads(result.stdout)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("desktop", "cli", "worker", "workspace-parent", "output"):
        p.add_argument("--" + key, type=Path, required=True)
    a = p.parse_args()
    require(not a.output.exists(), "Evidence already exists")
    desktop, cli, worker = [x.resolve(strict=True) for x in (a.desktop, a.cli, a.worker)]
    require(desktop.parent == cli.parent == worker.parent, "Desktop and workers must be from the same build")
    cases = []
    with tempfile.TemporaryDirectory(prefix="media-qt-engine-", dir=a.workspace_parent.resolve(strict=True)) as temp:
        root = Path(temp)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", MEDIA_DESKTOP_PREVIEW_PARENT=str(root))
        workspace = root / "direct-workspace"
        init = subprocess.run([str(cli), "workspace-init", str(workspace)], capture_output=True, env=env, timeout=30)
        require(init.returncode == 0, f"Workspace init: {init.stderr!r}")
        profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        png = root / "alpha.PNG"
        Image.new("RGBA", (32, 24), (0, 0, 0, 128)).save(png, icc_profile=profile)
        pgm = root / "precision.PGM"
        pgm.write_bytes(b"P5\n32 24\n65535\n" + struct.pack(">H", 32769) * (32 * 24))
        bmp = root / "fixture.bmp"
        Image.new("RGB", (32, 24), (30, 90, 180)).save(bmp)
        dib = root / "fixture.DIB"
        dib.write_bytes(bmp.read_bytes()[14:])
        tif = root / "pages.TIFF"
        first = Image.new("RGB", (32, 24), (64, 64, 64))
        second = Image.new("RGB", (32, 24), (160, 160, 160))
        first.info["icc_profile"] = profile
        second.info["icc_profile"] = profile
        first.save(tif, save_all=True, append_images=[second], icc_profile=profile, compression="raw")
        for source in (png, pgm, dib, tif):
            digest = sha(source)
            prefix = (workspace, worker, worker.stat().st_size, sha(worker), source)
            direct = run(cli, "image-quality-appcontainer", *prefix, env=env)
            actual = run(desktop, "--library-analysis", source, "image", desktop.parent, env=env)
            require(direct["complete"] and actual["complete"] and actual["review_only"]
                    and actual["mutation_authorized"] is False and actual["source_sha256"] == digest,
                    f"Invalid desktop evidence: {source.name}")
            for key in ("sample_domain", "quality_scope", "quality_precision", "quality",
                        "native_precision", "alpha_evidence", "color_managed", "frames"):
                require(actual.get(key) == direct.get(key), f"Desktop/engine mismatch: {source.name}: {key}")
            if source == png:
                expected = 1.055 * (1 - 128 / 255) ** (1 / 2.4) - .055
                require(actual["color_managed"] and abs(actual["quality"]["mean_luma"] - expected) < .005,
                        "Desktop ICC numerical oracle")
                preview = run(desktop, "--library-thumbnail", source, "image", desktop.parent, env=env)
                require(preview["source_sha256"] == digest and preview["sample_domain"] == actual["sample_domain"],
                        "Desktop thumbnail bypassed native color transport")
                rgb = bytes.fromhex(preview["rgb_hex"])
                require(len(rgb) == 32 * 24 * 3 and all(abs(v - round(expected * 255)) <= 1 for v in rgb),
                        "Desktop ICC thumbnail numerical oracle")
            elif source == pgm:
                stats = actual["native_precision"]["pages"][0]["statistics"][0]
                require(actual["native_precision"]["complete"] and abs(stats["mean"] - 32769) <= 2,
                        "Desktop native precision oracle")
            elif source == tif:
                require(len(actual["frames"]) == 2 and all(f["color_domain"] == 2 for f in actual["frames"]),
                        "Desktop per-page color evidence")
            require(sha(source) == digest, "Desktop modified a source fixture")
            cases.append({"file": source.name, "source_sha256": digest, "passed": True})
            print(f"PASS {source.name}", flush=True)
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps({"passed": True, "desktop_sha256": sha(desktop),
                                    "cli_sha256": sha(cli), "worker_sha256": sha(worker),
                                    "cases": cases}, indent=2) + "\n", encoding="utf-8")
    print("QT ENGINE INTEGRATION: PASS")


if __name__ == "__main__":
    main()
