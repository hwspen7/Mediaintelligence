"""Independent labeled audio-pair gate for a completed disk review database."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import csv
import json
from pathlib import Path
import sqlite3
from intelligence.audio_intelligence.scale_audio_review import require, sha
from validation.image_precision.verify_image_corpus import metrics

def evaluate(db,root,manifest):
    require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete review")
    require(db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()==(str(root),),"Wrong library")
    seen=set()
    digests={}
    buckets={}
    def bucket(key):
        return buckets.setdefault(key,dict(tp=0,tn=0,fp=0,fn=0,positive=0,retrieved=0))
    with manifest.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        require(set(reader.fieldnames or [])=={"left","right","relation","stratum","left_sha256","right_sha256"},"Invalid label columns")
        for row in reader:
            require(len(seen)<1000000 and row["relation"] in ("copy","unrelated") and row["stratum"] not in ("","all"),"Invalid label")
            ids=[]
            for side in ("left","right"):
                p=(root/row[side]).resolve(strict=True)
                require(p.is_relative_to(root) and p.is_file(),"Outside corpus")
                if p not in digests:digests[p]=sha(p)
                require(digests[p]==row[side+"_sha256"],"Label digest mismatch")
                record=db.execute("SELECT id FROM file WHERE path=? AND sha=?",(p.relative_to(root).as_posix(),digests[p])).fetchone()
                require(record is not None,"Missing corpus member")
                ids.append(record[0])
            a,b=sorted(ids)
            require(a!=b and (a,b) not in seen,"Duplicate or self label")
            require(row["relation"]=="copy" or row["left_sha256"]!=row["right_sha256"],"Identical content labeled unrelated")
            seen.add((a,b))
            candidate=db.execute("SELECT 1 FROM candidate WHERE a=? AND b=?",(a,b)).fetchone() is not None
            predicted=db.execute("SELECT 1 FROM edge WHERE a=? AND b=?",(a,b)).fetchone() is not None
            truth=row["relation"]=="copy"
            for scope in ("all",row["stratum"]):
                counts=bucket(scope)
                counts[("tp" if predicted else "fn") if truth else ("fp" if predicted else "tn")]+=1
                counts["positive"]+=int(truth)
                counts["retrieved"]+=int(truth and candidate)
    require(all(sha(p)==v for p,v in digests.items()),"Corpus changed")
    stats={}
    for scope,c in buckets.items():
        stats[scope]=dict(metrics(c),candidate_recall=c["retrieved"]/max(1,c["positive"]),labels=sum(c[k] for k in ("tp","tn","fp","fn")))
    c=buckets.get("all",{})
    s=stats.get("all",{})
    passed=(len(set(digests.values()))>=1000 and c.get("positive",0)>=1000 and c.get("tn",0)+c.get("fp",0)>=1000
            and all(s.get(k,0)>=.95 for k in ("precision","recall","f1")) and s.get("candidate_recall",0)>=.98)
    return {"passed":passed,"pairs":len(seen),"distinct_content_digests":len(set(digests.values())),"strata":stats}
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("database","dataset","pairs","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--provenance",required=True)
    a=p.parse_args()
    root=a.dataset.resolve(strict=True)
    out=a.output.resolve()
    dbpath=a.database.resolve(strict=True)
    require(not out.exists() and not out.is_relative_to(root) and not dbpath.is_relative_to(root),"Unsafe evidence")
    hashes=sha(a.pairs),sha(dbpath)
    with closing(sqlite3.connect(dbpath.as_uri()+"?mode=ro",uri=True)) as db:
        result=evaluate(db,root,a.pairs)
    require(hashes==(sha(a.pairs),sha(dbpath)),"Evidence changed")
    result.update(provenance=a.provenance,manifest_sha256=hashes[0],database_sha256=hashes[1])
    with out.open("x",encoding="utf-8") as stream:
        json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps(result))
    if not result["passed"]:raise SystemExit("Independent audio accuracy gates failed")
if __name__=="__main__":
    main()
