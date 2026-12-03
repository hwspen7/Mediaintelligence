"""Independent transformed audio retrieval/verification gate on a disk review.

Pairs must be labeled without using this engine. Source/target intervals are
in seconds and may be reordered. 'unrelated' has no segments. All intervals
are checked in both directions for localized recall, not merely an edge.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import json
import math
from pathlib import Path
import sqlite3
from intelligence.audio_intelligence.audio_edit_review import digest,require,HOP

STRATA=("tempo","pitch","linked_rate","reorder","noise","mix","unrelated")

def iou(a,b):
    common=max(0,min(a[1],b[1])-max(a[0],b[0]))
    return common/max(1e-9,max(a[1],b[1])-min(a[0],b[0]))

def match_segments(labels,prediction):
    # Bipartite maximum cardinality matching under localization constraints.
    edges=[]
    for truth in labels:
        row=[]
        for j,pred in enumerate(prediction):
            s=(pred["source_first"]*HOP,(pred["source_last"]+1)*HOP)
            t=(pred["target_first"]*HOP,(pred["target_last"]+1)*HOP)
            if iou(truth["source"],s)>=.75 and iou(truth["target"],t)>=.75 and \
                    abs(pred["rate"]/truth["rate"]-1)<=.08 and abs(pred["pitch"]/truth["pitch"]-1)<=.05:row.append(j)
        edges.append(row)
    owner={}
    def add(i,seen):
        for j in edges[i]:
            if j in seen:continue
            seen.add(j)
            if j not in owner or add(owner[j],seen):
                owner[j]=i;return True
        return False
    for i in range(len(labels)):add(i,set())
    return len(owner)

def evaluate(db,root,rows):
    require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",) and
        db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()==(str(root),),"Wrong or incomplete review")
    require(db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='edit_edge'").fetchone(),"Complex audio index not run")
    counts={k:dict(tp=0,fp=0,tn=0,fn=0,retrieved=0,labels=0,segments=0,localized=0,emitted=0,groups=set()) for k in ("all",*STRATA)}
    seen=set();hashes={}
    for row in rows:
        stratum=row["stratum"];group=row["content_id"]
        require(stratum in STRATA and isinstance(group,str) and group.strip(),"Invalid audio label stratum")
        ids=[]
        for key in ("source","target"):
            path=(root/row[key]).resolve(strict=True)
            require(path.is_relative_to(root) and path.is_file(),"Outside audio corpus")
            sha=hashes.setdefault(path,digest(path))
            require(sha==row[key+"_sha256"],"Audio label digest mismatch")
            found=db.execute("SELECT id FROM file WHERE path=? AND sha=?",(path.relative_to(root).as_posix(),sha)).fetchone()
            require(found is not None,"Missing corpus file");ids.append(found[0])
        a,b=sorted(ids);require(a!=b and (a,b) not in seen,"Duplicate labeled audio pair");seen.add((a,b))
        labels=row["segments"];truth=stratum!="unrelated"
        require(isinstance(labels,list) and bool(labels)==truth and len(labels)<=128,"Invalid segment annotations")
        for label in labels:
            for key in ("source","target"):
                lo,hi=label[key];require(math.isfinite(lo) and math.isfinite(hi) and 0<=lo<hi,"Invalid interval")
            require(.5<=label["rate"]<=2 and .7<=label["pitch"]<=1.42,"Outside declared transform domain")
        candidate=db.execute("SELECT 1 FROM edit_candidate WHERE a=? AND b=?",(a,b)).fetchone()
        raw=db.execute("SELECT evidence FROM edit_edge WHERE a=? AND b=?",(a,b)).fetchone()
        result=json.loads(raw[0])["forward" if ids[0]==a else "backward"] if raw else None
        predicted=bool(result and result["verified"] and not result["ambiguous"] and not result["search_incomplete"])
        predictions=result["segments"] if predicted else []
        localized=match_segments(labels,predictions)
        for key in ("all",stratum):
            c=counts[key];c["labels"]+=1;c["groups"].add(group)
            c["retrieved"]+=int(bool(candidate) and truth);c["segments"]+=len(labels);c["localized"]+=localized;c["emitted"]+=len(predictions)
            c["tp" if truth and predicted else "fn" if truth else "fp" if predicted else "tn"]+=1
    require(all(digest(p)==s for p,s in hashes.items()),"Audio corpus changed")
    result={}
    for k,c in counts.items():
        tp,fp,tn,fn=(c[x] for x in ("tp","fp","tn","fn"))
        precision=tp/max(1,tp+fp);recall=tp/max(1,tp+fn)
        result[k]={**{x:v for x,v in c.items() if x!="groups"},"content_groups":len(c["groups"]),
            "precision":precision,"recall":recall,"f1":2*precision*recall/max(1e-12,precision+recall),
            "candidate_recall":c["retrieved"]/max(1,tp+fn),"false_positive_rate":fp/max(1,tn+fp),
            "localization_recall":c["localized"]/max(1,c["segments"]),"localization_precision":c["localized"]/max(1,c["emitted"])}
    all_=result["all"]
    passed=(len(set(hashes.values()))>=1000 and all_["tp"]+all_["fn"]>=1000 and all_["tn"]+all_["fp"]>=1000 and
        all(all_[k]>=.95 for k in ("precision","recall","f1","localization_recall","localization_precision")) and
        all_["candidate_recall"]>=.98 and all_["false_positive_rate"]<=.02 and
        all(result[k]["labels"]>=100 and result[k]["content_groups"]>=30 and result[k]["recall"]>=.9 and
            result[k]["localization_recall"]>=.9 for k in STRATA if k!="unrelated"))
    return {"passed":passed,"strata":result,"pairs":len(seen),"distinct_files":len(set(hashes.values()))}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("database","dataset","manifest","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--provenance",required=True)
    a=p.parse_args();root=a.dataset.resolve(strict=True);dbpath=a.database.resolve(strict=True)
    require(a.provenance.strip() and not a.output.exists() and not a.output.resolve().is_relative_to(root),"Unsafe independent audio evidence")
    before=[digest(x) for x in (dbpath,a.manifest)]
    rows=json.loads(a.manifest.read_text(encoding="utf-8"));require(isinstance(rows,list) and len(rows)<=1000000,"Invalid audio manifest")
    with closing(sqlite3.connect(dbpath.as_uri()+"?mode=ro",uri=True)) as db:result=evaluate(db,root,rows)
    require(before==[digest(x) for x in (dbpath,a.manifest)],"Audio evidence changed")
    result.update(provenance=a.provenance,database_sha256=before[0],manifest_sha256=before[1])
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"passed":result["passed"],"report":str(a.output)}))
    if not result["passed"]:raise SystemExit(1)
if __name__=="__main__":main()
