"""No-reference audio MOS calibration on independent human ratings.

The fitted model uses native isolated PCM/channel quality and spectral
fingerprints. This is a trainable statistical estimator, not a pretrained
speech or music MOS model. Unsupported domains and evidence abstain.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import csv
import json
import math
from pathlib import Path
import subprocess
import numpy as np
from intelligence.audio_intelligence.audio_edit_review import observe,load_native,digest,require
from intelligence.perceptual_quality.quality_mos_calibration import labels,fit_domain,scores

DOMAINS=("audio_speech","audio_music","audio_general")
FEATURES=("log_rate","channels","log_seconds","rms","peak","clip","informative_fraction",
          "mean_channel_rms","min_channel_rms","max_channel_peak","max_abs_dc","mean_difference_rms",
          "max_channel_clip","mean_quiet_fraction","mean_block_range","cancellation_ratio",
          "mean_abs_cross_correlation","spectral_centroid","spectral_spread","spectral_entropy",
          "spectral_flux","peak_change_fraction","low_band_fraction","upper_band_fraction")

def feature_vector(report,fingerprint):
    require(report["review_only"] is True,"Invalid native audio quality")
    a=report["audio"];c=report["channel_quality"];ch=c["channels"]
    require(1<=a["channels"]<=8 and len(ch)==a["channels"] and a["decoded_seconds"]>=2 and
        c["frames"]>0 and 8000<=a["rate"]<=192000,"Invalid audio geometry")
    p,s=load_native(fingerprint)
    active=p>0
    require(int(active.sum())>=64 and active.mean()>=.1,"Insufficient mono spectral evidence")
    x=s[active].astype(np.float64)**2
    x/=x.sum(1,keepdims=True)
    bins=(np.arange(32)+.5)/32
    centroid=x@bins
    spread=np.sqrt(np.sum(x*(bins-centroid[:,None])**2,axis=1))
    entropy=-np.sum(x*np.log(np.maximum(x,1e-15)),axis=1)/math.log(32)
    adjacent=active[:-1]&active[1:]
    require(adjacent.sum()>=32,"Insufficient spectral transitions")
    flux=np.linalg.norm(np.diff(s.astype(np.float64),axis=0)[adjacent],axis=1)
    corr=np.asarray(c["correlation"],dtype=np.float64)
    require(corr.shape==(len(ch),len(ch)) and np.all(np.isfinite(corr)) and np.max(np.abs(corr))<=1,
        "Invalid channel correlation")
    cross=np.abs(corr[np.triu_indices(len(ch),1)])
    v=np.array([math.log(a["rate"]),a["channels"],math.log1p(a["decoded_seconds"]),a["pcm_rms"],
        a["pcm_peak"],a["pcm_clipped_fraction"],a["informative_fraction"],
        np.mean([q["rms"] for q in ch]),min(q["rms"] for q in ch),max(q["peak"] for q in ch),
        max(abs(q["dc"]) for q in ch),np.mean([q["difference_rms"] for q in ch]),
        max(q["clipped_fraction"] for q in ch),np.mean([q["quiet_fraction"] for q in ch]),
        np.mean([q["block_rms_max"]-q["block_rms_min"] for q in ch]),c["cancellation_ratio"],
        cross.mean() if len(cross) else 0.,centroid.mean(),spread.mean(),entropy.mean(),
        flux.mean(),np.mean(np.abs(np.diff(p.astype(np.int32))[adjacent])>2),
        x[:,:4].sum(1).mean(),x[:,16:].sum(1).mean()],dtype=np.float64)
    require(v.shape==(len(FEATURES),) and np.all(np.isfinite(v)) and np.all((v>=0)&(v<=100)),"Invalid audio MOS features")
    return v

def measure_one(cli,worker,workspace,path):
    before=digest(path);worker_sha=digest(worker)
    proc=subprocess.run([str(cli),"audio-quality-appcontainer",str(workspace),str(worker),
        str(worker.stat().st_size),worker_sha,str(path)],capture_output=True,timeout=600)
    require(proc.returncode==0,proc.stderr.decode(errors="replace")[-5000:])
    fp=observe(cli,workspace,worker,path)
    require(fp["source_sha256"]==before==digest(path) and digest(worker)==worker_sha,"Audio evidence changed")
    return feature_vector(json.loads(proc.stdout),fp)

def fit(rows):
    labels(rows,FEATURES,DOMAINS)
    require(rows,"Empty subjective audio corpus")
    return {d:fit_domain([x for x in rows if x["domain"]==d],FEATURES,DOMAINS)
        for d in sorted({x["domain"] for x in rows})}

def predict(vector,domain,model):
    require(model["features"]==list(FEATURES) and model["evidence_kind"]=="subjective_audio_corpus_user_attested","Wrong audio model")
    m=model["domains"].get(domain)
    if not m or not m["qualified"]:return {"score":None,"reason":"unqualified_domain"}
    require(not set(m["curve_content_groups"])&set(m["interval_content_groups"]),"Calibration leakage")
    p,valid=scores(np.asarray(vector,dtype=np.float64)[None,:],m,FEATURES)
    if not valid[0]:return {"score":None,"reason":"outside_training_support"}
    score=float(p[0]);radius=m["radius"]
    return {"score":score,"lower":max(0,score-radius),"upper":min(100,score+radius),"domain":domain,
        "scope":"corpus_calibrated_audio_mos_estimate"}

def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest="command",required=True)
    m=sub.add_parser("train")
    for k in ("dataset","labels","cli","worker","workspace","output"):m.add_argument("--"+k,type=Path,required=True)
    m.add_argument("--provenance",required=True);m.add_argument("--rating-protocol",required=True)
    v=sub.add_parser("predict")
    for k in ("source","cli","worker","workspace","model","output"):v.add_argument("--"+k,type=Path,required=True)
    v.add_argument("--model-sha256",required=True);v.add_argument("--domain",choices=DOMAINS,required=True)
    a=p.parse_args();require(not a.output.exists(),"Evidence exists")
    if a.command=="train":
        root=a.dataset.resolve(strict=True);ws=a.workspace.resolve(strict=True)
        require(a.provenance.strip() and a.rating_protocol.strip() and not a.output.resolve().is_relative_to(root)
            and not ws.is_relative_to(root) and not root.is_relative_to(ws),"Unsafe subjective audio training policy")
        dependencies={p:digest(p) for p in (a.labels,a.cli,a.worker)}
        rows=[]
        with a.labels.open(encoding="utf-8-sig",newline="") as stream:
            reader=csv.DictReader(stream)
            require(set(reader.fieldnames or [])=={"path","sha256","domain","content_id","split","mos","rating_count","stratum"},"Invalid audio labels")
            for row in reader:
                require(len(rows)<100000,"Audio MOS corpus budget")
                source=(root/row["path"]).resolve(strict=True)
                require(source.is_relative_to(root) and digest(source)==row["sha256"],"Audio label identity")
                features=measure_one(a.cli,a.worker,ws,source)
                require(digest(source)==row["sha256"],"Audio training source changed")
                rows.append({k:row[k] for k in ("sha256","domain","content_id","split","stratum")}|
                    {"mos":float(row["mos"]),"rating_count":int(row["rating_count"]),"features":features.tolist()})
        models=fit(rows)
        require(all(digest(p)==sha for p,sha in dependencies.items()),"Audio training dependencies changed")
        result={"schema":1,"evidence_kind":"subjective_audio_corpus_user_attested","features":list(FEATURES),
            "provenance":a.provenance,"rating_protocol":a.rating_protocol,"labels_sha256":dependencies[a.labels],
            "qualified":all(x["qualified"] for x in models.values()),"domains":models}
    else:
        require(digest(a.model)==a.model_sha256,"Audio model identity")
        model=json.loads(a.model.read_text(encoding="utf-8"))
        require(model["schema"]==1 and model["qualified"],"Unqualified audio model")
        result=predict(measure_one(a.cli,a.worker,a.workspace,a.source),a.domain,model)
        require(digest(a.model)==a.model_sha256,"Audio model changed")
    with a.output.open("x",encoding="utf-8") as out:json.dump(result,out,indent=2,allow_nan=False)
    if a.command=="train" and not result["qualified"]:raise SystemExit(1)
if __name__=="__main__":main()
