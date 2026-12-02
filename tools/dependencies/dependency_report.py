"""Generate a scoped native SPDX report and legacy dependency risk inventory."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import datetime
import hashlib
import json
import re
import urllib.request
import uuid
from pathlib import Path


def package(identifier, name, version=None, checksum=None):
    result = {
        "SPDXID": identifier, "name": name,
        "downloadLocation": "NOASSERTION", "filesAnalyzed": False,
        "licenseConcluded": "NOASSERTION", "licenseDeclared": "NOASSERTION",
        "copyrightText": "NOASSERTION",
    }
    if version:
        result["versionInfo"] = version
    if checksum:
        result["checksums"] = [{"algorithm": "SHA256", "checksumValue": checksum}]
    return result


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def legacy_inventory(path, audit):
    records = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        match = re.fullmatch(r"([A-Za-z0-9_.-]+)==([A-Za-z0-9_.+-]+)", line)
        record = {"requirement": line, "status": "unlocked_or_unsupported"}
        if match:
            name, version = match.groups()
            record.update(name=name, version=version, status="pinned_not_audited")
            if audit:
                data = json.dumps({"package": {"name": name, "ecosystem": "PyPI"},
                                   "version": version}).encode()
                request = urllib.request.Request(
                    "https://api.osv.dev/v1/query", data=data,
                    headers={"Content-Type": "application/json"}, method="POST")
                try:
                    with urllib.request.urlopen(request, timeout=15) as response:
                        payload = json.load(response)
                    findings = payload.get("vulns", [])
                    if not isinstance(findings, list):
                        raise ValueError("Unexpected OSV response")
                    record["advisories"] = [item["id"] for item in findings]
                    record["status"] = "findings" if findings else "no_osv_findings"
                except (OSError, ValueError, KeyError) as error:
                    record.update(status="audit_unavailable", error=type(error).__name__)
        records.append(record)
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--artifact", type=Path, required=True)
    parser.add_argument("--requirements", type=Path, required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--audit-legacy", action="store_true")
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9a-f]{40}", args.commit):
        parser.error("Expected full Git commit SHA")
    if not args.artifact.is_file():
        parser.error("Missing built artifact")
    root = "SPDXRef-MediaIntelligence"
    packages = [package(root, "MediaIntelligence native CLI", args.commit,
                        digest(args.artifact))]
    relationships = [{"spdxElementId": "SPDXRef-DOCUMENT",
                      "relationshipType": "DESCRIBES", "relatedSpdxElement": root}]
    seen = set()
    for i, line in enumerate(args.manifest.read_text(encoding="utf-8").splitlines()):
        if not line:
            continue
        name, separator, version = line.partition("|")
        if not separator or not name or name in seen or not version:
            raise ValueError("Incomplete or duplicate configured component")
        seen.add(name)
        identifier = f"SPDXRef-Component-{i}"
        packages.append(package(identifier, name, version))
        if name in {"Compiler", "CMake"}:
            relationships.append({"spdxElementId": identifier,
                                  "relationshipType": "BUILD_DEPENDENCY_OF",
                                  "relatedSpdxElement": root})
        else:
            relationships.append({"spdxElementId": root,
                                  "relationshipType": "DEPENDS_ON",
                                  "relatedSpdxElement": identifier})
    if not {"Compiler", "CMake", "Threads"} <= seen:
        raise ValueError("Required configured components missing")
    args.output.mkdir(parents=True, exist_ok=False)
    created = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    document = {
        "spdxVersion": "SPDX-2.3", "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT", "name": "MediaIntelligence configured native dependencies",
        "documentNamespace": f"https://github.com/hwspen7/Mediaintelligence/sbom/{args.commit}/{uuid.uuid4()}",
        "creationInfo": {"created": created, "creators": ["Tool: MediaIntelligence dependency report"]},
        "documentComment": "Direct configured components only; transitive dependencies, OS patch status, license and vulnerability review are not asserted.",
        "packages": packages, "relationships": relationships,
    }
    legacy = legacy_inventory(args.requirements, args.audit_legacy)
    (args.output / "native.spdx.json").write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    report = {
        "commit": args.commit, "artifact": args.artifact.name,
        "sha256": packages[0]["checksums"][0]["checksumValue"],
        "configured_components": len(packages) - 1,
        "legacy_reference_only": legacy,
        "release_approved": False,
        "unresolved": ["transitive dependency inventory", "complete dependency locking",
                       "native vulnerability review", "license and redistribution review",
                       "production distribution signature"],
    }
    (args.output / "dependency-risk.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    main()
