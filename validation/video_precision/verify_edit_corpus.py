"""Independent content-bound complex edit accuracy; no fitted thresholds.

Ground truth is supplied by an external annotator, not inferred from the
native matcher. Inclusive sample indices refer to the declared sampling clocks.
An incomplete search never qualifies as a true negative.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from collections import defaultdict

STRATA=("reverse","reuse","rotation","crop","overlay","affine","projective","variable_rate","negative")

def require(ok,message):
    if not ok:raise ValueError(message)

def digest(p):
    with p.open("rb") as f:return hashlib.file_digest(f,"sha256").hexdigest()

def interval_iou(a,b,c,d):
    return max(0,min(b,d)-max(a,c)+1)/(max(b,d)-min(a,c)+1)

def validate_segments(rows,n,m,predicted=False):
    require(isinstance(rows,list) and len(rows)<=4096,"Segment count")
    last=-1
    for s in sorted(rows,key=lambda x:x["target_first"]):
        a,b,c,d=(s[k] for k in ("source_first","source_last","target_first","target_last"))
        require(all(type(v) is int for v in (a,b,c,d)) and 0<=a<=b<n and last<c<=d<m,
                "Invalid or overlapping segment")
        require(type(s["reverse"]) is bool and type(s["spatial_mode"]) is int and 0<=s["spatial_mode"]<=11,
                "Invalid transformation label")
        if predicted:require(type(s["matched"]) is int and 4<=s["matched"]<=min(b-a+1,d-c+1),"Invalid matched count")
        last=d

def match_segments(expected,predicted,threshold=.5):
    # Target intervals are nonoverlapping on each side. At threshold .5
    # each target interval can have only a few candidate neighbours.
    adjacency=[]
    for a in expected:
        neighbours=[]
        for j,b in enumerate(predicted):
            if a["reverse"]!=b["reverse"] or a["spatial_mode"]!=b["spatial_mode"]:continue
            if min(interval_iou(a["source_first"],a["source_last"],b["source_first"],b["source_last"]),
                   interval_iou(a["target_first"],a["target_last"],b["target_first"],b["target_last"]))>=threshold:
                neighbours.append(j)
        adjacency.append(neighbours)
    # Iterative augmenting paths avoid recursion on hostile label manifests.
    owner={}
    for i in range(len(expected)):
        stack=[i];seen={i};parents={};done=False
        while stack and not done:
            x=stack.pop()
            for j in adjacency[x]:
                if j not in owner:
                    owner[j]=x
                    while x!=i:
                        x,j=parents[x];owner[j]=x
                    done=True;break
                nxt=owner[j]
                if nxt not in seen:seen.add(nxt);parents[nxt]=(x,j);stack.append(nxt)
    return len(owner)

def summarize(rows):
    tp=sum(x["tp"] for x in rows);fp=sum(x["fp"] for x in rows);fn=sum(x["fn"] for x in rows)
    positive=sum(x["positive"] for x in rows);negative=len(rows)-positive
    false_negative_pairs=sum(x["positive"] and (x["incomplete"] or x["tp"]==0) for x in rows)
    false_positive_pairs=sum(not x["positive"] and (x["incomplete"] or x["fp"]>0) for x in rows)
    return {"pairs":len(rows),"positive_pairs":positive,"negative_pairs":negative,
            "distinct_source_groups":len({x["source_content_id"] for x in rows}),
            "tp":tp,"fp":fp,"fn":fn,"precision":tp/max(1,tp+fp),"recall":tp/max(1,tp+fn),
            "negative_false_positive_rate":false_positive_pairs/max(1,negative),
            "positive_false_negative_rate":false_negative_pairs/max(1,positive),
            "incomplete":sum(x["incomplete"] for x in rows)}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("dataset","manifest","cli","worker","workspace","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--provenance",required=True)
    a=p.parse_args()
    require(a.provenance.strip(),"Independent provenance required")
    root=a.dataset.resolve(strict=True);ws=a.workspace.resolve(strict=True);out=a.output.resolve()
    require(not out.exists() and not out.is_relative_to(root) and not ws.is_relative_to(root) and not root.is_relative_to(ws),"Unsafe destination")
    require(a.manifest.stat().st_size<=64*1024*1024,"Manifest size")
    cli=a.cli.resolve(strict=True);worker=a.worker.resolve(strict=True)
    hashes={x:digest(x) for x in (cli,worker,a.manifest)}
    seen=set();sources={};groups={};rows=[];strata=defaultdict(list)
    with a.manifest.open(encoding="utf-8-sig") as stream:
        for line in stream:
            require(len(rows)<10000,"Pair budget")
            row=json.loads(line)
            group=row["source_content_id"];stratum=row["stratum"]
            require(isinstance(group,str) and bool(group.strip()) and group==group.strip() and stratum in STRATA,"Invalid source group or stratum")
            periods=[row[k] for k in ("source_period_ms","target_period_ms")]
            require(all(type(v) is int and v in (250,1000,5000) for v in periods),"Invalid sample clocks")
            paths=[];ids=[]
            for side in ("source","target"):
                path=(root/row[side]).resolve(strict=True);sha=row[side+"_sha256"]
                require(path.is_relative_to(root) and path.is_file() and digest(path)==sha,"Invalid media identity")
                require(sources.get(path,sha)==sha,"Changed media")
                sources[path]=sha;paths.append(path);ids.append(sha)
            pair=tuple(sorted(ids))
            require(ids[0]!=ids[1] and pair not in seen,"Duplicate or same-content byte pair")
            require(groups.get(ids[0],group)==group,"Inconsistent source group")
            groups[ids[0]]=group;seen.add(pair)
            expected=row["segments"]
            require(isinstance(expected,list) and bool(expected)==(stratum!="negative"),"Positive/negative mismatch")
            if stratum=="reverse":require(any(s["reverse"] for s in expected),"Missing reverse label")
            if stratum=="rotation":require(any(s["spatial_mode"] in (1,2,3,8) for s in expected),"Missing rotation label")
            if stratum=="crop":require(any(s["spatial_mode"] in (4,5,7) for s in expected),"Missing crop label")
            if stratum=="overlay":require(any(s["spatial_mode"] in (6,11) for s in expected),"Missing overlay label")
            if stratum=="affine":require(any(s["spatial_mode"]==9 for s in expected),"Missing affine label")
            if stratum=="projective":require(any(s["spatial_mode"]==10 for s in expected),"Missing projective label")
            if stratum=="reuse":require(any(max(x["source_first"],y["source_first"])<=min(x["source_last"],y["source_last"])
                for i,x in enumerate(expected) for y in expected[i+1:]),"Missing source reuse")
            proc=subprocess.run([str(cli),"video-edit-review-appcontainer",str(ws),str(worker),
                str(worker.stat().st_size),hashes[worker],*map(str,paths),*map(str,periods)],capture_output=True,timeout=600)
            require(proc.returncode==0,proc.stderr.decode("utf-8",errors="replace")[-2000:])
            result=json.loads(proc.stdout)
            require(result["review_only"] is True and result["mutation_authorized"] is False and
                    [result["source_period_ms"],result["target_period_ms"]]==periods and
                    type(result["search_incomplete"]) is bool,"Invalid native review contract")
            n,m=result["source_samples"],result["target_samples"]
            require(type(n) is int and type(m) is int and 0<n<=32768 and 0<m<=32768,"Invalid sample count")
            validate_segments(expected,n,m)
            observed=result["segments"];validate_segments(observed,n,m,True)
            tp=match_segments(expected,observed)
            record={"source_content_id":group,"stratum":stratum,"positive":bool(expected),
                    "incomplete":result["search_incomplete"],"tp":tp,"fp":len(observed)-tp,"fn":len(expected)-tp}
            rows.append(record);strata[stratum].append(record)
    overall=summarize(rows);by={s:summarize(strata[s]) for s in STRATA}
    for s,v in by.items():
        v["passed"]=bool(v["distinct_source_groups"]>=30 and v["incomplete"]==0 and
            (v["negative_false_positive_rate"]<=.05 if s=="negative" else
             v["precision"]>=.90 and v["recall"]>=.90 and v["positive_false_negative_rate"]<=.10))
    passed=bool(overall["positive_pairs"]>=200 and overall["negative_pairs"]>=200 and
        overall["precision"]>=.95 and overall["recall"]>=.95 and overall["negative_false_positive_rate"]<=.02
        and all(v["passed"] for v in by.values()))
    require(all(digest(p)==s for p,s in hashes.items()) and all(digest(p)==s for p,s in sources.items()),"Evidence changed")
    report={"passed":passed,"provenance":a.provenance,"manifest_sha256":hashes[a.manifest],
            "cli_sha256":hashes[cli],"worker_sha256":hashes[worker],"overall":overall,"strata":by,
            "scope":"independent_sample_index_edit_labels"}
    with out.open("x",encoding="utf-8") as f:json.dump(report,f,indent=2,allow_nan=False)
    print(json.dumps(report))
    if not passed:raise SystemExit("Independent edit accuracy gate failed")

if __name__=="__main__":main()
