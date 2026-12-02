"""Build deterministic pair labels from a locally obtained official DISC21 ground truth.

No data download, no inferred labels from model scores, no modification of the
dataset. Use only under the dataset's license. This is not full ISC retrieval AP.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import csv
import hashlib
from pathlib import Path
import random


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream,"sha256").hexdigest()


def index(directory):
    result={}
    for path in directory.rglob("*"):
        if path.is_file() and path.suffix.lower() in (".jpg",".jpeg",".png"):
            if path.stem in result:
                raise ValueError("Duplicate dataset image ID: "+path.stem)
            result[path.stem]=path.resolve(strict=True)
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ("dataset","queries","references","ground-truth","output"):
        parser.add_argument("--"+key,type=Path,required=True)
    parser.add_argument("--positives",type=int,default=2000)
    parser.add_argument("--seed",type=int,default=20261201)
    args=parser.parse_args()
    root=args.dataset.resolve(strict=True)
    queries=args.queries.resolve(strict=True)
    refs=args.references.resolve(strict=True)
    out=args.output.resolve()
    if not 1000<=args.positives<=20000 or out.is_relative_to(root):
        parser.error("Use >=1000 positives and an output outside the corpus")
    if not queries.is_relative_to(root) or not refs.is_relative_to(root) or queries==refs:
        parser.error("Queries and references must be distinct subdirectories of dataset")
    qidx,ridx=index(queries),index(refs)
    gt={}
    with args.ground_truth.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        if not {"query_id","reference_id"}.issubset(reader.fieldnames or ()):
            parser.error("Expected official query_id,reference_id ground-truth columns")
        for row in reader:
            q,r=row["query_id"].strip(),row["reference_id"].strip()
            if q and r:
                gt.setdefault(q,set()).add(r)
    rng=random.Random(args.seed)
    candidates=[(q,r) for q,rs in sorted(gt.items()) if q in qidx
                for r in sorted(rs) if r in ridx]
    rng.shuffle(candidates)
    positives=[]
    used_q,used_r=set(),set()
    for q,r in candidates:
        if q not in used_q and r not in used_r:
            positives.append((q,r));used_q.add(q);used_r.add(r)
            if len(positives)==args.positives:
                break
    if len(positives)!=args.positives:
        parser.error(f"Only {len(positives)} distinct labeled query/reference pairs available")
    pool=sorted(used_r)
    hashes={}
    def row(q,r,positive,stratum):
        a,b=qidx[q],ridx[r]
        for path in (a,b):
            if not path.is_relative_to(root):
                raise ValueError("Dataset file resolves outside root")
            if path not in hashes:
                hashes[path]=digest(path)
        if not positive and hashes[a]==hashes[b]:
            return None
        return [a.relative_to(root).as_posix(),b.relative_to(root).as_posix(),
                int(positive),stratum,hashes[a],hashes[b]]
    rows=[]
    for q,r in positives:
        rows.append(row(q,r,True,"official_copy"))
        choices=[other for other in pool if other not in gt[q]]
        rng.shuffle(choices)
        negatives=0
        for other in choices:
            result=row(q,other,False,"nonmatching_reference")
            if result is not None:
                rows.append(result);negatives+=1
            if negatives==2:
                break
        if negatives!=2:
            raise ValueError("Could not obtain two distinct nonmatching reference labels")
    rng.shuffle(rows)
    with out.open("x",encoding="utf-8",newline="") as stream:
        writer=csv.writer(stream)
        writer.writerow(["left","right","positive","stratum","left_sha256","right_sha256"])
        writer.writerows(rows)
    print(f"Pairs={len(rows)} positives={len(positives)} manifest_sha256={digest(out)} "
          f"ground_truth_sha256={digest(args.ground_truth)} seed={args.seed}")


if __name__=="__main__":
    main()
