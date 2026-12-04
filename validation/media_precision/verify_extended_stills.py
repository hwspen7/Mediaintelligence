"""Independent encoded fixtures for the bounded RGBA16 projection route."""
import argparse
import hashlib
import json
import struct
import subprocess
import tempfile
from pathlib import Path
from PIL import Image, features


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args, good=True):
    p = subprocess.run([str(v) for v in args], capture_output=True, timeout=180)
    if not good:
        require(p.returncode != 0 and not p.stdout.strip(), "Invalid input published evidence")
        return None
    require(p.returncode == 0, f"Command failed: {p.stderr[-2000:]!r}")
    return p.stdout


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--worker", type=Path, required=True)
    a = parser.parse_args()
    cli, worker = a.cli.resolve(strict=True), a.worker.resolve(strict=True)
    require(features.check("jpg_2000"), "Independent JPEG 2000 fixture encoder unavailable")
    with tempfile.TemporaryDirectory(prefix="extended-still-") as temporary:
        root = Path(temporary)
        workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        prefix = [cli, "image-quality-appcontainer", workspace, worker, worker.stat().st_size, sha(worker)]
        rgb = Image.new("RGB", (32, 32), (120, 120, 120))
        for suffix in ("jp2", "ppm", "tga", "ico"):
            rgb.save(root / ("fixture." + suffix))
        tga = root / "fixture.tga"
        require(tga.read_bytes().endswith(b"TRUEVISION-XFILE.\x00"), "TGA fixture footer absent")
        ico = root / "fixture.ico"
        rgb.save(ico, sizes=[(32, 32)])
        gray = root / "fixture.pgm"
        gray.write_bytes(b"P5\n32 32\n65535\n" + struct.pack(">H", 32769) * 1024)
        pam = root / "fixture.pam"
        pam.write_bytes(b"P7\nWIDTH 32\nHEIGHT 32\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n" +
                        bytes((120, 120, 120, 128)) * 1024)
        pbm = root / "fixture.pbm"
        pbm.write_bytes(b"P4\n32 32\n" + bytes(128))
        fixtures = sorted(root.glob("fixture.*"))
        for path in fixtures:
            original = sha(path)
            report = json.loads(run(*prefix, path))
            require(report["complete"] is True and report["source_sha256"] == original and
                    report["review_only"] is True and report["mutation_authorized"] is False,
                    f"{path.suffix}: report provenance")
            require(report["sample_domain"] == "extended_decoded_rgba16_unmanaged_review" and
                    report["color_managed"] is False, f"{path.suffix}: projection domain")
            native = report["native_precision"]
            require(native["complete"] is True and native["sample_domain"] == "extended_decoded_rgba16_projection",
                    f"{path.suffix}: evidence domain")
            page, = native["pages"]
            require(page["bits"] == 16 and page["channels"] == 4 and page["pixels"] == 1024,
                    f"{path.suffix}: coverage")
            require(all(c["finite"] == 1024 for c in page["statistics"]), "Incomplete channel statistics")
            if path == gray:
                require(abs(page["statistics"][0]["mean"] - 32769) <= 2, "16-bit gray precision loss")
            if path == pam:
                require(abs(report["alpha_evidence"]["mean"] - 128 / 255) <= 1e-4, "PAM alpha loss")
            require(sha(path) == original, "Source mutated")
        bad = root / "invalid.ppm"
        bad.write_bytes(b"P6\n32 32\n255\n" + b"\x00" * 3)
        run(*prefix, bad, good=False)
    print("Extended still projection: PASS")


if __name__ == "__main__":
    main()
