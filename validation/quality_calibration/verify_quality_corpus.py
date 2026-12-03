"""Validate keeper recommendations against independently annotated preferences.

No fitting against acceptance data. Left/right/tie labels are human/external
preferences among whole-copy variants, not inferred from pixels or bitrates.
Abstention is recorded separately and cannot inflate the coverage gate.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import csv
import json
from pathlib import Path
import subprocess
import numpy as np
from intelligence.perceptual_quality.quality_keeper_review import assess, choose
from intelligence.perceptual_quality.quality_calibration import LabelIdentity, load_model
from intelligence.library_intelligence.scale_library_review import digest, require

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

def grouped_intervals(group_rows,replicates=400):
    """Cluster bootstrap over independently labeled content groups."""
    if len(group_rows)<2:return None
    values=[]
    for rows in group_rows.values():
        c=evaluate(rows)
        values.append([c["correct"],c["wrong"],c["abstained"],c["ties"],c["tie_wrong"]])
    data=np.asarray(values,dtype=np.int64)
    rng=np.random.default_rng(20261202)
    results=[]
    for _ in range(replicates):
        correct,wrong,abstained,ties,tie_wrong=data[rng.integers(len(data),size=len(data))].sum(axis=0)
        answered=correct+wrong
        results.append((correct/max(1,answered),answered/max(1,answered+abstained),tie_wrong/max(1,ties)))
    lower,upper=np.quantile(results,[.025,.975],axis=0)
    return {k:{"lower":float(lo),"upper":float(hi)} for k,lo,hi in
            zip(("precision","coverage","tie_false_preference"),lower,upper)}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("dataset","pairs","cli","workspace","image-worker","video-worker","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--provenance",required=True)
    p.add_argument("--measurements",type=Path,help="Write schema-3 labeled native feature measurements for separate development data")
    p.add_argument("--calibration",type=Path)
    p.add_argument("--calibration-sha256")
    a=p.parse_args()
    require(bool(a.provenance.strip()),"Nonempty corpus provenance required")
    cli=a.cli.resolve(strict=True);cli_sha=digest(cli)
    root=a.dataset.resolve(strict=True);ws=a.workspace.resolve(strict=True)
    out=a.output.resolve()
    require(not out.exists() and not out.is_relative_to(root) and not ws.is_relative_to(root) and
            not root.is_relative_to(ws),"Unsafe evidence destination")
    workers={m:(x.resolve(strict=True),digest(x)) for m,x in (("image",a.image_worker),("video",a.video_worker))}
    manifest=digest(a.pairs)
    require(bool(a.calibration)==bool(a.calibration_sha256),"Calibration artifact and SHA required together")
    model=load_model(a.calibration,a.calibration_sha256) if a.calibration else None
    if a.measurements:
        require(not a.measurements.exists() and not a.measurements.resolve().is_relative_to(root),"Unsafe measurement output")
    development_ids=set(model["development_content_ids"]) if model else set()
    development_digests=set(model["development_digests"]) if model else set()
    measured=[]
    seen=set();identity=LabelIdentity();observations={};labels={"image":[],"video":[]};strata={}
    groups={"image":set(),"video":set()};group_rows={"image":{},"video":{}}
    with a.pairs.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        columns={"left","right","left_sha256","right_sha256","media","preferred","stratum"}
        if a.measurements or model:columns.add("content_id")
        require(set(reader.fieldnames or [])==columns,"Invalid quality labels")
        for row in reader:
            media=row["media"]
            require(len(seen)<100000 and media in labels and row["preferred"] in ("left","right","tie") and row["stratum"].strip(),"Invalid quality label")
            if model or a.measurements:
                require(row["content_id"].strip() and row["content_id"] not in development_ids and
                        row["left_sha256"] not in development_digests and row["right_sha256"] not in development_digests,
                        "Development/acceptance content leakage")
            identity.add(row["left_sha256"],row["right_sha256"],row.get("content_id"),row["preferred"])
            if row.get("content_id"):groups[media].add(row["content_id"])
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
                    proc=subprocess.run([str(cli),media+"-quality-appcontainer",str(ws),str(worker),str(worker.stat().st_size),
                        worker_sha,str(path)],capture_output=True,timeout=600)
                    require(proc.returncode==0,proc.stderr.decode("utf-8",errors="replace")[-4000:])
                    observations[key]=(sha,assess(json.loads(proc.stdout),media))
                require(observations[key][0]==sha and digest(path)==sha,"Quality corpus changed")
                measurements.append({"id":side,"quality":observations[key][1]})
            pair=tuple(sorted(sources))
            require(pair[0]!=pair[1] and pair not in seen,"Duplicate or self quality label")
            require(row["left_sha256"]!=row["right_sha256"] or row["preferred"]=="tie","Identical bytes have inconsistent quality preference")
            seen.add(pair)
            result=(row["preferred"],choose(measurements,model,media))
            if a.measurements:measured.append({**{k:row[k] for k in ("content_id","media","preferred","left_sha256","right_sha256")},
                "left":measurements[0]["quality"],"right":measurements[1]["quality"]})
            labels[media].append(result)
            if row.get("content_id"):group_rows[media].setdefault(row["content_id"],[]).append(result)
            strata.setdefault((media,row["stratum"]),[]).append(result)
    results={m:evaluate(rows) for m,rows in labels.items()}
    for m,r in results.items():
        unique=len({sha for (_,media),(sha,_) in observations.items() if media==m})
        r["distinct_digests"]=unique
        r["distinct_content_groups"]=len(groups[m]) if model or a.measurements else None
        r["passed"]=bool(unique>=200 and (not (model or a.measurements) or len(groups[m])>=100) and r["decisive"]>=200 and r["ties"]>=50 and r["precision"]>=.95
                         and r["coverage"]>=.80 and r["tie_false_preference"]<=.05)
        ci=grouped_intervals(group_rows[m]);r["group_bootstrap_95"]=ci
        if model:r["passed"]=bool(r["passed"] and ci and ci["precision"]["lower"]>=.90 and
            ci["coverage"]["lower"]>=.70 and ci["tie_false_preference"]["upper"]<=.10)
    require(digest(a.pairs)==manifest and all(digest(p)==sha for (p,_),(sha,_) in observations.items()),"Quality evidence changed")
    require(digest(cli)==cli_sha and all(digest(w)==sha for w,sha in workers.values()),"CLI or worker changed")
    if a.calibration:require(digest(a.calibration)==a.calibration_sha256,"Calibration changed")
    if a.measurements:
        with a.measurements.open("x",encoding="utf-8") as stream:
            json.dump({"schema":3,"provenance":a.provenance,"manifest_sha256":manifest,"rows":measured},stream,allow_nan=False)
    result={"passed":all(r["passed"] for r in results.values()),"provenance":a.provenance,
        "calibration_sha256":a.calibration_sha256,
        "manifest_sha256":manifest,"cli_sha256":cli_sha,"worker_sha256":{m:s for m,(_,s) in workers.items()},"media":results,"strata":{m+":"+s:evaluate(rows) for (m,s),rows in strata.items()},
        "scope":"keeper_preference_not_perceptual_MOS"}
    with out.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps(result))
    if not result["passed"]:raise SystemExit("Independent quality preference gate failed")
if __name__=="__main__":
    main()
