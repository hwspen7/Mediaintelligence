"""Independent exact-membership oracle using pinned public-domain/CC0 photos."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import re
import subprocess
import tempfile
import time
import urllib.request
from collections import defaultdict
from pathlib import Path


def sha(data):
    return hashlib.sha256(data).hexdigest()


def run(exe, *args):
    result = subprocess.run([str(exe), *map(str, args)], capture_output=True,
                            encoding="utf-8", errors="strict", timeout=180)
    if result.returncode:
        raise RuntimeError(f"Native command failed: {result.stderr}")
    return result.stdout


def read_members(text, root):
    result = set()
    for line in text.splitlines():
        if line.startswith(("Verified groups: ", "Members: ")):
            continue
        digest, separator, name = line.partition("  ")
        if not separator or not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise ValueError("Unexpected native result")
        relative = Path(name).resolve(strict=True).relative_to(root).as_posix()
        item = (digest, relative)
        if item in result:
            raise ValueError("Repeated native result")
        result.add(item)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--copies", type=int, default=16)
    args = parser.parse_args()
    if not 2 <= args.copies <= 128:
        parser.error("Invalid copy count")
    exe = args.cli.resolve(strict=True)
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    commit = manifest["source_commit"]
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("Unpinned corpus")
    with tempfile.TemporaryDirectory(prefix="media-natural-") as scratch:
        root = Path(scratch).resolve()
        library = root / "library"
        library.mkdir()
        workspace = root / "workspace"
        expected_all = {}
        for index, photo in enumerate(manifest["files"]):
            name = photo["name"]
            if not re.fullmatch(r"[a-z_]+\.(png|jpg)", name):
                raise ValueError("Invalid corpus name")
            url = f"https://raw.githubusercontent.com/scikit-image/scikit-image/{commit}/skimage/data/{name}"
            with urllib.request.urlopen(url, timeout=30) as response:
                data = response.read(photo["bytes"] + 1)
            if len(data) != photo["bytes"] or sha(data) != photo["sha256"]:
                raise ValueError("Pinned corpus integrity mismatch")
            # The last photo is a singleton; other originals have independent copies.
            count = 1 if index == len(manifest["files"]) - 1 else args.copies
            for copy in range(count):
                filename = f"{index:02d}-{copy:03d}-{name}"
                (library / filename).write_bytes(data)
                expected_all[filename] = photo["sha256"]
        buckets = defaultdict(list)
        for path in library.iterdir():
            digest = sha(path.read_bytes())
            if digest != expected_all[path.name]:
                raise ValueError("Input fixture integrity mismatch")
            buckets[digest].append(path.name)
        expected = {(digest, name) for digest, names in buckets.items()
                    if len(names) > 1 for name in names}
        expected_groups = sum(len(names) > 1 for names in buckets.values())
        canonical = sha(json.dumps(sorted(expected), separators=(",", ":")).encode("ascii"))
        run(exe, "workspace-init", workspace)
        evidence = []
        generation = 0
        for workers in (1, 8, 1):
            run(exe, "workspace-settings-set", workspace, generation, workers, workers, workers, 262144)
            generation += 1
            for command in ("workspace-duplicates", "duplicates-external"):
                start = time.monotonic()
                observed = read_members(run(exe, command, workspace, library), library)
                elapsed = time.monotonic() - start
                if observed != expected:
                    raise ValueError(f"{command} membership mismatch")
                result_digest = sha(json.dumps(sorted(observed), separators=(",", ":")).encode("ascii"))
                if result_digest != canonical:
                    raise ValueError("Canonical digest mismatch")
                evidence.append({"engine": command, "workers": workers, "elapsed_seconds": elapsed,
                                 "groups": expected_groups, "members": len(observed), "canonical_sha256": result_digest})
        for path in library.iterdir():
            if path.name not in expected_all or sha(path.read_bytes()) != expected_all[path.name]:
                raise ValueError("Media source changed")
        if len(list(library.iterdir())) != len(expected_all):
            raise ValueError("Media source count changed")
        result = {"source_commit": commit, "files": len(expected_all), "groups": expected_groups,
                  "members": len(expected), "canonical_sha256": canonical, "runs": evidence}
        with args.output.open("x", encoding="utf-8") as output:
            json.dump(result, output, indent=2, allow_nan=False)
        print(json.dumps(result))


if __name__ == "__main__":
    main()
