"""Qualify real RAW camera samples against independently prepared oracles.

The manifest is external: no camera originals, undocumented licenses or
self-derived reference answers are checked into the repository.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys


REQUIRED = {"dng", "cr2", "cr3", "nef", "arw", "raf", "orf", "rw2", "pef", "srw", "x3f", "mrw"}
METRICS = ("minimum", "maximum", "mean", "variance")
RAW_DOMAINS = {"raw_unsigned_sensor", "raw_float_sensor"}


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def compare(result, expected):
    for key in ("width", "height", "sample_bits", "pixel_domain", "frame_index", "frame_count", "channel_count"):
        require(result.get(key) == expected[key], f"Mismatch: {key}")
    require(result.get("review_only") is True and result["pixel_domain"] in RAW_DOMAINS, "Not sensor evidence")
    actual = result["sample_statistics"]
    reference = expected["sample_statistics"]
    require(len(actual) == len(reference) == expected["channel_count"], "Channel count mismatch")
    for got, wanted in zip(actual, reference):
        for key in ("channel_index", "sample_count"):
            require(got.get(key) == wanted[key], f"Mismatch: {key}")
        for key in METRICS:
            a, b = got[key], wanted[key]
            require(isinstance(a, (int, float)) and isinstance(b, (int, float)) and math.isfinite(a) and math.isfinite(b),
                    f"Non-finite metric: {key}")
            absolute = wanted["tolerances"][key]
            require(isinstance(absolute, (int, float)) and math.isfinite(absolute) and 0 <= absolute <= max(1e-9, abs(b) * 1e-6),
                    f"Oracle tolerance too broad: {key}")
            require(abs(a - b) <= absolute, f"Metric mismatch: {key}, expected {b}, actual {a}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--worker", type=Path, required=True)
    parser.add_argument("--workspace", type=Path, required=True)
    parser.add_argument("--corpus", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    root = args.corpus.resolve(strict=True)
    cli = args.cli.resolve(strict=True)
    worker = args.worker.resolve(strict=True)
    workspace = args.workspace.resolve(strict=True)
    report_path = args.report.resolve()
    require(not report_path.is_relative_to(root), "Report must be outside the original corpus")
    require(not report_path.exists(), "Report already exists")
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    require(manifest["schema"] == 1 and isinstance(manifest["samples"], list), "Invalid corpus schema")
    worker_hash = digest(worker)
    worker_size = worker.stat().st_size
    covered = set()
    multisample = False
    seen = set()
    records = []
    for entry in manifest["samples"]:
        record = {"file": entry.get("file"), "passed": False}
        try:
            path = (root / entry["file"]).resolve(strict=True)
            require(path.is_relative_to(root) and path.is_file(), "Source outside corpus")
            require(path.suffix.lower().lstrip(".") == entry["format"] and entry["format"] in REQUIRED, "Format mismatch")
            require(isinstance(entry["camera"], str) and bool(entry["camera"].strip()), "Missing camera model")
            require(isinstance(entry["oracle_source"], str) and bool(entry["oracle_source"].strip()), "Missing independent oracle provenance")
            require(isinstance(entry["license"], str) and bool(entry["license"].strip()), "Missing corpus license")
            before = digest(path)
            require(before == entry["sha256"] and before not in seen, "Unverified or duplicate sample")
            seen.add(before)
            shots = entry["shots"]
            require(isinstance(shots, list) and bool(shots), "Missing frame oracles")
            frame_count = shots[0]["frame_count"]
            require(1 <= frame_count <= 1024 and len(shots) == frame_count, "Incomplete shot oracles")
            require({shot["frame_index"] for shot in shots} == set(range(frame_count)), "Non-exhaustive frame indices")
            for expected in shots:
                require(expected["frame_count"] == frame_count, "Inconsistent shot count")
                run = subprocess.run([str(cli), "image-precision-appcontainer", str(workspace), str(worker),
                                      str(worker_size), worker_hash, str(path), str(expected["frame_index"])],
                                     capture_output=True, text=True, timeout=150, check=True)
                compare(json.loads(run.stdout), expected)
            require(digest(path) == before, "Original media changed")
            covered.add(entry["format"])
            multisample |= frame_count > 1
            record.update(passed=True, sha256=before, camera=entry["camera"], frames=frame_count)
        except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
            record["error"] = str(error)[:1500]
        records.append(record)
    missing = sorted(REQUIRED - covered)
    passed = bool(records) and all(record["passed"] for record in records) and not missing and multisample
    result = {"passed": passed, "worker_sha256": worker_hash, "manifest_sha256": digest(args.manifest),
              "required_formats": sorted(REQUIRED), "covered_formats": sorted(covered),
              "missing_formats": missing, "multi_shot_verified": multisample, "samples": records}
    with report_path.open("x", encoding="utf-8") as stream:
        json.dump(result, stream, indent=2, allow_nan=False)
        stream.write("\n")
    print(json.dumps(result, allow_nan=False))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
