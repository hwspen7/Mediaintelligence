"""Run repeatable, isolated native benchmark fixtures for a requested duration."""
import argparse
import json
import subprocess
import time
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("benchmark", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--hours", type=float, default=72)
    parser.add_argument("--files", type=int, default=10000)
    parser.add_argument("--iteration-timeout", type=int, default=3600)
    args = parser.parse_args()
    if not 0 < args.hours <= 168 or not 2 <= args.files <= 1000000 or args.files % 2:
        parser.error("Invalid duration or even file count")
    if not 1 <= args.iteration_timeout <= 21600:
        parser.error("Invalid iteration timeout")
    executable = args.benchmark.resolve(strict=True)
    deadline = time.monotonic() + args.hours * 3600
    iteration = 0
    # Exclusive output creation: never overwrite an earlier evidence file.
    with args.output.open("x", encoding="utf-8") as evidence:
        while time.monotonic() < deadline:
            start = time.monotonic()
            completed = subprocess.run(
                [str(executable), str(args.files)],
                capture_output=True, text=True, check=True,
                timeout=args.iteration_timeout,
            )
            result = json.loads(completed.stdout)
            if result["files"] != args.files or result["groups"] != args.files // 2:
                raise RuntimeError("Benchmark oracle mismatch")
            iteration += 1
            result.update(iteration=iteration, iteration_seconds=time.monotonic() - start)
            evidence.write(json.dumps(result, allow_nan=False) + "\n")
            evidence.flush()
        evidence.write(json.dumps({"completed": True, "iterations": iteration, "hours": args.hours}) + "\n")


if __name__ == "__main__":
    main()
