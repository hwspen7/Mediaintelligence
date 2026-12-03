"""Exercise every native OpenEXR storage mode, part and mip/rip level."""
import argparse
import hashlib
import json
import struct
import subprocess
import tempfile
from pathlib import Path


def run(*args, good=True):
    p = subprocess.run(list(map(str, args)), capture_output=True, timeout=300)
    if good:
        if p.returncode:
            raise RuntimeError(f"EXR operation failed: {p.stderr[-2000:]!r}")
    elif p.returncode == 0 or p.stdout:
        raise RuntimeError("Damaged EXR emitted evidence")
    return p.stdout


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "worker", "generator", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    a = parser.parse_args()
    if a.output.exists():
        raise RuntimeError("EXR evidence already exists")
    cli, worker, generator = [x.resolve(strict=True) for x in (a.cli, a.worker, a.generator)]
    worker_hash = hashlib.sha256(worker.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix="media-exr-") as tmp:
        root = Path(tmp)
        source = root / "multipart.exr"
        run(generator, source)
        source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
        workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        command = (cli, "image-native-exr-jsonl-appcontainer", workspace, worker,
                   worker.stat().st_size, worker_hash, source)
        records = [json.loads(line) for line in run(*command).splitlines()]
        footer = records[-1]
        require(footer["complete"] and footer["parts"] == 5 and
                footer["source_sha256"] == source_hash and footer["records"] == len(records)-1,
                "EXR complete part evidence mismatch")
        blocks = records[:-1]
        require({r["storage"] for r in blocks} == {0, 1, 2, 3}, "EXR storage coverage")
        require({(r["level_x"],r["level_y"]) for r in blocks if r["part"] == 1} ==
                {(0,0),(1,1),(2,2)}, "Missing mip levels")
        require({(r["level_x"],r["level_y"]) for r in blocks if r["part"] == 2} ==
                {(x,y) for x in range(3) for y in range(3)}, "Missing rip levels")
        groups = {}
        for r in blocks:
            groups.setdefault((r["part"],r["chunk"]), []).append(r)
            name = bytes.fromhex(r["channel_name_hex"]).decode("ascii")
            count = r["samples"]
            if r["part"] < 3:
                v = 2 if r["part"] == 0 else 2 + r["level_x"] + 4*r["level_y"]
                values = {"R": ("<e", v, 1), "U": ("<I", 0xf0000001, 0), "Z": ("<f", -v, 2)}
                fmt, value, kind = values[name]
                require(r["sample_type"] == kind and r["finite"] == count and r["nonfinite"] == 0,
                        "EXR native type changed")
                expected = struct.pack(fmt, value) * count
            elif r["sample_type"] == 3:
                require(count == r["width"]*r["height"] and r["min"] == 0 and r["max"] == 2,
                        "EXR deep sample count geometry")
                expected = struct.pack("<II", 0, 2) * (count//2)
            else:
                require(name in {"A","Z"} and count % 2 == 0, "Deep channel identity")
                expected = (struct.pack("<ee", .25, .75) if name == "A" else
                            struct.pack("<ff", 1.25, 4.5)) * (count//2)
            require(r["native_sha256"] == hashlib.sha256(expected).hexdigest(),
                    f"EXR native sample digest mismatch: {r['part']} {r['chunk']} {name}")
        require(len(groups) == footer["chunks"], "EXR chunk count evidence mismatch")
        for (part, _), group in groups.items():
            require(len(group) == (3 if part < 3 else 3), "EXR missing channel or sample counts")
        require(hashlib.sha256(source.read_bytes()).hexdigest() == source_hash, "EXR source changed")
        with source.open("r+b") as stream:
            stream.truncate(source.stat().st_size - 1)
        run(*command, good=False)
        report = {"passed": True, "worker_sha256": worker_hash, "source_sha256": source_hash,
                  "parts": footer["parts"], "chunks": footer["chunks"], "records": footer["records"]}
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    main()
