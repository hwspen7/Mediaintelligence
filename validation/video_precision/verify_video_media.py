"""Validate exact deduplication on pinned real video assets, without decoding."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import re
import shutil
import tempfile
import time
import urllib.request
from pathlib import Path

from validation.image_precision.verify_natural_media import read_members, run, sha


def digest_file(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    exe = args.cli.resolve(strict=True)
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    commit = manifest["source_commit"]
    if not re.fullmatch(r"[0-9a-f]{40}", commit) or len(manifest["files"]) != 4:
        raise ValueError("Invalid corpus manifest")
    with tempfile.TemporaryDirectory(prefix="media-video-") as scratch:
        root = Path(scratch).resolve()
        if shutil.disk_usage(root).free < 2 * 1024**3:
            raise RuntimeError("Insufficient disposable test storage")
        library = root / "library"
        library.mkdir()
        workspace = root / "workspace"
        expected = set()
        all_files = {}
        input_bytes = 0
        for index, item in enumerate(manifest["files"]):
            path = item["path"]
            size = item["bytes"]
            if not re.fullmatch(r"orientation/[a-z0-9_-]+\.mp4", path) or not 0 < size <= 32*1024**2:
                raise ValueError("Invalid video manifest item")
            url = f"https://raw.githubusercontent.com/shotstack/test-media/{commit}/{path}"
            original = library / f"{index:02d}-00.mp4"
            blob = hashlib.sha1(f"blob {size}\0".encode("ascii"))
            total = 0
            with urllib.request.urlopen(url, timeout=60) as response, original.open("xb") as target:
                while chunk := response.read(256*1024):
                    total += len(chunk)
                    if total > size:
                        raise ValueError("Unexpected video length")
                    blob.update(chunk)
                    target.write(chunk)
            if total != size or blob.hexdigest() != item["git_blob"]:
                raise ValueError("Pinned video blob identity mismatch")
            digest = digest_file(original)
            if digest in all_files.values():
                raise ValueError("Source video assets are not distinct")
            copies = 8 if index < 3 else 1
            for copy in range(copies):
                member = library / f"{index:02d}-{copy:02d}.mp4"
                if copy:
                    shutil.copyfile(original, member)
                if digest_file(member) != digest:
                    raise ValueError("Video fixture copy mismatch")
                all_files[member.name] = digest
                if copies > 1:
                    expected.add((digest, member.name))
                input_bytes += size
        canonical = sha(json.dumps(sorted(expected), separators=(",", ":")).encode("ascii"))
        run(exe, "workspace-init", workspace)
        evidence = []
        for generation, workers in enumerate((1, 8, 1)):
            run(exe, "workspace-settings-set", workspace, generation, workers, workers, workers, 262144)
            for engine in ("workspace-duplicates", "duplicates-external"):
                start = time.monotonic()
                actual = read_members(run(exe, engine, workspace, library), library)
                elapsed = time.monotonic() - start
                if actual != expected:
                    raise ValueError("Video membership oracle mismatch")
                evidence.append({"engine": engine, "workers": workers, "elapsed_seconds": elapsed,
                                 "canonical_sha256": canonical})
        if {path.name: digest_file(path) for path in library.iterdir()} != all_files:
            raise ValueError("Media was modified")
        result = {"source_commit": commit, "files": len(all_files), "groups": 3,
                  "members": len(expected), "input_bytes": input_bytes,
                  "canonical_sha256": canonical, "runs": evidence}
        with args.output.open("x", encoding="utf-8") as output:
            json.dump(result, output, indent=2, allow_nan=False)
        print(json.dumps(result))


if __name__ == "__main__":
    main()
