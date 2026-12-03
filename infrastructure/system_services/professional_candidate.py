"""Inventory an actual staged professional desktop build without authorizing release.

The report binds the candidate to executable hashes, the installed vcpkg
package graph, actual license files and supplied same-worker test evidence.
It does not claim an Authenticode signature or license/relink compliance.
"""
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import re
from infrastructure.system_services.release_package import (
    digest, ordinary, directory, safe_name, require, REQUIRED, REQUIRED_LICENSES,
)

BACKENDS = {"libraw", "openexr", "libheif", "libjxl", "lcms", "tiff", "libflac", "zlib", "ffmpeg"}
REPORTS = ("professional-exr.json", "professional-tiff.json", "professional-icc.json",
           "professional-stills.json", "professional-raw.json", "native-svg.json",
           "native-float-raster.json", "native-tiff-precision.json", "native-dng-blocks.json", "professional-sequences.json", "sequence-semantics.json")
STATIC = "x64-windows-static"


def packages(status):
    require(ordinary(status).st_size <= 16*1024**2, "vcpkg status extent")
    result = {}
    for block in re.split(r"\r?\n\r?\n", status.read_text(encoding="utf-8").strip()):
        fields = {}
        for line in block.splitlines():
            if line.startswith((" ", "\t")):
                continue
            key, sep, value = line.partition(":")
            require(sep and key not in fields, "Malformed vcpkg status")
            fields[key] = value.strip()
        if fields.get("Architecture") != STATIC or fields.get("Status") != "install ok installed":
            continue
        name = fields.get("Package","")
        require(re.fullmatch(r"[a-z0-9][a-z0-9-]{0,127}",name), "Invalid vcpkg package name")
        # vcpkg feature paragraphs augment the installed core package.
        if fields.get("Feature"):
            continue
        version = fields.get("Version", "")
        require(version and name not in result, "Missing or duplicate installed package version")
        result[name] = {"name":name,"version":version,"dependencies":fields.get("Depends","")}
    require(BACKENDS <= result.keys(), "Professional static backend closure is incomplete")
    return result


def inventory(stage, reports):
    stage = directory(stage.absolute())
    reports = directory(reports.absolute())
    require(not reports.resolve().is_relative_to(stage.resolve()), "Evidence directory overlaps stage")
    entries = {}
    keys = set()
    total = 0
    for path in stage.rglob("*"):
        if path.is_dir():
            directory(path)
            continue
        row = ordinary(path)
        rel = safe_name(path.relative_to(stage).as_posix()).as_posix()
        require(rel.lower() not in keys and row.st_size <= 8*1024**3, "Candidate path or extent conflict")
        keys.add(rel.lower())
        total += row.st_size
        require(len(entries)<10000 and total<=32*1024**3,"Candidate total extent")
        entries[rel] = {"path":rel, "bytes":row.st_size, "sha256":digest(path)}
    required = REQUIRED | set(REQUIRED_LICENSES) | {
        "media_desktop.exe", "onnxruntime.dll", "platforms/qwindows.dll", "sqldrivers/qsqlite.dll",
        "vcpkg-status.txt", "QUALIFICATION-ONLY.txt"}
    require(required <= entries.keys(), "Desktop or runtime closure incomplete")
    require(all(entries[name]["bytes"]>0 for name in required),"Empty required candidate file")
    for name, expected in REQUIRED_LICENSES.items():
        require(entries[name]["sha256"] == expected, "Base codec license changed")
    installed = packages(stage/"vcpkg-status.txt")
    for name, item in installed.items():
        license_path = f"licenses/professional/{name}-copyright"
        require(license_path in entries and entries[license_path]["bytes"]>0,
                "Missing installed package copyright: "+name)
        item["license_sha256"] = entries[license_path]["sha256"]
    evidence = []
    worker_hash = entries["media_bmp_worker.exe"]["sha256"]
    for name in REPORTS:
        path = reports/name
        if not path.exists():
            evidence.append({"name":name,"state":"missing"})
            continue
        require(ordinary(path).st_size<=32*1024**2, "Candidate evidence budget")
        value = json.loads(path.read_text(encoding="utf-8"))
        accepted = value.get("passed") is True and value.get("worker_sha256")==worker_hash
        evidence.append({"name":name, "state":"same_worker_pass" if accepted else "unaccepted",
                         "sha256":digest(path)})
    return {"schema":1, "profile":"professional-desktop-candidate", "release_authorized":False,
            "same_worker_evidence_complete":all(x["state"]=="same_worker_pass" for x in evidence),
            "worker_sha256":worker_hash,"packages":list(installed.values()),"evidence":evidence,
            "files":[entries[k] for k in sorted(entries)]}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("stage","reports","output"):
        p.add_argument("--"+key,type=Path,required=True)
    a = p.parse_args()
    require(not a.output.resolve().is_relative_to(a.stage.resolve()), "Candidate report must remain outside stage")
    report = inventory(a.stage,a.reports)
    with a.output.open("x",encoding="utf-8") as stream:
        json.dump(report,stream,indent=2,sort_keys=True)
        stream.write("\n")
    print(json.dumps({"candidate":str(a.output),"release_authorized":False,
                      "same_worker_evidence_complete":report["same_worker_evidence_complete"]}))


if __name__=="__main__":
    main()
