"""Qualify isolated RGB8 decoding against pinned public photographs and Pillow.

Derived GIF/TIFF/WebP files contain real photograph pixels but are newly encoded
test fixtures; this does not establish camera-origin codec coverage or HDR fidelity.
"""

import argparse
import hashlib
import io
import json
import re
import subprocess
import tempfile
import urllib.request
from pathlib import Path

from PIL import Image, __version__ as pillow_version


def sha(data):
    return hashlib.sha256(data).hexdigest()


def execute(*command, timeout=120):
    process = subprocess.run(list(map(str, command)), capture_output=True, timeout=timeout)
    if process.returncode:
        raise RuntimeError(f"Native command failed ({process.returncode}): {process.stderr[-1000:]!r}")
    return process.stdout


def native_pixels(cli, workspace, worker, worker_sha, source):
    data = execute(cli, "image-rgb-appcontainer", workspace, worker, worker.stat().st_size,
                   worker_sha, source)
    header, separator, pixels = data.partition(b"\n")
    if not separator:
        raise ValueError("Missing native RGB header")
    record = json.loads(header)
    expected_encoding = "integer_sample_space_rgb8" if source.suffix.lower() in (".tif", ".tiff") else "native_rgb8"
    if record.get("schema") != 1 or record.get("encoding") != expected_encoding or not record.get("review_only"):
        raise ValueError("Unexpected native RGB schema")
    if record.get("source_sha256") != sha(source.read_bytes()) or record.get("bytes") != len(pixels):
        raise ValueError("Source identity or payload length changed")
    if record["width"] * record["height"] * 3 != len(pixels):
        raise ValueError("Native RGB dimensions do not match payload")
    return record, pixels


def get_public_photo(commit, photo):
    name = photo["name"]
    if not re.fullmatch(r"[a-z_]+\.(png|jpg)", name):
        raise ValueError("Unexpected corpus filename")
    if not re.fullmatch(r"[0-9a-f]{64}", photo["sha256"]) or not 0 < photo["bytes"] <= 5000000:
        raise ValueError("Unpinned corpus entry")
    url = f"https://raw.githubusercontent.com/scikit-image/scikit-image/{commit}/skimage/data/{name}"
    with urllib.request.urlopen(url, timeout=30) as stream:
        data = stream.read(photo["bytes"] + 1)
    if len(data) != photo["bytes"] or sha(data) != photo["sha256"]:
        raise ValueError("Public source integrity mismatch")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("cli", "worker", "manifest", "output"):
        parser.add_argument("--" + field, required=True, type=Path)
    args = parser.parse_args()
    if args.output.exists():
        parser.error("Evidence output already exists")
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    commit = manifest["source_commit"]
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("Unpinned public corpus")
    photos = manifest["files"]
    originals = [next(photo for photo in photos if photo["name"] == name)
                 for name in ("astronaut.png", "rocket.jpg")]
    worker = args.worker.resolve(strict=True)
    cli = args.cli.resolve(strict=True)
    worker_sha = sha(worker.read_bytes())
    cli_sha = sha(cli.read_bytes())
    evidence = {"scope": "native_appcontainer_rgb8_public_photos_and_derived_codecs",
                "source_commit": commit, "pillow": pillow_version, "worker_sha256": worker_sha,
                "cli_sha256": cli_sha, "cases": [], "passed": False}
    with tempfile.TemporaryDirectory(prefix="media-public-codecs-") as directory:
        base = Path(directory)
        workspace = base / "workspace"
        execute(cli, "workspace-init", workspace)
        for photo in originals:
            original = get_public_photo(commit, photo)
            source = base / photo["name"]
            source.write_bytes(original)
            with Image.open(io.BytesIO(original)) as image:
                rgb = image.convert("RGB")
                variants = [(source.suffix[1:].upper(), original, source)]
                for fmt, extension, options in (("GIF", ".gif", {}),
                                                ("TIFF", ".tiff", {"compression": "raw"}),
                                                ("WEBP", ".webp", {"lossless": True})):
                    encoded = io.BytesIO()
                    rgb.save(encoded, format=fmt, **options)
                    path = base / (source.stem + extension)
                    path.write_bytes(encoded.getvalue())
                    variants.append((fmt, encoded.getvalue(), path))
                for fmt, encoded, path in variants:
                    with Image.open(io.BytesIO(encoded)) as reference:
                        expected = reference.convert("RGB").tobytes()
                        expected_size = reference.size
                    info, actual = native_pixels(cli, workspace, worker, worker_sha, path)
                    if (info["width"], info["height"]) != expected_size or len(actual) != len(expected):
                        raise ValueError(f"Geometry mismatch: {path.name}")
                    maximum = max(abs(a-b) for a, b in zip(actual, expected))
                    # JPEG uses different decoding implementations; lossless
                    # formats require byte-exact RGB equality.
                    tolerance = 8 if fmt == "JPG" else 0
                    if maximum > tolerance:
                        raise ValueError(f"Native pixel mismatch: {path.name}, max error {maximum}")
                    evidence["cases"].append({"source": photo["name"], "codec": fmt,
                        "encoded_sha256": sha(encoded), "native_rgb_sha256": sha(actual),
                        "reference_rgb_sha256": sha(expected), "max_channel_error": maximum,
                        "tolerance": tolerance, "width": info["width"], "height": info["height"]})
                if source.read_bytes() != original:
                    raise ValueError("Public source changed during decoding")
        if sha(worker.read_bytes()) != worker_sha or sha(cli.read_bytes()) != cli_sha:
            raise ValueError("Native executable changed during qualification")
        if len(evidence["cases"]) != 8:
            raise ValueError("Incomplete codec matrix")
        evidence["passed"] = True
    args.output.write_text(json.dumps(evidence, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"passed": True, "cases": len(evidence["cases"]), "output": str(args.output)}))


if __name__ == "__main__":
    main()
