"""Validate an external duplicate benchmark against explicit workload gates."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path


def check(result, files, max_seconds, max_rss_mib):
    if any(type(result.get(k)) is not int for k in ("files", "groups", "members", "peak_rss_bytes")):
        raise ValueError("Invalid benchmark counts or memory")
    if result["files"] != files or result["members"] != files or result["groups"] != files // 2:
        raise ValueError("Exact membership oracle failed")
    times = [result.get("compute_seconds"), result.get("page_seconds")]
    if any(type(t) not in (int, float) or not math.isfinite(t) or t < 0 for t in times):
        raise ValueError("Invalid benchmark timings")
    if sum(times) > max_seconds:
        raise ValueError("External workload latency gate failed")
    if not 0 < result["peak_rss_bytes"] <= max_rss_mib * 1024 * 1024:
        raise ValueError("External workload memory gate failed")


def self_test():
    base = dict(files=100, groups=50, members=100, peak_rss_bytes=1024,
                compute_seconds=1, page_seconds=0.1)
    check(base, 100, 2, 1)
    for change in (dict(groups=49), dict(members=99), dict(compute_seconds=3),
                   dict(page_seconds=float("nan")), dict(peak_rss_bytes=2**30)):
        try:
            check(dict(base, **change), 100, 2, 1)
        except ValueError:
            continue
        raise AssertionError("Regression fixture was accepted")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("result", type=Path)
    parser.add_argument("--files", type=int, required=True)
    parser.add_argument("--max-seconds", type=float, required=True)
    parser.add_argument("--max-rss-mib", type=int, required=True)
    args = parser.parse_args()
    if args.files < 2 or args.files % 2 or not math.isfinite(args.max_seconds) or args.max_seconds <= 0 or args.max_rss_mib <= 0:
        parser.error("Invalid gate")
    self_test()
    check(json.loads(args.result.read_text()), args.files, args.max_seconds, args.max_rss_mib)
    print("External workload correctness, latency and memory gates passed.")
