"""Independent native TIFF/BigTIFF file qualification.

The large case writes real, non-sparse, uncompressed Float64 TIFF pixels.
It is a deterministic encoded fixture, not a camera-origin photograph.
"""
import argparse
import hashlib
import json
import math
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path


def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        while data := stream.read(1024 * 1024):
            h.update(data)
    return h.hexdigest()


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def run(*command, success=True):
    p = subprocess.run(list(map(str, command)), capture_output=True, timeout=900)
    if success:
        require(p.returncode == 0, f"Native TIFF failed: {p.stderr[-3000:]!r}")
    else:
        require(p.returncode != 0 and not p.stdout, "Invalid TIFF emitted evidence")
    return p.stdout


def write_bigtiff(path, w, h, first, step):
    count = 10
    offset = 16 + 8 + count * 20 + 8
    size = w * h * 8
    tags = [(256, 4, w), (257, 4, h), (258, 3, 64), (259, 3, 1),
            (262, 3, 1), (273, 16, offset), (277, 3, 1), (278, 4, h),
            (279, 16, size), (339, 3, 3)]
    header = b"II" + struct.pack("<HHHQ", 43, 8, 0, 16) + struct.pack("<Q", count)
    for tag, kind, value in tags:
        fmt = {3: "H", 4: "I", 16: "Q"}[kind]
        header += struct.pack("<HHQ", tag, kind, 1) + struct.pack("<" + fmt, value).ljust(8, b"\0")
    header += struct.pack("<Q", 0)
    require(len(header) == offset, "Independent BigTIFF header size")
    even = struct.pack("<dd", first, first + step) * (w // 2)
    odd = struct.pack("<dd", first + 2 * step, first + 3 * step) * (w // 2)
    with path.open("xb") as out:
        out.write(header)
        for _ in range(h // 2):
            out.write(even)
            out.write(odd)
    require(path.stat().st_size == offset + size, "Actual encoded fixture size")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "worker", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--large", action="store_true")
    a = p.parse_args()
    require(not a.output.exists(), "Output evidence already exists")
    cli, worker = a.cli.resolve(strict=True), a.worker.resolve(strict=True)
    worker_sha, cli_sha = sha(worker), sha(cli)
    evidence = {"scope": "independent_encoded_bigtiff", "worker_sha256": worker_sha,
                "cli_sha256": cli_sha, "cases": [], "passed": False}
    with tempfile.TemporaryDirectory(prefix="media-native-tiff-") as directory:
        root = Path(directory)
        workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        common = (workspace, worker, worker.stat().st_size, worker_sha)
        cases = [("binary64.tiff", 2, 2, 1., math.ldexp(1., -40))]
        if a.large:
            require(shutil.disk_usage(root).free > 1200 * 1024 * 1024, "Insufficient real file allocation space")
            cases.append(("large-520-mib.tiff", 8192, 8320, 0., 1.))
        for name, width, height, first, step in cases:
            source = root / name
            write_bigtiff(source, width, height, first, step)
            digest = sha(source)
            result = [json.loads(line) for line in run(
                cli, "image-native-tiff-jsonl-appcontainer", *common, source).splitlines()]
            require(len(result) == 2 and result[1]["complete"] and
                    result[1]["source_sha256"] == digest and result[1]["pages"] == 1,
                    "Incomplete native TIFF evidence")
            page = result[0]
            s = page["statistics"][0]
            require(page["width"] == width and page["height"] == height and page["bits"] == 64 and
                    page["sample_format"] == 3 and page["channels"] == 1 and
                    page["native_bytes"] == width * height * 8 and
                    s["finite"] == width * height and s["nonfinite"] == 0,
                    "Native TIFF sample representation mismatch")
            require(s["min"] == first and s["max"] == first + 3 * step and
                    math.isclose(s["mean"], first + 1.5 * step, rel_tol=1e-10, abs_tol=1e-15) and
                    math.isclose(s["variance"], 1.25 * step * step, rel_tol=1e-8, abs_tol=0.) and
                    s["horizontal_pairs"] == (width - 1) * height and
                    s["vertical_pairs"] == width * (height - 1) and
                    math.isclose(s["horizontal_mad"], step, rel_tol=1e-12) and
                    math.isclose(s["vertical_mad"], 2 * step, rel_tol=1e-12),
                    "Native binary64 statistics differ from independent analytical oracle")
            require(sha(source) == digest, "Source changed")
            if name.startswith("large"):
                require(source.stat().st_size > 512 * 1024 * 1024, "Large encoded fixture is too small")
            evidence["cases"].append({"source": name, "bytes": source.stat().st_size,
                                      "sha256": digest, "page": page})
            with source.open("r+b") as stream:
                stream.truncate(source.stat().st_size - 1)
            run(cli, "image-native-tiff-jsonl-appcontainer", *common, source, success=False)
        require(sha(worker) == worker_sha and sha(cli) == cli_sha, "Executable changed")
    evidence["passed"] = True
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(evidence, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"passed": True, "cases": len(evidence["cases"])}))


if __name__ == "__main__":
    main()
