"""Independent, digest-bound audio acceptance. Missing datasets never pass.

Manifest labels must be supplied independently of this engine. This runner
evaluates actual semantic inference, PCM references and persistent retrieval.
It does not attest that operator-supplied provenance or ratings are truthful.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from collections import Counter
from contextlib import closing
import json
import math
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
import traceback
import unicodedata
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import digest,require,read_pcm
from intelligence.audio_intelligence.audio_reference_quality import channel_metrics
from intelligence.audio_intelligence.audio_semantics import infer,verify_model

def checked(root,entry):
    path=(root/entry["path"]).resolve(strict=True)
    require(path.is_relative_to(root) and path.is_file() and digest(path)==entry["sha256"],"Input identity mismatch")
    return path

def edit_distance(a,b):
    require(len(a)*len(b)<=4_000_000,"Transcript edit budget")
    prev=list(range(len(b)+1))
    for i,x in enumerate(a,1):
        curr=[i]
        for j,y in enumerate(b,1):curr.append(min(curr[-1]+1,prev[j]+1,prev[j-1]+(x!=y)))
        prev=curr
    return prev[-1]

def tokens(s,unit):
    s=unicodedata.normalize("NFKC",s).casefold()
    s="".join(c if unicodedata.category(c)[0] in ("L","N","M") else " " for c in s)
    return s.split() if unit=="word" else list("".join(s.split()))

def prf(tp,fp,fn):
    p=tp/max(1,tp+fp);r=tp/max(1,tp+fn)
    return {"precision":p,"recall":r,"f1":2*p*r/max(1e-15,p+r)}

def macro_classification(rows):
    labels=set().union(*(t for t,_ in rows),*(p for _,p in rows))
    require(labels and len(labels)<=10000,"Invalid classification label space")
    metrics={}
    for name in sorted(labels):
        tp=sum(name in t and name in p for t,p in rows)
        fp=sum(name not in t and name in p for t,p in rows)
        fn=sum(name in t and name not in p for t,p in rows)
        metrics[name]=prf(tp,fp,fn)|{"support":tp+fn}
    return {"macro_f1":float(np.mean([v["f1"] for v in metrics.values()])),
        "per_class":metrics,"exact_set_accuracy":sum(t==p for t,p in rows)/len(rows)}

def group_summary(values):
    require(len(values)>0,"Empty metric evidence")
    groups={}
    for key,val in values:groups.setdefault(key,[]).append(float(val))
    means=np.asarray([np.mean(v) for v in groups.values()])
    rng=np.random.default_rng(619)
    boot=[np.mean(means[rng.integers(0,len(means),len(means))]) for _ in range(300)]
    return {"groups":len(groups),"mean":float(means.mean()),"lower95":float(np.quantile(boot,.025)),
        "upper95":float(np.quantile(boot,.975))}

def si_sdr(a,b):
    a=np.asarray(a,dtype=np.float64).reshape(-1);b=np.asarray(b,dtype=np.float64).reshape(-1)
    require(a.shape==b.shape and a.size>=8000 and np.isfinite(a).all() and np.isfinite(b).all(),"Unregistered waveform")
    a=a-a.mean();b=b-b.mean();energy=float(a@a)
    require(energy>1e-8 and float(b@b)>1e-8,"Silent source/candidate")
    s=a*(float(a@b)/energy);e=b-s
    return float(10*np.log10((float(s@s)+1e-12)/(float(e@e)+1e-12)))

def semantic(root,stage,task):
    model=Path(stage["model"]).resolve(strict=True);manifest=Path(stage["model_manifest"]).resolve(strict=True)
    sha=stage["model_manifest_sha256"];data=verify_model(model,manifest,sha)
    require(data["task"]==("asr" if task=="asr" else "classification"),"Wrong semantic task")
    rows=stage["rows"];require(100<=len(rows)<=10000,"Independent semantic sample count")
    groups=set();seen=set();errors=[];pairs=[];total_tokens=0;total_edits=0;coverage=[]
    for row in rows:
        path=checked(root,row["source"]);group=row["content_id"]
        require(isinstance(group,str) and group.strip() and row["source"]["sha256"] not in seen,"Duplicate semantic media")
        groups.add(group);seen.add(row["source"]["sha256"])
        observed=infer(model,manifest,sha,path)
        windows=observed["windows"];good=[w for w in windows if w["status"]=="candidate"]
        coverage.append((group,sum(w["end"]-w["start"] for w in good)/max(observed["input_seconds"],1e-9)))
        if task=="asr":
            unit=row.get("unit","word");require(unit in ("word","character"),"Transcript unit")
            # A stage must use a single metric; multilingual corpora can run
            # separate stages with independently declared tokenization.
            require(unit==stage.get("unit","word"),"Mixed transcript units")
            truth=tokens(row["transcript"],unit);pred=tokens(" ".join(w["text"] for w in good),unit)
            require(truth and not any(w.get("token_budget_reached") for w in good),"Empty label or truncated ASR")
            d=edit_distance(truth,pred);errors.append((group,d/len(truth)));total_tokens+=len(truth);total_edits+=d
        else:
            truth=set(row["labels"]);pred=set().union(*(set(w["positive_labels"]) for w in good)) if good else set()
            require(truth and all(isinstance(v,str) and v for v in truth),"Invalid class labels")
            pairs.append((truth,pred))
        require(digest(path)==row["source"]["sha256"],"Semantic source changed")
    require(len(groups)>=30,"Independent semantic content groups")
    cov=group_summary(coverage)
    if task=="asr":
        metric=group_summary(errors);overall=total_edits/total_tokens
        return {"passed":overall<=.15 and metric["upper95"]<=.20 and cov["mean"]>=.95,
            "unit":stage.get("unit","word"),"error_rate":overall,"group_error":metric,"coverage":cov,
            "model_manifest_sha256":sha,"samples":len(rows)}
    metric=macro_classification(pairs)
    return {"passed":metric["macro_f1"]>=.80 and min(v["support"] for v in metric["per_class"].values())>=10
        and cov["mean"]>=.95,"samples":len(rows),"groups":len(groups),"coverage":cov,
        "model_manifest_sha256":sha,**metric}

def restoration(root,stage):
    rows=stage["rows"];require(50<=len(rows)<=10000,"Independent restoration sample count")
    gains=[];prefs=[];seen=set()
    for row in rows:
        group=row["content_id"];require(isinstance(group,str) and group.strip(),"Missing content group")
        # All three waveforms must already be registered, independently
        # prepared and immutable. Output evidence links the actual derivative.
        paths=[checked(root,row[k]) for k in ("clean","degraded","restored")]
        require(row["degraded"]["sha256"] not in seen,"Duplicate restoration source");seen.add(row["degraded"]["sha256"])
        evidence=checked(root,row["processing_report"]);record=json.loads(evidence.read_text(encoding="utf-8"))
        require(record["complete"] and record["source_sha256"]==row["degraded"]["sha256"] and
            record["output_sha256"]==row["restored"]["sha256"],"Unbound restoration derivative")
        samples=[read_pcm(p) for p in paths];require(len({r for _,r in samples})==1 and len({x.shape for x,_ in samples})==1,"Unregistered restoration")
        a,b,c=[x for x,_ in samples]
        # Scale-invariant metric and an independent human preference gate.
        gains.append((group,si_sdr(a,c)-si_sdr(a,b)))
        votes=row["listener_votes"];require(isinstance(votes,list) and len(votes)>=5 and
            all(v in ("restored","degraded","tie") for v in votes),"Independent listener votes required")
        prefs.append((group,sum(1 if v=="restored" else .5 if v=="tie" else 0 for v in votes)/len(votes)))
        require(all(digest(p)==row[k]["sha256"] for p,k in zip(paths,("clean","degraded","restored"))),"Restoration evidence changed")
    g=group_summary(gains);p=group_summary(prefs)
    return {"passed":g["groups"]>=30 and g["mean"]>=3 and g["lower95"]>0 and p["lower95"]>=.65,
        "si_sdri_db":g,"listener_preference":p,"samples":len(rows)}

def separation(root,stage):
    rows=stage["rows"];require(30<=len(rows)<=10000,"Independent stem sample count")
    values={};seen=set()
    for row in rows:
        source=checked(root,row["mixture"]);evidence=checked(root,row["processing_report"])
        data=json.loads(evidence.read_text(encoding="utf-8"))
        require(data["complete"] and data["source_sha256"]==row["mixture"]["sha256"] and
            data["model_sha256"]==stage["model_sha256"],"Stem inference identity")
        require(row["mixture"]["sha256"] not in seen,"Duplicate stem mixture");seen.add(row["mixture"]["sha256"])
        mix,rate=read_pcm(source)
        actual={v["name"]:v["sha256"] for v in data["components"]}
        require(set(row["stems"])==set(stage["stem_names"]),"Incomplete reference stem set")
        for name,pair in row["stems"].items():
            ref=checked(root,pair["reference"]);est=checked(root,pair["estimate"])
            require(actual.get(name)==pair["estimate"]["sha256"],"Unbound estimated stem")
            a,ra=read_pcm(ref);b,rb=read_pcm(est)
            require(ra==rb==rate and a.shape==b.shape==mix.shape,"Unregistered stem")
            # Per-channel metrics retain stereo differences.
            score=np.mean([si_sdr(a[:,c],b[:,c])-si_sdr(a[:,c],mix[:,c]) for c in range(a.shape[1])])
            values.setdefault(name,[]).append((row["content_id"],score))
    results={k:group_summary(v) for k,v in values.items()}
    return {"passed":bool(results) and all(v["groups"]>=30 and v["mean"]>=4 and v["lower95"]>0 for v in results.values()),
        "si_sdri_db_by_stem":results,"samples":len(rows)}

def polyphonic(root,stage):
    database=checked(root,stage["database"]);rows=stage["rows"]
    require(400<=len(rows)<=100000,"Independent polyphonic pairs")
    counts=Counter();seen=set();groups=set();loc=0;emitted=0;labeled=0
    with closing(sqlite3.connect(database.as_uri()+"?mode=ro&immutable=1",uri=True)) as db:
        require(db.execute("PRAGMA integrity_check").fetchone()==("ok",) and
            db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete audio index")
        lib=Path(db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()[0]).resolve(strict=True)
        require(lib.is_relative_to(root),"Library outside corpus")
        for row in rows:
            ids=[]
            for k in ("source","target"):
                path=checked(root,row[k]);require(path.is_relative_to(lib),"File outside index")
                match=db.execute("SELECT id FROM file WHERE path=? AND sha=?",(path.relative_to(lib).as_posix(),row[k]["sha256"])).fetchone()
                require(match is not None,"Missing indexed file");ids.append(match[0])
            a,b=sorted(ids);require(a<b and (a,b) not in seen,"Duplicate pair");seen.add((a,b));groups.add(row["content_id"])
            labels=row["segments"];require(isinstance(labels,list) and len(labels)<=128,"Invalid polyphonic intervals")
            positive=bool(labels);counts["positive" if positive else "negative"]+=1
            candidate=db.execute("SELECT 1 FROM poly_candidate WHERE a=? AND b=?",(a,b)).fetchone()
            if positive and candidate:counts["retrieved"]+=1
            hit=db.execute("SELECT evidence FROM poly_edge WHERE a=? AND b=?",(a,b)).fetchone()
            evidence=json.loads(hit[0])["forward" if ids[0]==a else "backward"] if hit else None
            verified=bool(evidence and evidence["verified"]);counts["tp" if positive and verified else "fn" if positive else "fp" if verified else "tn"]+=1
            prediction=evidence["segments"] if verified else []
            labeled+=len(labels);emitted+=len(prediction)
            owner={}
            def iou(x,y):
                return max(0,min(x[1],y[1])-max(x[0],y[0]))/max(1e-9,max(x[1],y[1])-min(x[0],y[0]))
            graph=[]
            for label in labels:
                require(all(len(label[k])==2 and 0<=label[k][0]<label[k][1] for k in ("source","target")),"Invalid interval")
                graph.append([i for i,p in enumerate(prediction) if all(iou(label[k],(p[k+"_first"]*.016,(p[k+"_last"]+1)*.016))>=.75 for k in ("source","target"))])
            def augment(i,visited):
                for j in graph[i]:
                    if j in visited:continue
                    visited.add(j)
                    if j not in owner or augment(owner[j],visited):owner[j]=i;return True
                return False
            for i in range(len(graph)):augment(i,set())
            loc+=len(owner)
    require(digest(database)==stage["database"]["sha256"],"Index changed")
    metric=prf(counts["tp"],counts["fp"],counts["fn"]);local=prf(loc,emitted-loc,labeled-loc)
    recall=counts["retrieved"]/max(1,counts["positive"])
    return {"passed":counts["positive"]>=200 and counts["negative"]>=200 and len(groups)>=50 and
        min(metric.values())>=.95 and min(local.values())>=.90 and recall>=.98,
        "pair":metric,"localization":local,"retrieval_recall":recall,"counts":dict(counts),"groups":len(groups)}

def scale(root,stage):
    database=checked(root,stage["database"])
    with closing(sqlite3.connect(database.as_uri()+"?mode=ro&immutable=1",uri=True)) as db:
        require(db.execute("PRAGMA integrity_check").fetchone()==("ok",),"Corrupt scale database")
        meta=dict(db.execute("SELECT key,value FROM metadata"));summary=json.loads(meta["summary"])
        lib=Path(meta["library"]).resolve(strict=True);require(lib.is_relative_to(root) and meta["status"]=="complete","Wrong scale library")
        count=0;formats=Counter()
        for path,sha in db.execute("SELECT path,sha FROM file"):
            checked(lib,{"path":path,"sha256":sha});count+=1;formats[Path(path).suffix.lower()]+=1
        require(count==summary["files"] and summary["complete"],"Incomplete scale inventory")
        unique=db.execute("SELECT count(DISTINCT sha) FROM file").fetchone()[0]
    require(digest(database)==stage["database"]["sha256"],"Scale evidence changed")
    return {"passed":count>=100000 and unique>=50000 and len(formats)>=3,
        "files":count,"distinct_contents":unique,"formats":dict(formats),"scope":"real_index_identity_and_scale_not_throughput"}

def mos(root,stage):
    # Reuse the existing calibrated model trainer instead of accepting
    # externally supplied accuracy numbers.
    from intelligence.audio_intelligence.audio_mos_calibration import fit,measure_one,DOMAINS
    import csv
    artifact=checked(root,stage["labels"])
    cli=Path(stage["cli"]).resolve(strict=True);worker=Path(stage["worker"]).resolve(strict=True)
    ws=Path(stage["workspace"]).resolve(strict=True)
    require(not ws.is_relative_to(root) and not root.is_relative_to(ws) and
        digest(cli)==stage["cli_sha256"] and digest(worker)==stage["worker_sha256"] and
        stage["rating_protocol"].strip(),"MOS native asset identity and protocol")
    rows=[]
    with artifact.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        require(set(reader.fieldnames or [])=={"path","sha256","domain","content_id","split","mos","rating_count","stratum"},"Invalid MOS labels")
        for row in reader:
            require(len(rows)<100000,"MOS corpus budget")
            source=checked(root,row)
            feature=measure_one(cli,worker,ws,source)
            require(digest(source)==row["sha256"],"MOS input changed")
            rows.append({k:row[k] for k in ("sha256","domain","content_id","split","stratum")}|
                {"mos":float(row["mos"]),"rating_count":int(row["rating_count"]),"features":feature.tolist()})
    models=fit(rows)
    require(digest(artifact)==stage["labels"]["sha256"] and digest(cli)==stage["cli_sha256"] and
        digest(worker)==stage["worker_sha256"],"MOS dependencies changed")
    return {"passed":set(models)==set(DOMAINS) and all(v["qualified"] for v in models.values()),"domains":models}

STAGES={"asr":lambda root,s:semantic(root,s,"asr"),"events":lambda root,s:semantic(root,s,"classification"),
    "genre":lambda root,s:semantic(root,s,"classification"),"separation":separation,
    "restoration":restoration,"polyphonic":polyphonic,"scale":scale,"mos":mos}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("root","manifest","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--manifest-sha256",required=True);p.add_argument("--trusted-corpus",action="store_true",required=True)
    a=p.parse_args();root=a.root.resolve(strict=True)
    require(not a.output.exists() and not a.output.resolve().is_relative_to(root) and
        a.manifest.stat().st_size<=128*1024**2 and digest(a.manifest)==a.manifest_sha256,"Production manifest identity")
    manifest=json.loads(a.manifest.read_text(encoding="utf-8"))
    require(manifest["schema"]==1 and manifest["provenance"].strip(),"Independent provenance")
    report={"schema":1,"scope":"audio_production_evidence","manifest_sha256":a.manifest_sha256,"stages":{}}
    for name,fn in STAGES.items():
        stage=manifest.get("stages",{}).get(name)
        if stage is None:report["stages"][name]={"status":"not_supplied"};continue
        try:
            require(stage["independent_evidence_attested"] is True and stage["provenance"].strip(),"Independent stage provenance required")
            result=fn(root,stage);report["stages"][name]={"status":"passed" if result["passed"] else "failed","evidence":result}
        except Exception as exc:report["stages"][name]={"status":"failed","error":str(exc),"traceback":traceback.format_exc()}
        print(name,report["stages"][name]["status"],flush=True)
    require(digest(a.manifest)==a.manifest_sha256,"Manifest changed")
    report["audio_production_passed"]=all(v["status"]=="passed" for v in report["stages"].values())
    report["release_passed"]=False
    with a.output.open("x",encoding="utf-8") as f:json.dump(report,f,indent=2,allow_nan=False)
    if not report["audio_production_passed"]:raise SystemExit(1)
if __name__=="__main__":main()
