"""Content-disjoint no-reference MOS training, calibration and held-out validation.

Ratings must be independent human opinion scores on a 0..100, higher-is-better
scale. This module does not fabricate a model or treat synthetic labels as
production evidence. Domains are separately trained; unsupported data abstains.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import subprocess
import numpy as np
from intelligence.perceptual_quality.quality_reference_review import digest,require

BASE=("log_pixels","clip","contrast","log_edge","blur","blur_support","noise","grid","ringing")
SCALE=("blur","blur_support","noise","weak_grid","ringing","edge")
FEATURES=BASE+tuple(f"nss_{i}" for i in range(6))+tuple(f"scale_{s}_{k}" for s in (2,4) for k in SCALE)+(
    "p90_blur","p90_noise","p90_grid","regular_cadence","gap_fraction","hold_fraction","interval_jitter")
DOMAINS=("image","video_sdr","video_pq","video_hlg")
SPLITS=("train","calibration","test")

def feature_vector(report,media):
    require(report.get("review_only") is True and media in ("image","video"),"Invalid native quality report")
    w,h=report["width"],report["height"]
    require(type(w) is int and type(h) is int and 32<=min(w,h)<=max(w,h)<=8192,"Invalid MOS geometry")
    q=report["quality"] if media=="image" else report
    p=q["perceptual"]
    contrast=q["luma_stddev"] if media=="image" else q["mean_luma_stddev"]
    require(p["blur_support"]>=.002 and p["noise_samples"]>=64,"Insufficient texture for calibrated MOS")
    vector=[math.log(w*h),q["clipped_fraction"],contrast,math.log1p(100*q["edge_energy"]),
            p["blur_reblur"],p["blur_support"],p["haar_noise_mad"],p["weak_grid"],p["ringing_proxy"]]
    nss=report["natural_statistics"];require(len(nss)==6,"Missing natural statistics");vector.extend(nss)
    pyramid=report["quality_pyramid"]
    require(isinstance(pyramid,list) and len(pyramid)==2,"Native quality pyramid required")
    for row,factor in zip(pyramid,(2,4)):
        require(row["factor"]==factor and row["width"]==(w+factor-1)//factor and
                row["height"]==(h+factor-1)//factor,"Invalid pyramid geometry")
        vector.extend(row[k] if k!="edge" else math.log1p(100*row[k]) for k in SCALE)
    if media=="image":
        vector.extend([p["blur_reblur"],p["haar_noise_mad"],p["weak_grid"],0,0,0,0]);domain="image"
    else:
        require(report["quality_scope"]=="all_decoded_visible_frames","Complete native frame quality required")
        cadence=report["frame_cadence"];t=report["temporal_quality"];n=report["sample_count"]
        require(type(n) is int and n>=1 and cadence["frames"]==n and cadence["intervals"]==n-1 and
                type(cadence["regular_cadence_supported"]) is bool,"Incomplete cadence evidence")
        require(all(type(cadence[k]) is int and 0<=cadence[k]<=n-1 for k in
                    ("long_gap_candidates","bracketed_hold_transitions")),"Invalid cadence counts")
        interval=cadence["median_interval_ms"]
        vector.extend([t["p90_blur"],t["p90_noise"],t["p90_weak_grid"],float(cadence["regular_cadence_supported"]),
            cadence["long_gap_candidates"]/max(1,n-1),cadence["bracketed_hold_transitions"]/max(1,n-1),
            min(1,cadence["jitter_mad_ms"]/max(1,interval))])
        domain={0:"video_sdr",1:"video_sdr",2:"video_pq",3:"video_hlg"}[report["color_profile"]]
    x=np.asarray(vector,dtype=np.float64)
    require(x.shape==(len(FEATURES),) and np.all(np.isfinite(x)) and np.all((x>=0)&(x<=100)),"Invalid MOS features")
    return domain,x

def labels(rows,features=FEATURES,domains=DOMAINS):
    seen=set();groups={}
    for r in rows:
        sha=r["sha256"];group=r["content_id"];split=r["split"];domain=r["domain"]
        require(isinstance(sha,str) and len(sha)==64 and not set(sha)-set("0123456789abcdef") and sha not in seen,
                "Duplicate or invalid media identity")
        require(isinstance(group,str) and group.strip()==group and group and split in SPLITS and domain in domains,
                "Invalid content split")
        require(groups.get(group,split)==split,"Content leakage across splits")
        groups[group]=split;seen.add(sha)
        require(type(r["rating_count"]) is int and r["rating_count"]>=5 and
                math.isfinite(r["mos"]) and 0<=r["mos"]<=100 and str(r["stratum"]).strip(),"Invalid subjective label")
        x=np.asarray(r["features"],dtype=np.float64)
        require(x.shape==(len(features),) and np.all(np.isfinite(x)) and np.all((x>=0)&(x<=100)),"Invalid feature row")
    return groups

def rank(x):
    order=np.argsort(x,kind="stable");out=np.empty(len(x),dtype=np.float64);i=0
    while i<len(x):
        j=i+1
        while j<len(x) and x[order[j]]==x[order[i]]:j+=1
        out[order[i:j]]=(i+j-1)/2
        i=j
    return out

def corr(x,y):
    a=np.asarray(x,dtype=np.float64);b=np.asarray(y,dtype=np.float64)
    a=a-a.mean();b=b-b.mean();d=np.linalg.norm(a)*np.linalg.norm(b)
    return float(np.clip(np.dot(a,b)/d,-1,1)) if d>1e-12 else 0.

def isotonic(raw,y,weights):
    order=np.argsort(raw,kind="stable");blocks=[]
    for i in order:
        x=float(raw[i]);w=float(weights[i]);v=float(y[i])*w
        if blocks and x==blocks[-1][1]:
            a,b,s,t=blocks.pop();blocks.append((a,b,s+w,t+v))
        else:blocks.append((x,x,w,v))
        while len(blocks)>1 and blocks[-2][3]/blocks[-2][2]>blocks[-1][3]/blocks[-1][2]:
            a,b,w,v=blocks.pop();c,d,z,u=blocks.pop();blocks.append((c,b,w+z,v+u))
    points=[];values=[]
    for a,b,w,v in blocks:
        points.append((a+b)/2);values.append(v/w)
    require(len(points)>=2 and values[-1]-values[0]>=10,"Degenerate MOS calibration")
    return np.asarray(points),np.asarray(values)

def group_weights(rows):
    _,ids,counts=np.unique([r["content_id"] for r in rows],return_inverse=True,return_counts=True)
    w=1/counts[ids];return w/w.sum()

def matrix(rows):
    return np.asarray([r["features"] for r in rows],dtype=np.float64),np.asarray([r["mos"] for r in rows],dtype=np.float64)

def design(z):
    return np.column_stack((np.ones(len(z)),z,np.tanh(z)))

def scores(x,model,features=FEATURES):
    mu=np.asarray(model["mean"]);scale=np.asarray(model["scale"]);low=np.asarray(model["support_low"]);high=np.asarray(model["support_high"])
    require(all(a.shape==(len(features),) and np.all(np.isfinite(a)) for a in (mu,scale,low,high)) and
            np.all(scale>0) and np.all(low<=high),"Invalid model support")
    w=np.asarray(model["weights"]);px=np.asarray(model["isotonic_x"]);py=np.asarray(model["isotonic_y"])
    require(w.shape==(1+2*len(features),) and np.all(np.isfinite(w)) and px.ndim==py.ndim==1 and
            len(px)==len(py) and len(px)>=2 and np.all(np.isfinite(px)) and np.all(np.isfinite(py)) and
            np.all(np.diff(px)>0) and np.all(np.diff(py)>=0) and np.min(py)>=0 and np.max(py)<=100,"Invalid calibrated model")
    valid=np.all((x>=low)&(x<=high),axis=1)
    pred=np.interp(design((x-mu)/scale)@w,px,py)
    return pred,valid

def metrics(y,p,valid,radius):
    x=y[valid];v=p[valid]
    if not len(x):return {"coverage":0.,"srcc":0.,"plcc":0.,"mae":100.,"interval_coverage":0.}
    return {"coverage":float(valid.mean()),"srcc":corr(rank(x),rank(v)),"plcc":corr(x,v),
            "mae":float(np.mean(np.abs(x-v))),"interval_coverage":float(np.mean(np.abs(x-v)<=radius))}

def grouped_bootstrap(rows,y,p,valid,radius):
    groups={}
    for i,r in enumerate(rows):groups.setdefault(r["content_id"],[]).append(i)
    ids=list(groups.values());rng=np.random.default_rng(1937);values=[]
    for _ in range(300):
        k=np.concatenate([ids[i] for i in rng.integers(len(ids),size=len(ids))])
        values.append(metrics(y[k],p[k],valid[k],radius))
    return {key:[float(np.quantile([r[key] for r in values],.025)),
                 float(np.quantile([r[key] for r in values],.975))] for key in values[0]}

def fit_domain(rows,features=FEATURES,domains=DOMAINS):
    labels(rows,features,domains)
    subsets={s:[r for r in rows if r["split"]==s] for s in SPLITS}
    for split,n,g in (("train",200,30),("calibration",200,40),("test",200,30)):
        subset=subsets[split]
        require(len(subset)>=n and len({r["content_id"] for r in subset})>=g,"Insufficient independent "+split+" ratings")
    train,cal,test=(subsets[s] for s in SPLITS)
    x,y=matrix(train);z,v=matrix(cal);u,t=matrix(test)
    require(all(np.ptp(a)>=40 for a in (y,v,t)),"Insufficient MOS impairment range")
    w=group_weights(train);mu=np.sum(w[:,None]*x,axis=0);scale=np.maximum(np.sqrt(np.sum(w[:,None]*(x-mu)**2,axis=0)),.005)
    d=design((x-mu)/scale)
    regular=np.eye(d.shape[1])*.025;regular[0,0]=0
    weights=np.linalg.solve((d.T*w)@d+regular,d.T@(w*y))
    raw=design((z-mu)/scale)@weights
    low=x.min(0)-.15*scale;high=x.max(0)+.15*scale
    in_cal=np.all((z>=low)&(z<=high),axis=1)
    require(np.mean(in_cal)>=.9,"Calibration outside training support")
    # Fit the monotone curve and calibrate its prediction interval on
    # disjoint content groups. In-sample isotonic residuals systematically
    # underestimate uncertainty, even when held-out rank accuracy is high.
    groups=sorted({row["content_id"] for row in cal},key=lambda g:hashlib.sha256(g.encode()).digest())
    curve_groups=set(groups[::2])
    curve=in_cal & np.asarray([row["content_id"] in curve_groups for row in cal])
    interval=in_cal & ~np.asarray([row["content_id"] in curve_groups for row in cal])
    require(len({row["content_id"] for row,keep in zip(cal,curve) if keep})>=20 and
            len({row["content_id"] for row,keep in zip(cal,interval) if keep})>=20 and
            int(curve.sum())>=50 and int(interval.sum())>=50,"Insufficient disjoint curve/interval calibration")
    selected=[row for row,keep in zip(cal,curve) if keep]
    px,py=isotonic(raw[curve],v[curve],group_weights(selected))
    pred=np.interp(raw,px,py)
    residual={}
    for row,e,ok in zip(cal,np.abs(pred-v),interval):
        if ok:residual[row["content_id"]]=max(residual.get(row["content_id"],0.),float(e))
    require(len(residual)>=20,"Insufficient calibration content support")
    ordered=sorted(residual.values());radius=ordered[min(len(ordered)-1,math.ceil(.9*(len(ordered)+1))-1)]
    model={"mean":mu.tolist(),"scale":scale.tolist(),"support_low":low.tolist(),"support_high":high.tolist(),
           "weights":weights.tolist(),"isotonic_x":px.tolist(),"isotonic_y":py.tolist(),"radius":radius,
           "curve_content_groups":sorted(curve_groups),"interval_content_groups":sorted(residual)}
    result,valid=scores(u,model,features);m=metrics(t,result,valid,radius)
    ci=grouped_bootstrap(test,t,result,valid,radius)
    strata={}
    for s in sorted({r["stratum"] for r in test}):
        k=np.array([r["stratum"]==s for r in test])
        stats=metrics(t[k],result[k],valid[k],radius)
        stats.update(count=int(k.sum()),content_groups=len({r["content_id"] for r,keep in zip(test,k) if keep}))
        stats["passed"]=stats["count"]>=30 and stats["content_groups"]>=10 and stats["coverage"]>=.8 and stats["mae"]<=15 and stats["srcc"]>=.65
        strata[s]=stats
    passed=(m["coverage"]>=.9 and m["srcc"]>=.8 and m["plcc"]>=.8 and m["mae"]<=10 and radius<=20 and
            m["interval_coverage"]>=.85 and ci["srcc"][0]>=.7 and ci["plcc"][0]>=.7 and ci["mae"][1]<=12 and
            all(s["passed"] for s in strata.values()))
    model.update(qualified=bool(passed),heldout_metrics=m,content_bootstrap_ci=ci,strata=strata,
                 counts={s:{"samples":len(v),"content_groups":len({r["content_id"] for r in v})} for s,v in subsets.items()})
    return model

def load_model(path,sha):
    require(digest(path)==sha,"MOS model digest mismatch")
    m=json.loads(Path(path).read_text(encoding="utf-8"))
    require(m["schema"]==1 and m["features"]==list(FEATURES) and m["evidence_kind"]=="subjective_corpus_user_attested" and
            m["qualified"] is True and m["domains"],"No qualified MOS model")
    for domain,model in m["domains"].items():
        require(domain in DOMAINS and model["qualified"] is True and 0<=model["radius"]<=20,"Invalid MOS domain")
        curve=set(model["curve_content_groups"]);interval=set(model["interval_content_groups"])
        require(len(curve)>=20 and len(interval)>=20 and not curve&interval,"Overlapping or missing interval calibration groups")
        scores(np.zeros((1,len(FEATURES))),model)
    return m

def predict(report,media,model):
    try:domain,x=feature_vector(report,media)
    except (ValueError,KeyError,TypeError):return {"score":None,"reason":"missing_or_unsupported_native_evidence"}
    m=model["domains"].get(domain)
    if not m or not m["qualified"]:return {"score":None,"reason":"unqualified_domain"}
    score,valid=scores(x[None,:],m)
    if not valid[0]:return {"score":None,"reason":"outside_training_support"}
    p=float(score[0]);radius=m["radius"]
    return {"score":p,"lower":max(0,p-radius),"upper":min(100,p+radius),"domain":domain,
            "scope":"corpus_calibrated_mos_estimate","interval_scope":"content_group_calibration_not_universal_confidence"}

def measure(a):
    root=a.dataset.resolve(strict=True);ws=a.workspace.resolve(strict=True)
    cli=a.cli.resolve(strict=True);workers={"image":a.image_worker.resolve(strict=True),"video":a.video_worker.resolve(strict=True)}
    output=a.output.resolve()
    require(not output.exists() and not output.is_relative_to(root) and not ws.is_relative_to(root) and
            not root.is_relative_to(ws),"Unsafe MOS evidence destination")
    identities={x:digest(x) for x in [cli,*workers.values(),a.labels]}
    result=[]
    with a.labels.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        require(set(reader.fieldnames or [])=={"path","sha256","media","content_id","split","mos","rating_count","stratum"},"Invalid MOS CSV")
        for row in reader:
            require(len(result)<100000 and row["media"] in workers,"Invalid MOS dataset row")
            path=(root/row["path"]).resolve(strict=True)
            require(path.is_relative_to(root) and path.is_file() and digest(path)==row["sha256"],"MOS source digest mismatch")
            worker=workers[row["media"]]
            command="image-quality-appcontainer" if row["media"]=="image" else "video-quality-all-frames-appcontainer"
            proc=subprocess.run([str(cli),command,str(ws),str(worker),str(worker.stat().st_size),identities[worker],str(path)],
                                capture_output=True,timeout=600)
            require(proc.returncode==0,proc.stderr.decode(errors="replace")[-4000:])
            domain,x=feature_vector(json.loads(proc.stdout),row["media"])
            require(digest(path)==row["sha256"],"MOS source changed")
            result.append({"sha256":row["sha256"],"content_id":row["content_id"],"split":row["split"],
                           "domain":domain,"stratum":row["stratum"],"mos":float(row["mos"]),
                           "rating_count":int(row["rating_count"]),"features":x.tolist()})
    labels(result)
    require(result and all(digest(x)==sha for x,sha in identities.items()),"MOS measurement dependencies changed")
    report={"schema":1,"features":list(FEATURES),"evidence_kind":"subjective_corpus_user_attested",
            "provenance":a.provenance,"rating_protocol":a.rating_protocol,
            "input_sha256":{str(x):sha for x,sha in identities.items()},"rows":result}
    return report

def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest="command",required=True)
    m=sub.add_parser("measure")
    for name in ("dataset","labels","workspace","cli","image-worker","video-worker","output"):
        m.add_argument("--"+name,type=Path,required=True)
    m.add_argument("--provenance",required=True);m.add_argument("--rating-protocol",required=True)
    t=sub.add_parser("fit");t.add_argument("--measurements",type=Path,required=True)
    t.add_argument("--output",type=Path,required=True)
    a=p.parse_args()
    require(not a.output.exists(),"Evidence exists")
    if a.command=="measure":
        require(a.provenance.strip() and a.rating_protocol.strip(),"Subjective corpus provenance required")
        report=measure(a)
    else:
        sha=digest(a.measurements);data=json.loads(a.measurements.read_text(encoding="utf-8"))
        require(data["schema"]==1 and data["features"]==list(FEATURES) and
                data["evidence_kind"]=="subjective_corpus_user_attested" and data["provenance"].strip() and
                data["rating_protocol"].strip(),"Invalid measurement corpus")
        rows=data["rows"];labels(rows);require(rows,"Empty subjective corpus")
        domains={d:fit_domain([r for r in rows if r["domain"]==d]) for d in sorted({r["domain"] for r in rows})}
        require(digest(a.measurements)==sha,"Subjective measurements changed")
        report={"schema":1,"features":list(FEATURES),"evidence_kind":data["evidence_kind"],
                "provenance":data["provenance"],"rating_protocol":data["rating_protocol"],"measurements_sha256":sha,
                "qualified":all(x["qualified"] for x in domains.values()),"domains":domains}
    with a.output.open("x",encoding="utf-8") as stream:json.dump(report,stream,indent=2,allow_nan=False)
    print(json.dumps({"output":str(a.output),"qualified":report.get("qualified")}))
    if a.command=="fit" and not report["qualified"]:raise SystemExit(1)

if __name__=="__main__":main()
