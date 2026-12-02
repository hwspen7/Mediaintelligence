"""Provision a version-pinned, signature-verified official NuGet CPU SDK."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import hashlib
import json
import os
import platform
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath

VERSION = "1.23.2"
PACKAGE = "microsoft.ml.onnxruntime"


def main():
    root = Path(sys.argv[1]).resolve()
    root.mkdir(parents=True, exist_ok=False)
    if platform.machine().lower() not in ("amd64", "x86_64"):
        raise RuntimeError("This fixture requires x64")
    name = f"{PACKAGE}.{VERSION}.nupkg"
    url = f"https://api.nuget.org/v3-flatcontainer/{PACKAGE}/{VERSION}/{name}"
    archive = root / name
    total = 0
    digest = hashlib.sha256()
    with urllib.request.urlopen(url, timeout=90) as response, archive.open("xb") as target:
        while chunk := response.read(256*1024):
            total += len(chunk)
            if total > 192*1024**2:
                raise ValueError("SDK package exceeds policy")
            digest.update(chunk)
            target.write(chunk)
    if not total:
        raise ValueError("Empty SDK package")
    # A failed signature or trust-chain check is fatal; do not fall back to
    # unsigned archives. This verifies NuGet signing, not a pinned author key.
    subprocess.run(["dotnet", "nuget", "verify", str(archive), "--all"],
                   check=True, stdout=sys.stderr, timeout=120)
    sdk = root / "sdk"
    include = sdk / "include"
    lib = sdk / "lib"
    include.mkdir(parents=True)
    lib.mkdir()
    with zipfile.ZipFile(archive) as package:
        names = package.namelist()
        headers = [n for n in names if PurePosixPath(n).name == "onnxruntime_cxx_api.h"]
        if len(headers) != 1:
            raise ValueError("Unexpected SDK header layout")
        prefix = str(PurePosixPath(headers[0]).parent) + "/"
        for name in names:
            if name.startswith(prefix) and PurePosixPath(name).suffix == ".h":
                relative = PurePosixPath(name[len(prefix):])
                if relative.is_absolute() or ".." in relative.parts:
                    raise ValueError("Unsafe header path")
                dest = include.joinpath(*relative.parts)
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(package.read(name))
        rid = "win-x64" if os.name == "nt" else "linux-x64"
        native_prefix = f"runtimes/{rid}/native/"
        for name in names:
            file = PurePosixPath(name).name
            if name.startswith(native_prefix) and (file.endswith((".dll", ".lib")) or ".so" in file):
                (lib / file).write_bytes(package.read(name))
        if os.name == "nt" and not (lib / "onnxruntime.lib").exists():
            candidates = [n for n in names if PurePosixPath(n).name == "onnxruntime.lib"
                          and ("x64" in PurePosixPath(n).parts or "win-x64" in PurePosixPath(n).parts)]
            if len(candidates) != 1:
                raise ValueError("Windows SDK import library not found")
            (lib / "onnxruntime.lib").write_bytes(package.read(candidates[0]))
        if os.name != "nt" and not (lib / "libonnxruntime.so").exists():
            candidates = list(lib.glob("libonnxruntime.so.*"))
            if len(candidates) != 1:
                raise ValueError("Linux SDK library not found")
            (lib / "libonnxruntime.so").symlink_to(candidates[0].name)
        if os.name != "nt":
            # NuGet can contain the ELF binary under its unversioned name only.
            # The linker records its SONAME, so reconstruct the matching alias
            # inside this isolated, signature-verified SDK directory.
            library = lib / "libonnxruntime.so"
            if not library.is_file():
                raise ValueError("Linux SDK library missing")
            dynamic = subprocess.run(["readelf", "-d", str(library)], check=True,
                                     capture_output=True, text=True, timeout=30).stdout
            import re
            sonames = re.findall(r"\(SONAME\).*?\[([^\]]+)\]", dynamic)
            if len(sonames) != 1 or not re.fullmatch(r"libonnxruntime\.so(?:\.\d+)*", sonames[0]):
                raise ValueError("Unexpected ONNX Runtime SONAME")
            alias = lib / sonames[0]
            if not alias.exists():
                alias.symlink_to(library.resolve().name)
            if not alias.is_file() or not alias.samefile(library):
                raise ValueError("ONNX Runtime SONAME points to another binary")
    (root / "sdk-evidence.json").write_text(json.dumps({"package": PACKAGE, "version": VERSION,
        "sha256": digest.hexdigest(), "signature_verified": True}, indent=2))
    print(sdk.as_posix())


if __name__ == "__main__":
    main()
