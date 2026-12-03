"""Strict acceptance of a separately provisioned, licensed real sequence corpus.

The manifest must contain independently established pixel hashes and timeline
metadata. A generated fixture suite or the same production decoder cannot
substitute for this acceptance evidence.
"""
import argparse
import hashlib
import json
import re
import subprocess
import tempfile
from pathlib import Path

REQUIRED = {"GIF", "APNG", "WebP", "JPEG XL", "HEIF", "AVIF", "TIFF"}
CODECS = {"AVIF": "HEIF"}
MAX_SOURCE = 32 * 1024 * 1024


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def sha(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        while data := stream.read(1024 * 1024):
            result.update(data)
    return result.hexdigest()


def valid_hash(value):
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{64}", value)


def run(*command):
    p = subprocess.run([str(x) for x in command], capture_output=True, timeout=180)
    require(p.returncode == 0, f"Sequence command failed: {p.stderr[-2000:]!r}")
    return p.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "worker", "manifest", "corpus", "output"):
        p.add_argument("--" + name, required=True, type=Path)
    a = p.parse_args()
    require(not a.output.exists(), "Evidence output already exists")
    require(a.manifest.stat().st_size <= 16 * 1024 * 1024, "Manifest exceeds budget")
    manifest = json.loads(a.manifest.read_text(encoding="utf-8"))
    require(manifest["schema"] == 1 and isinstance(manifest["samples"], list), "Unsupported corpus schema")
    samples = manifest["samples"]
    require(14 <= len(samples) <= 256, "Real sequence corpus requires 2 or more samples per format")
    by_format = {fmt: 0 for fmt in REQUIRED}
    seen = set()
    cli, worker, corpus = a.cli.resolve(strict=True), a.worker.resolve(strict=True), a.corpus.resolve(strict=True)
    worker_hash, cli_hash = sha(worker), sha(cli)
    report = {"schema": 1, "scope": "real_encoded_sequence_corpus", "passed": False,
              "manifest_sha256": sha(a.manifest), "worker_sha256": worker_hash,
              "cli_sha256": cli_hash, "cases": []}
    with tempfile.TemporaryDirectory(prefix="media-real-sequences-") as tmp:
        workspace = Path(tmp) / "workspace"
        run(cli, "workspace-init", workspace)
        for sample in samples:
            fmt = sample["format"]
            require(fmt in REQUIRED and sample["provenance"].startswith("https://") and
                    bool(sample["license"].strip()) and bool(sample["attribution"].strip()) and
                    bool(sample["oracle_method"].strip()) and sample["real_encoded"] is True,
                    "Missing source or independent oracle provenance")
            rel = Path(sample["path"])
            require(not rel.is_absolute() and ".." not in rel.parts, "Invalid corpus relative path")
            source = (corpus / rel).resolve(strict=True)
            require(source.is_relative_to(corpus) and source.is_file() and
                    0 < source.stat().st_size <= MAX_SOURCE, "Corpus input outside supported bounds")
            source_hash = sha(source)
            require(valid_hash(sample["sha256"]) and source_hash == sample["sha256"] and
                    source_hash not in seen, "Source digest mismatch or duplicate corpus sample")
            seen.add(source_hash)
            frames = sample["frames"]
            require(2 <= len(frames) <= 4096, "Missing frame or page oracle")
            records = [json.loads(line) for line in run(
                cli, "image-sequence-jsonl-appcontainer", workspace, worker, worker.stat().st_size,
                worker_hash, source).splitlines()]
            require(len(records) == len(frames) + 1, "Incomplete sequence result")
            footer = records[-1]
            require(footer["kind"] == "footer" and footer["complete"] and footer["review_only"] and
                    footer["source_sha256"] == source_hash and footer["codec"] == CODECS.get(fmt, fmt) and
                    footer["frames"] == len(frames) and
                    footer["repeat_model"] == sample["repeat_model"] and
                    footer["repeat_count"] == sample["repeat_count"],
                    "Sequence footer disagrees with independent oracle")
            for index, (actual, expected) in enumerate(zip(records[:-1], frames)):
                require(valid_hash(expected["rgba16le_sha256"]) and actual["index"] == index and
                        actual["width"] == expected["width"] and actual["height"] == expected["height"] and
                        actual["rgba16le_sha256"] == expected["rgba16le_sha256"] and
                        actual["duration"] == expected["duration"],
                        f"Real sequence frame differs from oracle: {rel} #{index}")
            quality = [json.loads(line) for line in run(
                cli, "image-sequence-analysis-jsonl-appcontainer", workspace, worker,
                worker.stat().st_size, worker_hash, source).splitlines()]
            require(len(quality) == len(records) and quality[-1]["complete"] and
                    quality[-1]["source_sha256"] == source_hash, "Incomplete real sequence quality")
            for actual, original in zip(quality[:-1], records[:-1]):
                require(actual["rgba16le_sha256"] == original["rgba16le_sha256"],
                        "Sequence analysis used different decoded pixels")
            require(sha(source) == source_hash, "Corpus source was modified")
            by_format[fmt] += 1
            report["cases"].append({"format": fmt, "sha256": source_hash, "path": str(rel),
                                    "frames": len(frames), "oracle_method": sample["oracle_method"]})
    require(all(n >= 2 for n in by_format.values()), f"Missing required format corpus: {by_format}")
    require(sha(worker) == worker_hash and sha(cli) == cli_hash, "Native executable changed")
    report["coverage"] = by_format
    report["passed"] = True
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"passed": True, "coverage": by_format}))


if __name__ == "__main__":
    main()
