"""Validate keeper recommendations against independently annotated preferences.

No fitting against acceptance data. Left/right/tie labels are human/external
preferences among whole-copy variants, not inferred from pixels or bitrates.
Abstention is recorded separately and cannot inflate the coverage gate.
"""
import argparse
import csv
import json
from pathlib import Path
import subprocess
from quality_keeper_review import assess, choose
from scale_library_review import digest, require

def evaluate(rows):
    counts={"decisive":0,"correct":0,"wrong":0,"abstained":0,"ties":0,"tie_wrong":0}
    for preferred,prediction in rows:
        require(preferred in ("left","right","tie") and prediction in ("left","right",None),"Invalid preference")
        if preferred=="tie":
            counts["ties"]+=1
            counts["tie_wrong"]+=int(prediction is not None)
        else:
            counts["decisive"]+=1
            counts["abstained"]+=int(prediction is None)
            counts["correct"]+=int(prediction==preferred)
            counts["wrong"]+=int(prediction is not None and prediction!=preferred)
    answered=counts["correct"]+counts["wrong"]
    return dict(counts,precision=counts["correct"]/max(1,answered),
        coverage=answered/max(1,counts["decisive"]),tie_false_preference=counts["tie_wrong"]/max(1,counts["ties"]))

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("dataset","pairs","cli","workspace","image-worker","video-worker","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--provenance",required=True)
    a=p.parse_args()
    root=a.dataset.resolve(strict=True);ws=a.workspace.resolve(strict=True)
    out=a.output.resolve()
    require(not out.exists() and not out.is_relative_to(root) and not ws.is_relative_to(root) and
            not root.is_relative_to(ws),"Unsafe evidence destination")
    workers={m:(x.resolve(strict=True),digest(x)) for m,x in (("image",a.image_worker),("video",a.video_worker))}
    manifest=digest(a.pairs)
    seen=set();observations={};labels={"image":[],"video":[]};strata={}
    with a.pairs.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        require(set(reader.fieldnames or [])=={"left","right","left_sha256","right_sha256","media","preferred","stratum"},"Invalid quality labels")
        for row in reader:
            media=row["media"]
            require(len(seen)<100000 and media in labels and row["preferred"] in ("left","right","tie") and row["stratum"].strip(),"Invalid quality label")
            sources=[]
            measurements=[]
            for side in ("left","right"):
                path=(root/row[side]).resolve(strict=True)
                sha=row[side+"_sha256"]
                require(path.is_relative_to(root) and path.is_file() and digest(path)==sha,"Invalid quality corpus identity")
                sources.append(path)
                key=(path,media)
                if key not in observations:
                    worker,worker_sha=workers[media]
                    proc=subprocess.run([str(a.cli),media+"-quality-appcontainer",str(ws),str(worker),str(worker.stat().st_size),
                        worker_sha,str(path)],capture_output=True,timeout=600)
                    require(proc.returncode==0,proc.stderr.decode("utf-8",errors="replace")[-4000:])
                    observations[key]=(sha,assess(json.loads(proc.stdout),media))
                require(observations[key][0]==sha and digest(path)==sha,"Quality corpus changed")
                measurements.append({"id":side,"quality":observations[key][1]})
            pair=tuple(sorted(sources))
            require(pair[0]!=pair[1] and pair not in seen,"Duplicate or self quality label")
            require(row["left_sha256"]!=row["right_sha256"] or row["preferred"]=="tie","Identical bytes have inconsistent quality preference")
            seen.add(pair)
            result=(row["preferred"],choose(measurements))
            labels[media].append(result)
            strata.setdefault((media,row["stratum"]),[]).append(result)
    results={m:evaluate(rows) for m,rows in labels.items()}
    for m,r in results.items():
        unique=len({sha for (_,media),(sha,_) in observations.items() if media==m})
        r["distinct_digests"]=unique
        r["passed"]=bool(unique>=200 and r["decisive"]>=200 and r["ties"]>=50 and r["precision"]>=.95
                         and r["coverage"]>=.80 and r["tie_false_preference"]<=.05)
    require(digest(a.pairs)==manifest and all(digest(p)==sha for (p,_),(sha,_) in observations.items()),"Quality evidence changed")
    require(all(digest(w)==sha for w,sha in workers.values()),"Worker changed")
    result={"passed":all(r["passed"] for r in results.values()),"provenance":a.provenance,
        "manifest_sha256":manifest,"media":results,"strata":{m+":"+s:evaluate(rows) for (m,s),rows in strata.items()},
        "scope":"keeper_preference_not_perceptual_MOS"}
    with out.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps(result))
    if not result["passed"]:raise SystemExit("Independent quality preference gate failed")
if __name__=="__main__":
    main()
