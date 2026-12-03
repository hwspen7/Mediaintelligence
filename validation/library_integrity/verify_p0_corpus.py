"""Evaluate an independently labeled mixed-media tiled review database.

Full duplicates, partial copies and unrelated content are distinct labels.
No random unannotated video pair is silently called a negative. A report
cannot pass merely because the system retrieves a semantically similar item.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import csv
import json
import math
from pathlib import Path
import sqlite3
from intelligence.library_intelligence.scale_library_review import digest, require, FULL
from validation.image_precision.verify_image_corpus import metrics

SCHEMA={"left","right","media","relation","stratum","left_sha256","right_sha256",
        "left_start_ms","left_end_ms","right_start_ms","right_end_ms"}
IMAGE_COPY={"image_full_candidate","image_photometric_candidate","image_registered_region_candidate",
            "image_local_geometry_candidate","image_projective_candidate","exact"}
VIDEO_COPY={"video_full_candidate","video_segment_candidate","video_complex_edit_candidate","exact"}

def iou(a,b):
    overlap=max(0,min(a[1],b[1])-max(a[0],b[0]))
    return overlap/max(1,max(a[1],b[1])-min(a[0],b[0]))

def intervals(row):
    values=[row[k] for k in ("left_start_ms","left_end_ms","right_start_ms","right_end_ms")]
    if row["media"]=="video" and row["relation"]=="partial":
        require(all(v.isascii() and v.isdecimal() for v in values),"Partial video labels require integer millisecond intervals")
        a,b,c,d=map(int,values)
        require(0<=a<b and 0<=c<d,"Invalid labeled interval")
        return (a,b),(c,d)
    require(not any(values),"Only video partial labels carry intervals")
    return None

def evaluate(db, root, manifest):
    require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete tiled review")
    require(db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()==(str(root),),"Report root mismatch")
    mode=db.execute("SELECT value FROM metadata WHERE key='mode'").fetchone()
    require(mode in (("sparse",),("reference",)),"Unknown retrieval mode")
    seen=set()
    hashes={}
    buckets={}
    kinds={}
    distinct={"image":set(),"video":set()}
    localized={"success":0,"total":0}
    def add(key,truth,prediction,candidate):
        bucket=buckets.setdefault(key,dict(tp=0,fp=0,tn=0,fn=0,retrieved=0,positive=0))
        outcome=("tp" if prediction else "fn") if truth else ("fp" if prediction else "tn")
        bucket[outcome]+=1
        bucket["positive"]+=int(truth)
        bucket["retrieved"]+=int(truth and candidate)
    with manifest.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        require(set(reader.fieldnames or [])==SCHEMA,"Invalid independent P0 manifest columns")
        for row in reader:
            require(len(seen)<1000000 and row["media"] in ("image","video") and
                    row["relation"] in ("full","partial","unrelated") and row["stratum"].strip() and row["stratum"]!="all","Invalid corpus label")
            label_intervals=intervals(row)
            files=[]
            for side in ("left","right"):
                p=(root/row[side]).resolve(strict=True)
                require(p.is_file() and p.is_relative_to(root),"Outside independent corpus")
                rel=p.relative_to(root).as_posix()
                if p not in hashes:
                    hashes[p]=digest(p)
                sha=hashes[p]
                require(sha==row[side+"_sha256"].lower(),"Labeled file SHA mismatch")
                record=db.execute("SELECT id,media,sha FROM file WHERE path=?",(rel,)).fetchone()
                require(record is not None and record[1]==row["media"] and record[2]==sha,"Corpus/report membership mismatch")
                files.append(record)
                distinct[row["media"]].add(sha)
            require(files[0][0]!=files[1][0],"Self label")
            require(row["relation"]=="full" or files[0][2]!=files[1][2],"Identical file labeled as nonfull")
            a,b=sorted((files[0][0],files[1][0]))
            require((a,b) not in seen,"Duplicate or conflicting label")
            seen.add((a,b))
            evidence=db.execute("SELECT kind,evidence FROM edge WHERE a=? AND b=?",(a,b)).fetchone()
            kind=evidence[0] if evidence else "not_retrieved"
            candidate=(db.execute("SELECT 1 FROM candidate WHERE a=? AND b=?",(a,b)).fetchone() is not None
                       if mode==("sparse",) else evidence is not None)
            full=kind in FULL or kind=="exact"
            copy=kind in (IMAGE_COPY if row["media"]=="image" else VIDEO_COPY)
            media=row["media"]
            relation=row["relation"]
            kinds[(media,relation)]=kinds.get((media,relation),0)+1
            for scope in ("all",row["stratum"]):
                add((media,"full",scope),relation=="full",full,candidate)
                add((media,"copy",scope),relation!="unrelated",copy,candidate)
            if label_intervals:
                localized["total"]+=1
                if evidence and copy:
                    ev=json.loads(evidence[1])
                    left_period=ev.get("left_period_ms",ev.get("period_ms",0))
                    right_period=ev.get("right_period_ms",ev.get("period_ms",0))
                    if type(left_period) is int and type(right_period) is int and left_period>0 and right_period>0:
                        expected=label_intervals if files[0][0]==a else label_intervals[::-1]
                        # Native tile orders file paths lexically, not catalog
                        # ordinals. Stored orientation is explicit.
                        if ev.get("catalog_left")!=a:
                            expected=expected[::-1]
                        found=False
                        for seg in ev.get("segments",[]):
                            left=(seg["left_first"]*left_period,(seg["left_last"]+1)*left_period)
                            right=(seg["right_first"]*right_period,(seg["right_last"]+1)*right_period)
                            if iou(left,expected[0])>=.5 and iou(right,expected[1])>=.5:
                                found=True
                                break
                        for name,reverse in (("complex_edit_forward",False),("complex_edit_backward",True)):
                            edit=ev.get(name)
                            if not edit or edit.get("search_incomplete"):continue
                            sp,tp=edit["source_period_ms"],edit["target_period_ms"]
                            for seg in edit["segments"]:
                                source=(seg["source_first"]*sp,(seg["source_last"]+1)*sp)
                                target=(seg["target_first"]*tp,(seg["target_last"]+1)*tp)
                                left,right=(target,source) if reverse else (source,target)
                                if iou(left,expected[0])>=.5 and iou(right,expected[1])>=.5:found=True;break
                        localized["success"]+=int(found)
    reports={}
    passed=True
    for media in ("image","video"):
        # Require meaningful independent samples in every relation, not only
        # a flood of easy negatives. The per-stratum figures remain visible.
        minimums={"full":1000,"partial":200,"unrelated":1000}
        sufficiently_labeled=len(distinct[media])>=1000 and all(kinds.get((media,k),0)>=v for k,v in minimums.items())
        mr={"minimum_labels_met":sufficiently_labeled,"distinct_content_digests":len(distinct[media]),"tasks":{}}
        passed=passed and sufficiently_labeled
        for task in ("full","copy"):
            entries={}
            for (m,t,stratum),counts in sorted(buckets.items()):
                if (m,t)!=(media,task):
                    continue
                stats=metrics(counts)
                stats["candidate_recall"]=counts["retrieved"]/counts["positive"] if counts["positive"] else 0.
                entries[stratum]=stats
            overall=entries.get("all",{})
            ok=all(overall.get(k,0)>=.95 for k in ("precision","recall","f1")) and overall.get("candidate_recall",0)>=.98
            mr["tasks"][task]={"passed":ok,"strata":entries}
            passed=passed and ok
        reports[media]=mr
    localized["recall_iou50"]=localized["success"]/localized["total"] if localized["total"] else 0.
    passed=passed and localized["total"]>=200 and localized["recall_iou50"]>=.90
    require(all(digest(p)==sha for p,sha in hashes.items()),"Labeled media changed during evaluation")
    return {"passed":bool(passed),"pairs":len(seen),"distinct_files":len(hashes),"media":reports,"video_localization":localized,
            "label_counts":{f"{m}:{r}":v for (m,r),v in kinds.items()}}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("database","dataset","pairs","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--provenance",required=True)
    a=p.parse_args()
    root=a.dataset.resolve(strict=True)
    manifest=a.pairs.resolve(strict=True)
    database=a.database.resolve(strict=True)
    out=a.output.resolve()
    require(not out.exists() and not out.is_relative_to(root) and not database.is_relative_to(root),"Unsafe evidence destination")
    before=digest(manifest)
    with closing(sqlite3.connect(database.as_uri()+"?mode=ro",uri=True)) as db:
        report=evaluate(db,root,manifest)
    require(digest(manifest)==before,"Independent manifest changed")
    report.update(provenance=a.provenance,manifest_sha256=before,database_sha256=digest(database))
    with out.open("x",encoding="utf-8") as stream:
        json.dump(report,stream,indent=2,allow_nan=False)
    print(json.dumps({"passed":report["passed"],"pairs":report["pairs"],"report":str(out)}))
    if not report["passed"]:
        raise SystemExit("Independent P0 accuracy gates did not pass")

if __name__=="__main__":
    main()
