"""Independent, read-only pair classification benchmark for native image matching.

CSV columns: left,right,positive,stratum,left_sha256,right_sha256.
Paths are relative to --dataset; labels must originate outside this engine.
This is a pair benchmark, not full-corpus retrieval mAP or DISC21 leaderboard AP.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import time


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def metrics(counts):
    tp, fp, tn, fn = (counts[k] for k in ("tp", "fp", "tn", "fn"))
    p = tp / (tp + fp) if tp + fp else 0.
    r = tp / (tp + fn) if tp + fn else 0.
    return dict(counts, precision=p, recall=r, f1=2*p*r/(p+r) if p+r else 0.,
                false_positive_rate=fp/(fp+tn) if fp+tn else 0.)


def run(command):
    result = subprocess.run(list(map(str, command)), capture_output=True, text=True,
                            encoding="utf-8", errors="replace", timeout=180)
    if result.returncode:
        raise RuntimeError(f"Native image command failed: {result.stderr[-2000:]}")
    return result.stdout.strip()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("cli", "worker", "dataset", "pairs", "scratch", "output"):
        p.add_argument("--"+key, required=True, type=Path)
    p.add_argument("--provenance", required=True)
    p.add_argument("--isolation", choices=("restricted", "appcontainer"), default="appcontainer")
    args = p.parse_args()
    if os.name != "nt":
        p.error("Native Windows required")
    dataset, cli, worker, pairs, scratch = (x.resolve(strict=True) for x in
        (args.dataset, args.cli, args.worker, args.pairs, args.scratch))
    output = args.output.resolve()
    if output.exists() or scratch.is_relative_to(dataset) or output.is_relative_to(dataset):
        p.error("Use new evidence and a scratch directory outside the read-only dataset")
    before = {}
    seen = set()
    rows = []
    manifest_hash = digest(pairs)
    with pairs.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        if set(reader.fieldnames or ()) != {"left","right","positive","stratum","left_sha256","right_sha256"}:
            p.error("Unexpected labeled pair schema")
        for row in reader:
            if len(rows) >= 100000:
                p.error("Pair budget exceeded")
            if row["positive"] not in ("0","1") or not row["stratum"].strip():
                p.error("Invalid independent label")
            paths = []
            for side in ("left","right"):
                path = (dataset / row[side]).resolve(strict=True)
                expected = row[side+"_sha256"].lower()
                if not path.is_relative_to(dataset) or not path.is_file():
                    p.error("Path outside corpus")
                if path not in before:
                    before[path] = digest(path)
                if before[path] != expected:
                    p.error("Corpus digest mismatch")
                paths.append(path)
            key = tuple(sorted(paths))
            if paths[0] == paths[1] or key in seen:
                p.error("Self or repeated pair is not independent evidence")
            if row["positive"] == "0" and before[paths[0]] == before[paths[1]]:
                p.error("Byte-identical pair labeled negative")
            seen.add(key)
            rows.append((*paths, row["positive"] == "1", row["stratum"]))
    positive = sum(r[2] for r in rows)
    if positive < 1000 or len(rows)-positive < 1000 or len(before)<1000:
        p.error("Large-corpus gate requires >=1000 positive, >=1000 negative and >=1000 distinct paths")
    if len({before[path] for path in before})<1000:
        p.error("Corpus requires >=1000 distinct byte digests")
    threshold = .97
    counts = dict.fromkeys(("tp","fp","tn","fn"),0)
    strata = {}
    observations = []
    artifact = digest(worker)
    cli_hash = digest(cli)
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="real-image-corpus-",dir=scratch) as temp:
        workspace = Path(temp)/"workspace"
        run([cli,"workspace-init",workspace])
        command = [cli,"image-compare"+("-appcontainer" if args.isolation=="appcontainer" else ""),
                   workspace,worker,worker.stat().st_size,artifact]
        for index,(a,b,label,stratum) in enumerate(rows):
            fields = run([*command,a,b]).split()
            if len(fields)!=6:
                raise RuntimeError("Unexpected native image response")
            score=float(fields[0])
            if not math.isfinite(score) or not 0<=score<=1:
                raise RuntimeError("Invalid score")
            predicted=score>=threshold
            key=("tp" if predicted else "fn") if label else ("fp" if predicted else "tn")
            counts[key]+=1
            strata.setdefault(stratum,dict.fromkeys(counts,0))[key]+=1
            observations.append({"left":a.relative_to(dataset).as_posix(),
                "right":b.relative_to(dataset).as_posix(),"positive":label,
                "stratum":stratum,"score":score})
            if (index+1)%100==0:
                print(f"Evaluated {index+1}/{len(rows)} pairs",flush=True)
    if digest(pairs)!=manifest_hash or digest(cli)!=cli_hash or digest(worker)!=artifact or any(
        digest(path)!=expected for path,expected in before.items()):
        raise RuntimeError("Input or executable changed during benchmark")
    overall=metrics(counts)
    per_stratum={k:metrics(v) for k,v in strata.items()}
    passed=all(overall[k]>=.95 for k in ("precision","recall","f1"))
    report={"dataset_provenance":args.provenance,"manifest_sha256":manifest_hash,
            "isolation":args.isolation,"threshold":threshold,"minimum_metric":.95,
            "pairs":len(rows),"distinct_files":len(before),"cli_sha256":cli_hash,
            "worker_sha256":artifact,"overall":overall,"strata":per_stratum,
            "observations":observations,"elapsed_seconds":time.monotonic()-started,"passed":passed}
    with output.open("x",encoding="utf-8") as stream:
        json.dump(report,stream,indent=2,allow_nan=False)
    print(json.dumps({k:v for k,v in report.items() if k!="observations"}))
    if not passed:
        raise SystemExit("Independent image accuracy gate failed; inspect the preserved report")


if __name__ == "__main__":
    main()
