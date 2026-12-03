"""Independent natural-photo transform labels for the native visual engine."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import io
import itertools
import json
import math
import os
import re
import tempfile
import urllib.request
from pathlib import Path
from PIL import Image

from validation.image_precision.verify_natural_media import run, sha


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--worker", type=Path)
    args = parser.parse_args()
    exe = args.cli.resolve(strict=True)
    manifest = json.loads(args.manifest.read_text())
    commit = manifest["source_commit"]
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("Unpinned image corpus")
    with tempfile.TemporaryDirectory(prefix="media-visual-") as scratch:
        root = Path(scratch)
        workspace = root / "workspace"
        run(exe, "workspace-init", workspace)
        if os.name == "nt":
            worker = args.worker.resolve(strict=True)
            data = worker.read_bytes()
            command = ("image-compare", workspace, worker, len(data), sha(data))
            extension = ".png"
        else:
            command = ("image-compare-bmp", workspace)
            extension = ".bmp"
        originals = []
        pairs = []
        for i, item in enumerate(manifest["files"]):
            if not re.fullmatch(r"[a-z_]+\.(png|jpg)", item["name"]):
                raise ValueError("Invalid corpus filename")
            url = f"https://raw.githubusercontent.com/scikit-image/scikit-image/{commit}/skimage/data/{item['name']}"
            with urllib.request.urlopen(url, timeout=30) as response:
                data = response.read(item["bytes"] + 1)
            if len(data) != item["bytes"] or sha(data) != item["sha256"]:
                raise ValueError("Pinned corpus integrity mismatch")
            with Image.open(io.BytesIO(data)) as image:
                base = image.convert("RGB").resize((256, 256), Image.Resampling.LANCZOS)
            original = root / f"{i}-original{extension}"
            base.save(original)
            originals.append(original)
            variants = {"rotate": base.transpose(Image.Transpose.ROTATE_90),
                        "resize": base.resize((128, 128), Image.Resampling.BOX),
                        "crop": base.crop((0, 0, 128, 128))}
            compressed = io.BytesIO()
            base.save(compressed, format="JPEG", quality=65)
            with Image.open(io.BytesIO(compressed.getvalue())) as decoded:
                variants["jpeg"] = decoded.convert("RGB")
            for label, transformed in variants.items():
                path = root / f"{i}-{label}{extension}"
                if os.name == "nt" and label == "jpeg":
                    path = root / f"{i}-jpeg.jpg"
                    path.write_bytes(compressed.getvalue())
                else:
                    transformed.save(path)
                pairs.append((original, path, True, label))
        pairs.extend((a, b, False, "unrelated") for a, b in itertools.combinations(originals, 2))
        all_paths = {p for a, b, _, _ in pairs for p in (a, b)}
        before = {p: sha(p.read_bytes()) for p in all_paths}
        def compare(a, b):
            fields = run(exe, *command, a, b).split()
            if len(fields) != 6:
                raise ValueError("Invalid native visual result")
            score = float(fields[0])
            if not math.isfinite(score) or not 0 <= score <= 1:
                raise ValueError("Invalid visual score")
            return score, fields[4:] == ["1", "1"]
        threshold = .97
        tp = fp = tn = fn = 0
        observations = []
        for a, b, positive, label in pairs:
            score, _ = compare(a, b)
            repeated, cached = compare(a, b)
            if score != repeated or not cached:
                raise ValueError("Repeated score/cache mismatch")
            predicted = score >= threshold
            if positive and predicted: tp += 1
            elif positive: fn += 1
            elif predicted: fp += 1
            else: tn += 1
            observations.append({"first": a.name, "second": b.name, "label": label,
                                 "positive": positive, "score": score})
        if any(sha(p.read_bytes()) != digest for p, digest in before.items()):
            raise ValueError("Original image bytes changed")
        precision = tp / (tp + fp) if tp + fp else 0
        recall = tp / (tp + fn) if tp + fn else 0
        report = {"threshold": threshold, "tp": tp, "fp": fp, "tn": tn, "fn": fn,
                  "precision": precision, "recall": recall, "observations": observations}
        with args.output.open("x", encoding="utf-8") as output:
            json.dump(report, output, indent=2, allow_nan=False)
        print(json.dumps({k: v for k, v in report.items() if k != "observations"}))
        if precision < .9 or recall < .9:
            raise ValueError("Natural transform accuracy gate failed")


if __name__ == "__main__":
    main()
