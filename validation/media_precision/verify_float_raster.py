"""Exercise the actual isolated worker on independently encoded PFM/RGBE files."""
import argparse
import hashlib
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path


def run(*command, good=True):
    p = subprocess.run(list(map(str, command)), capture_output=True, timeout=300)
    if good:
        if p.returncode:
            raise RuntimeError(f"Floating raster failed: {p.stderr[-2000:]!r}")
    elif p.returncode == 0 or p.stdout:
        raise RuntimeError("Malformed floating raster emitted evidence")
    return p.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "worker", "output"):
        p.add_argument("--" + name, required=True, type=Path)
    a = p.parse_args()
    if a.output.exists():
        raise RuntimeError("Existing raster evidence")
    cli, worker = a.cli.resolve(strict=True), a.worker.resolve(strict=True)
    digest = hashlib.sha256(worker.read_bytes()).hexdigest()
    cases = []
    with tempfile.TemporaryDirectory(prefix="native-float-raster-") as directory:
        root = Path(directory)
        workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        for little in (False, True):
            order = "<" if little else ">"
            source = b"Pf\n2 2\n" + (b"-2\n" if little else b"2\n") + struct.pack(order+"ffff", 3, 4, -1, .5)
            path = root / "fixture.pfm"
            path.write_bytes(source)
            command = (cli, "image-native-pfm-jsonl-appcontainer", workspace, worker,
                       worker.stat().st_size, digest, path)
            page, footer = [json.loads(line) for line in run(*command).splitlines()]
            s = page["statistics"][0]
            if (page["width"], page["height"], page["bits"], page["sample_format"], page["native_bytes"]) != (2,2,64,3,32):
                raise RuntimeError("PFM geometry")
            if (s["min"], s["max"], s["mean"], s["horizontal_mad"], s["vertical_mad"]) != (-2,8,3.25,2.5,7.5):
                raise RuntimeError("PFM numeric oracle")
            if not math.isclose(s["variance"], 15.6875, rel_tol=1e-12):
                raise RuntimeError("PFM variance")
            if not footer["complete"] or footer["sample_domain"] != "pfm_scaled_float64" or footer["source_sha256"] != hashlib.sha256(source).hexdigest():
                raise RuntimeError("PFM completion evidence")
            path.write_bytes(source[:-1]);run(*command,good=False)
            cases.append({"format":"PFM","little_endian":little,"footer":footer})
        source = (b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 8\n" +
                  bytes([2,2,0,8,136,128,136,64,8,1,2,3,4,5,6,7,8,136,140]))
        path = root / "fixture.hdr"
        path.write_bytes(source)
        command = (cli, "image-native-rgbe-jsonl-appcontainer", workspace, worker,
                   worker.stat().st_size, digest, path)
        page, footer = [json.loads(line) for line in run(*command).splitlines()]
        r,g,b = page["statistics"]
        if (r["mean"],g["mean"],b["min"],b["max"],b["mean"],b["horizontal_mad"]) != (2056,1032,24,136,80,16):
            raise RuntimeError("RGBE radiance oracle")
        if not footer["complete"] or footer["sample_domain"]!="rgbe_stored_linear_midpoint" or footer["source_sha256"]!=hashlib.sha256(source).hexdigest():
            raise RuntimeError("RGBE completion evidence")
        path.write_bytes(source[:-1]);run(*command,good=False)
        cases.append({"format":"RGBE","footer":footer})
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps({"passed":True,"worker_sha256":digest,"cases":cases},indent=2)+"\n",encoding="utf-8")
    print(json.dumps({"passed":True,"cases":len(cases)}))


if __name__=="__main__":
    main()
