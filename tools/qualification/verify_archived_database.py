"""Qualify a closed archived database using a disposable copy, never in place."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import tempfile

TABLES = {"fingerprints", "media_roots", "media_inventory", "media_features",
          "media_diagnostics", "media_feature_jobs", "media_external_state",
          "media_external_candidates", "media_external_members", "media_settings"}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def sidecar_free(path):
    if any(Path(str(path) + suffix).exists() for suffix in ("-wal", "-shm", "-journal")):
        raise ValueError("Archived source must be closed and sidecar-free")


def row_evidence(path):
    # Immutable mode is valid only on our offline private copy, never on a
    # live database. The CLI has exited and closed all SQLite handles.
    sidecar_free(path)
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro&immutable=1", uri=True)) as db:
        db.execute("PRAGMA trusted_schema=OFF")
        application = db.execute("PRAGMA application_id").fetchone()[0]
        version = db.execute("PRAGMA user_version").fetchone()[0]
        if application != 1296649812 or version not in (1, 2):
            raise ValueError("Unrecognized archived schema")
        tables = {r[0] for r in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        if not tables <= TABLES or "fingerprints" not in tables:
            raise ValueError("Unknown archived table")
        if list(db.execute("PRAGMA integrity_check")) != [("ok",)]:
            raise ValueError("Archived copy integrity check failed")
        result = {}
        for table in sorted(tables):
            # Table identifiers are restricted to the static allowlist above.
            columns = db.execute(f"PRAGMA table_info({table})").fetchall()
            order = ",".join(str(i + 1) for i in range(len(columns)))
            sha = hashlib.sha256()
            rows = 0
            for row in db.execute(f"SELECT * FROM {table} ORDER BY {order}"):
                sha.update(struct.pack("<I", len(row)))
                for value in row:
                    if value is None:
                        tag, data = b"n", b""
                    elif isinstance(value, int):
                        tag, data = b"i", struct.pack("<q", value)
                    elif isinstance(value, float):
                        tag, data = b"f", struct.pack("<d", value)
                    elif isinstance(value, str):
                        tag, data = b"t", value.encode("utf-8")
                    elif isinstance(value, bytes):
                        tag, data = b"b", value
                    else:
                        raise ValueError("Unexpected SQLite value type")
                    sha.update(tag + struct.pack("<Q", len(data)) + data)
                rows += 1
            result[table] = {"rows": rows, "sha256": sha.hexdigest()}
        return version, result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("archive", type=Path, help="Closed offline database archive, not a live cache")
    parser.add_argument("scratch", type=Path, help="Existing dedicated scratch directory")
    args = parser.parse_args()
    if args.archive.is_symlink():
        parser.error("Do not supply a symlink as the archived source")
    source = args.archive.resolve(strict=True)
    scratch = args.scratch.resolve(strict=True)
    if not source.is_file() or source.suffix != ".sqlite" or not scratch.is_dir():
        parser.error("Invalid source or scratch")
    sidecar_free(source)
    size = source.stat().st_size
    if not 100 <= size <= 8*1024**3 or shutil.disk_usage(scratch).free < 4*size + 64*1024**2:
        parser.error("Archive or scratch capacity outside qualification policy")
    cli = args.cli.resolve(strict=True)
    run = Path(tempfile.mkdtemp(prefix="media-archive-check-", dir=scratch))
    workspace = run / "workspace"
    print(f"Migration evidence directory: {run}", flush=True)
    subprocess.run([str(cli), "workspace-init", str(workspace)], check=True, timeout=60)
    target = workspace / "cache" / "migration-fixture.sqlite"
    before = digest(source)
    with source.open("rb") as src, target.open("xb") as dst:
        shutil.copyfileobj(src, dst, length=256*1024)
        dst.flush()
        os.fsync(dst.fileno())
    sidecar_free(source)
    if digest(source) != before or digest(target) != before:
        raise ValueError("Archive changed during staging")
    initial_version, initial_rows = row_evidence(target)
    for _ in range(2):
        subprocess.run([str(cli), "verify-migration-fixture", str(workspace)], check=True, timeout=1800)
        version, rows = row_evidence(target)
        if version != 2 or set(rows) != TABLES:
            raise ValueError("Incomplete migrated schema")
        if any(rows[name] != expected for name, expected in initial_rows.items()):
            raise ValueError("Historical row content changed")
    sidecar_free(source)
    if digest(source) != before:
        raise ValueError("Original archived bytes changed")
    report = {"completed": True, "source_sha256": before, "source_bytes": size,
              "initial_schema_marker": initial_version, "final_schema_marker": version,
              "original_tables": initial_rows, "final_tables": rows, "reopens": 2}
    with (run / "report.json").open("x", encoding="utf-8") as output:
        json.dump(report, output, indent=2)
        output.flush()
        os.fsync(output.fileno())
    print(json.dumps(report))


if __name__ == "__main__":
    main()
