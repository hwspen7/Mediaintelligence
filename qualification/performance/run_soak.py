"""Run repeatable, isolated native benchmark fixtures for a requested duration."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import os
import math
import platform
import json
import subprocess
import time
from pathlib import Path
from qualification.performance.check_performance import check


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("benchmark", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--hours", type=float, default=72)
    parser.add_argument("--files", type=int, default=10000)
    parser.add_argument("--iteration-timeout", type=int, default=3600)
    parser.add_argument("--external", action="store_true")
    parser.add_argument("--max-rss-mib", type=int, default=256)
    parser.add_argument("--max-seconds", type=float, default=1800)
    args = parser.parse_args()
    if not math.isfinite(args.hours) or not 0 < args.hours <= 168 or not 2 <= args.files <= (10000000 if args.external else 1000000) or args.files % 2:
        parser.error("Invalid duration or even file count")
    if not 1 <= args.iteration_timeout <= 21600:
        parser.error("Invalid iteration timeout")
    if args.max_rss_mib <= 0 or not math.isfinite(args.max_seconds) or args.max_seconds <= 0:
        parser.error("Invalid resource gate")
    executable = args.benchmark.resolve(strict=True)
    with executable.open("rb") as stream:
        executable_digest = hashlib.file_digest(stream, "sha256").hexdigest()
    started = time.monotonic()
    deadline = started + args.hours * 3600
    command = [str(executable)] + (["--external"] if args.external else []) + [str(args.files)]
    iteration = 0
    # Exclusive output creation: never overwrite an earlier evidence file.
    with args.output.open("x", encoding="utf-8") as evidence:
        evidence.write(json.dumps({"type": "start", "executable_sha256": executable_digest,
                                   "platform": platform.platform(), "external": args.external,
                                   "files": args.files, "requested_hours": args.hours}) + "\n")
        evidence.flush()
        os.fsync(evidence.fileno())
        while time.monotonic() < deadline:
            start = time.monotonic()
            completed = subprocess.run(
                command,
                capture_output=True, text=True, check=True,
                timeout=args.iteration_timeout,
            )
            result = json.loads(completed.stdout)
            if args.external:
                check(result, args.files, args.max_seconds, args.max_rss_mib)
            elif result["files"] != args.files or result["groups"] != args.files // 2:
                raise RuntimeError("Benchmark oracle mismatch")
            if args.external and (result["queue_input_peak"] > 2*1024*1024 or
                                  result["queue_result_peak"] > 2*1024*1024):
                raise RuntimeError("Queue resource gate failed")
            iteration += 1
            result.update(iteration=iteration, iteration_seconds=time.monotonic() - start)
            evidence.write(json.dumps(result, allow_nan=False) + "\n")
            evidence.flush()
            os.fsync(evidence.fileno())
        actual = time.monotonic() - started
        if not iteration or actual < args.hours * 3600:
            raise RuntimeError("Requested soak duration was not completed")
        evidence.write(json.dumps({"completed": True, "iterations": iteration,
                                   "requested_hours": args.hours, "actual_seconds": actual}) + "\n")
        evidence.flush()
        os.fsync(evidence.fileno())


if __name__ == "__main__":
    main()
