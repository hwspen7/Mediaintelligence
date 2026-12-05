"""Read-only, disk-backed duplicate report for sources without stable file IDs.

The native inventory hashes each locked source and this process groups content
digests in a private temporary database. No file identity or mutation authority
is inferred from a digest match.
"""
import argparse
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time


def run(cli: Path, root: Path, workspace: Path) -> None:
    fd, name = tempfile.mkstemp(prefix="exact-review-", suffix=".sqlite", dir=workspace)
    os.close(fd)
    database = Path(name)
    try:
        # sqlite3's context manager commits but does not close the connection.
        # Windows refuses to delete the temporary database until it is closed.
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("CREATE TABLE file(sha TEXT NOT NULL,path TEXT NOT NULL UNIQUE)")
            count = 0
            complete = False
            last_progress = time.monotonic()
            print('MI_SCAN_PROGRESS {"stage":"Reading media","done":0}', file=sys.stderr, flush=True)
            with tempfile.TemporaryFile(dir=workspace) as errors, subprocess.Popen(
                    [str(cli), "review-inventory-jsonl", str(root)],
                    stdout=subprocess.PIPE, stderr=errors) as child:
                try:
                    for raw in child.stdout:
                        if len(raw) > 262144 or not raw.endswith(b"\n") or complete:
                            raise ValueError("Invalid native inventory record")
                        row = json.loads(raw)
                        if row.get("kind") == "footer":
                            complete = (row.get("complete") is True and row.get("files") == count and
                                        row.get("review_only") is True and row.get("mutation_authorized") is False)
                            if not complete:
                                raise ValueError("Incomplete native inventory")
                            continue
                        sha, path = row.get("sha256"), row.get("path")
                        if (row.get("kind") != "file" or row.get("review_only") is not True or
                                row.get("mutation_authorized") is not False or
                                row.get("media") not in ("image", "video", "audio") or
                                type(row.get("bytes")) is not int or row["bytes"] < 0 or
                                not isinstance(sha, str) or len(sha) != 64 or
                                any(c not in "0123456789abcdef" for c in sha) or not isinstance(path, str) or
                                not path or "\n" in path or "\r" in path or path.startswith("/") or
                                ":" in path or "\\" in path or ".." in path.split("/")):
                            raise ValueError("Invalid native inventory identity")
                        db.execute("INSERT INTO file VALUES(?,?)", (sha, path))
                        count += 1
                        now = time.monotonic()
                        if now-last_progress >= 1:
                            print("MI_SCAN_PROGRESS " + json.dumps({"stage":"Reading media","done":count}), file=sys.stderr, flush=True)
                            last_progress = now
                        if count > 2_000_000:
                            raise ValueError("Native inventory exceeds file budget")
                    errors.seek(max(0, errors.seek(0, 2)-2048))
                    stderr = errors.read().decode("utf-8", errors="replace")
                    if child.wait() != 0 or not complete:
                        raise RuntimeError("Native inventory failed: " + stderr[-2048:])
                finally:
                    if child.poll() is None:
                        child.kill()
                        child.wait()
            db.execute("CREATE INDEX by_digest ON file(sha,path)")
            print("MI_SCAN_PROGRESS " + json.dumps({"stage":"Finding exact duplicates","done":count}), file=sys.stderr, flush=True)
            groups, members = db.execute("SELECT count(*),coalesce(sum(n),0) FROM ("
                                         "SELECT count(*) n FROM file GROUP BY sha HAVING n>1)").fetchone()
            print(f"Verified groups: {groups}")
            print(f"Members: {members}")
            for sha, _ in db.execute("SELECT sha,count(*) FROM file GROUP BY sha HAVING count(*)>1 ORDER BY sha"):
                for (path,) in db.execute("SELECT path FROM file WHERE sha=? ORDER BY path", (sha,)):
                    print(f"{sha}  {root / Path(path)}")
    finally:
        database.unlink(missing_ok=True)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", required=True, type=Path)
    parser.add_argument("--library", required=True, type=Path)
    parser.add_argument("--workspace", required=True, type=Path)
    args = parser.parse_args()
    root, workspace = args.library.resolve(strict=True), args.workspace.resolve(strict=True)
    if not root.is_dir() or not workspace.is_dir() or root == workspace or root in workspace.parents or workspace in root.parents:
        parser.error("Separate library and workspace required")
    run(args.cli.resolve(strict=True), root, workspace)
