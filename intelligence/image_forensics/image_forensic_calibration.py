"""Selective image-origin classifier calibration on independent labeled corpora.

No synthetic fixture is a qualifying dataset. Thresholds are learned on
calibration groups and evaluated only once on separate held-out groups.
Evidence remains domain-specific; no claim of provenance authentication.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
import numpy as np
from intelligence.image_forensics.image_forensics import CLASSES,model_scores
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.image_forensics.image_precision_review import read_image
from intelligence.perceptual_quality.quality_reference_review import digest,require

def lower_bound(k,n):
    if not n:return 0.
    z=1.95996398454;p=k/n
    return float((p+z*z/(2*n)-z*math.sqrt(p*(1-p)/n+z*z/(4*n*n)))/(1+z*z/n))

def decision(row,thresholds):
    if row["view_disagreement"]:return None
    s=np.asarray(row["scores"],float);i=int(np.argmax(s))
    if thresholds[i] is None or s[i]<thresholds[i]:return None
    return CLASSES[i]

def metrics(rows,thresholds):
    pred=[decision(r,thresholds) for r in rows];result={}
    for name in CLASSES:
        # Count independent content groups conservatively: any wrong positive
        # within a group is a failed predicted group. Abstentions cost recall.
        emitted={r["group"] for r,p in zip(rows,pred) if p==name}
        wrong={r["group"] for r,p in zip(rows,pred) if p==name and r["label"]!=name}
        true={r["group"] for r in rows if r["label"]==name}
        recovered={r["group"] for r,p in zip(rows,pred) if p==name and r["label"]==name}
        n=len(emitted);k=n-len(wrong)
        result[name]={"predicted_groups":n,"correct_predicted_groups":k,"truth_groups":len(true),
            "precision_lower95":lower_bound(k,n),"group_recall":len(recovered)/max(1,len(true))}
    coverage=sum(v is not None for v in pred)/len(rows)
    return {"classes":result,"coverage":coverage,"rows":len(rows)}

def fit(rows):
    require(isinstance(rows,list) and 1<=len(rows)<=100000,"Calibration row budget")
    partitions={"calibration":[],"test":[]};groups={};seen=set()
    for r in rows:
        require(r["split"] in partitions and r["label"] in CLASSES and isinstance(r["group"],str) and r["group"].strip()
            and isinstance(r["sha256"],str) and len(r["sha256"])==64 and r["sha256"] not in seen
            and type(r["view_disagreement"]) is bool,"Calibration row")
        seen.add(r["sha256"])
        require(groups.setdefault(r["group"],r["split"])==r["split"],"Content leakage between splits")
        s=np.asarray(r["scores"],float)
        require(s.shape==(4,) and np.isfinite(s).all() and s.min()>=0 and s.max()<=1 and abs(s.sum()-1)<1e-5,"Invalid model scores")
        partitions[r["split"]].append(r)
    for split in partitions.values():
        require(len(split)>=200 and all(len({r["group"] for r in split if r["label"]==name})>=50 for name in CLASSES),
            "At least 50 independent content groups per class per split")
    thresholds=[None]*4
    for i,name in enumerate(CLASSES):
        for cutoff in (.5,.6,.7,.8,.85,.9,.925,.95,.975,.99):
            trial=thresholds.copy();trial[i]=cutoff
            m=metrics(partitions["calibration"],trial)["classes"][name]
            if m["precision_lower95"]>=.90 and m["group_recall"]>=.60:
                thresholds[i]=cutoff;break
    validation=metrics(partitions["test"],thresholds)
    qualified=all(v["precision_lower95"]>=.90 and v["group_recall"]>=.60 for v in validation["classes"].values())
    return {"thresholds":thresholds,"calibration":metrics(partitions["calibration"],thresholds),
        "heldout":validation,"qualified":qualified,"scope":"specific_model_and_attested_corpus_only"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("root","labels","model","manifest","output"):p.add_argument("--"+k,type=Path,required=True)
    for k in ("labels-sha256","model-sha256","manifest-sha256"):p.add_argument("--"+k,required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    a=p.parse_args();root=a.root.resolve(strict=True)
    require(not a.output.exists() and not a.output.resolve().is_relative_to(root) and
        a.labels.stat().st_size<=64*1024**2 and a.manifest.stat().st_size<=65536 and
        digest(a.labels)==a.labels_sha256 and digest(a.manifest)==a.manifest_sha256,"Artifact identity")
    data=json.loads(a.labels.read_text(encoding="utf-8"))
    require(data["independent_evidence_attested"] is True and data["provenance"].strip() and
        data["domain"].strip() and 400<=len(data["rows"])<=100000,"Independent domain corpus required")
    manifest=json.loads(a.manifest.read_text(encoding="utf-8"));session=session_for(a.model,a.model_sha256)
    rows=[]
    for r in data["rows"]:
        path=(root/r["path"]).resolve(strict=True)
        require(path.is_relative_to(root) and digest(path)==r["sha256"],"Corpus identity")
        score=model_scores(read_image(path),session,manifest)
        require(digest(path)==r["sha256"],"Corpus changed")
        rows.append({k:r[k] for k in ("group","label","split","sha256")}|{"scores":score["mean_scores"],"view_disagreement":score["view_disagreement"]})
    e=fit(rows)
    require(digest(a.labels)==a.labels_sha256 and digest(a.manifest)==a.manifest_sha256 and digest(a.model)==a.model_sha256,"Dependency changed")
    e.update(schema=1,model_sha256=a.model_sha256,manifest_sha256=a.manifest_sha256,
        labels_sha256=a.labels_sha256,domain=data["domain"],provenance=data["provenance"],
        independent_evidence_attested=True,mutation_authorized=False,release_passed=False)
    with a.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps({"qualified":e["qualified"],"heldout":e["heldout"]}))
    if not e["qualified"]:raise SystemExit(1)
if __name__=="__main__":main()
