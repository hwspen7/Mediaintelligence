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
    command = [str(v) for v in args]
    p = subprocess.run(command, capture_output=True, timeout=180)
    context = f"{command[1]} / {command[-1]}"
    detail = (f"{context}: exit={p.returncode}; "
              f"stderr={p.stderr[-4000:]!r}; stdout={p.stdout[-1000:]!r}")
    if not good:
        require(p.returncode != 0 and not p.stdout.strip(), "Invalid input published evidence: " + detail)
        return None
    require(p.returncode == 0, "Command failed: " + detail)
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
        print("Initializing isolated workspace", flush=True)
        run(cli, "workspace-init", workspace)
        prefix = [cli, "image-quality-appcontainer", workspace, worker, worker.stat().st_size, sha(worker)]
        rgb = Image.new("RGB", (32, 32), (120, 120, 120))
        for suffix in ("jp2", "ppm", "tga", "ico"):
            rgb.save(root / ("fixture." + suffix))
        j2k = root / "fixture.j2k"
        rgb.save(j2k, format="JPEG2000", no_jp2=True)
        require(j2k.read_bytes().startswith(b"\xff\x4f\xff\x51"), "Raw JPEG 2000 codestream missing")
        # Exercise all three ASCII Netpbm magic values independently of Pillow.
        (root / "fixture-ascii.pbm").write_bytes(b"P1\n32 32\n" + b"0 " * 1024 + b"\n")
        (root / "fixture-ascii.pgm").write_bytes(b"P2\n32 32\n65535\n" + b"32769 " * 1024 + b"\n")
        (root / "fixture-ascii.ppm").write_bytes(b"P3\n32 32\n255\n" + b"120 120 120 " * 1024 + b"\n")
        tga = root / "fixture.tga"
        require(tga.read_bytes().endswith(b"TRUEVISION-XFILE.\x00"), "TGA fixture footer absent")
        ico = root / "fixture.ico"
        rgb.save(ico, sizes=[(32, 32)])
        require(ico.read_bytes()[22:30] == b"\x89PNG\r\n\x1a\n", "PNG-backed ICO fixture missing")
        dib = root / "fixture-dib.ico"
        rgb.save(dib, sizes=[(32, 32)], bitmap_format="bmp")
        require(dib.read_bytes()[22:26] == struct.pack("<I", 40), "DIB-backed ICO fixture missing")
        gray = root / "fixture.pgm"
        gray.write_bytes(b"P5\n32 32\n65535\n" + struct.pack(">H", 32769) * 1024)
        pam = root / "fixture.pam"
        pam.write_bytes(b"P7\nWIDTH 32\nHEIGHT 32\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n" +
                        bytes((120, 120, 120, 128)) * 1024)
        pbm = root / "fixture.pbm"
        pbm.write_bytes(b"P4\n32 32\n" + bytes(128))
        fixtures = sorted(root.glob("fixture*.*"))
        require(len(fixtures) == 12, "Extended still fixture coverage mismatch")
        for path in fixtures:
            print(f"Testing {path.name}", flush=True)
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
            if path == gray or path.name == "fixture-ascii.pgm":
                require(abs(page["statistics"][0]["mean"] - 32769) <= 2, "16-bit gray precision loss")
            if path == pam:
                require(abs(report["alpha_evidence"]["mean"] - 128 / 255) <= 1e-4, "PAM alpha loss")
            require(sha(path) == original, f"{path.name}: source mutated")
            print(f"PASS {path.name}", flush=True)
        bad = root / "invalid.ppm"
        bad.write_bytes(b"P6\n32 32\n255\n" + b"\x00" * 3)
        print(f"Testing rejection: {bad.name}", flush=True)
        run(*prefix, bad, good=False)
        # Recognized-but-unsupported multi-entry ICO must not publish partial evidence.
        multi = root / "multi.ico"
        rgb.save(multi, sizes=[(16, 16), (32, 32)])
        require(multi.read_bytes()[4:6] == b"\x02\x00", "Multi-entry ICO fixture missing")
        print(f"Testing rejection: {multi.name}", flush=True)
        run(*prefix, multi, good=False)
        # An unrelated format must not enter an extended decoder through auto-probing.
        wrong = root / "wrong.jp2"
        rgb.save(wrong, format="PNG")
        print(f"Testing rejection: {wrong.name}", flush=True)
        run(*prefix, wrong, good=False)
    print("Extended still projection: PASS")


if __name__ == "__main__":
    main()
