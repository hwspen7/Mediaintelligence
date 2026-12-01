"""Provision a fixed official CPU SDK for isolated CI, checking release metadata."""
import hashlib
import json
import os
import platform
import re
import shutil
import sys
import urllib.request
from pathlib import Path

TAG = "v1.23.2"


def main():
    root = Path(sys.argv[1]).resolve()
    root.mkdir(parents=True, exist_ok=False)
    if platform.machine().lower() not in ("amd64", "x86_64"):
        raise RuntimeError("This fixture requires x64")
    suffix = "win-x64-1.23.2.zip" if os.name == "nt" else "linux-x64-1.23.2.tgz"
    name = "onnxruntime-" + suffix
    req = urllib.request.Request("https://api.github.com/repos/microsoft/onnxruntime/releases/tags/" + TAG,
                                 headers={"Accept": "application/vnd.github+json", "User-Agent": "MediaIntelligence-CI"})
    with urllib.request.urlopen(req, timeout=30) as response:
        metadata = json.load(response)
    if metadata["tag_name"] != TAG:
        raise ValueError("Unexpected SDK release")
    matches = [a for a in metadata["assets"] if a["name"] == name]
    if len(matches) != 1:
        raise ValueError("Official CPU SDK asset not found")
    asset = matches[0]
    expected = asset.get("digest", "")
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", expected) or not 0 < asset["size"] <= 128*1024**2:
        raise ValueError("Missing official asset digest or invalid size")
    url = f"https://github.com/microsoft/onnxruntime/releases/download/{TAG}/{name}"
    if asset["browser_download_url"] != url:
        raise ValueError("Unexpected official SDK asset URL")
    archive = root / name
    total = 0
    digest = hashlib.sha256()
    with urllib.request.urlopen(url, timeout=90) as response, archive.open("xb") as target:
        while chunk := response.read(256*1024):
            total += len(chunk)
            if total > asset["size"]:
                raise ValueError("SDK download exceeds release extent")
            digest.update(chunk)
            target.write(chunk)
    if total != asset["size"] or "sha256:" + digest.hexdigest() != expected:
        raise ValueError("SDK integrity mismatch")
    # The verified official release archive is a trusted build dependency.
    # tar data filter disallows unsafe archive paths on Python 3.12.
    if os.name == "nt":
        import zipfile
        with zipfile.ZipFile(archive) as package:
            for member in package.infolist():
                if not (root / member.filename).resolve().is_relative_to(root):
                    raise ValueError("Archive path escaped SDK root")
            package.extractall(root)
    else:
        import tarfile
        with tarfile.open(archive) as package:
            package.extractall(root, filter="data")
    sdk = root / name.removesuffix(".zip").removesuffix(".tgz")
    if not (sdk / "include/onnxruntime_cxx_api.h").is_file():
        raise ValueError("SDK layout mismatch")
    (root / "sdk-evidence.json").write_text(json.dumps({"tag": TAG, "asset": name, "sha256": digest.hexdigest()}, indent=2))
    print(sdk.as_posix())


if __name__ == "__main__":
    main()
