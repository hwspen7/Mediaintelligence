"""Fit a symmetric preference model on disjoint native measurement corpora.

The model is not MOS. Training and calibration are distinct content groups,
then independent release acceptance is required. A model that cannot meet
the calibration precision/coverage/tie gate is never usable for recommendations.
No pickle or executable model formats.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import math
from pathlib import Path
import numpy as np

FEATURES=("log_pixels","blur_reblur","haar_noise_mad","weak_grid","ringing_proxy",
          "clipped_fraction","log_edge","luma_stddev","p90_blur","p90_noise","p90_weak_grid",
          "nss_var_32","nss_kurt_32","nss_corr_32","nss_var_16","nss_kurt_16","nss_corr_16")

def require(ok,message):
    if not ok:raise ValueError(message)

def digest(p):
    with p.open("rb") as stream:return hashlib.file_digest(stream,"sha256").hexdigest()

class LabelIdentity:
    """One unordered byte-identity pair, and one content group per digest."""
    def __init__(self):
        self.pairs=set()
        self.groups={}
    def add(self,left,right,group,preferred):
        require(all(isinstance(x,str) and len(x)==64 and not set(x)-set("0123456789abcdef")
                    for x in (left,right)),"Invalid digest")
        require(preferred in ("left","right","tie"),"Invalid preference")
        require(left!=right or preferred=="tie","Identical bytes have inconsistent preference")
        pair=tuple(sorted((left,right)))
        require(pair not in self.pairs,"Duplicate byte-identity label")
        if group is not None:
            require(isinstance(group,str) and bool(group.strip()) and group==group.strip(),"Invalid content ID")
            require(all(self.groups.get(x,group)==group for x in pair),"Digest assigned to multiple content groups")
            self.groups.update({x:group for x in pair})
        self.pairs.add(pair)

def feature_vector(q):
    p=q["perceptual"]
    t=q.get("temporal_quality",{})
    v=[math.log(q["width"]*q["height"]),p["blur_reblur"],p["haar_noise_mad"],p["weak_grid"],
       p["ringing_proxy"],q["clipped_fraction"],math.log1p(100*q["edge_energy"]),q["luma_stddev"],
       t.get("p90_blur",p["blur_reblur"]),t.get("p90_noise",p["haar_noise_mad"]),
       t.get("p90_weak_grid",p["weak_grid"]),*q["natural_statistics"]]
    require(len(v)==len(FEATURES) and all(math.isfinite(x) and abs(x)<=100 for x in v),"Invalid quality features")
    return np.asarray(v,dtype=np.float64)

def comparable(a,b):
    if abs(a["width"]*b["height"]/(a["height"]*b["width"])-1)>.02:return False
    if a.get("color_profile")!=b.get("color_profile"):return False
    if "duration_estimate_seconds" in a or "duration_estimate_seconds" in b:
        if abs(a.get("duration_estimate_seconds",-100)-b.get("duration_estimate_seconds",100))>1.01:return False
    for q in (a,b):
        p=q["perceptual"]
        if min(q["width"],q["height"])<32 or p["blur_support"]<.002 or p["noise_samples"]<64:return False
    return True

def direction_allowed(a,b,media):
    if not comparable(a,b) or a["width"]<b["width"] or a["height"]<b["height"]:return False
    if a["clipped_fraction"]>b["clipped_fraction"]+.005:return False
    x,y=a["perceptual"],b["perceptual"]
    if x["haar_noise_mad"]>y["haar_noise_mad"]+.015 or x["weak_grid"]>y["weak_grid"]+.08 or x["blur_reblur"]>y["blur_reblur"]+.08:
        return False
    if media=="video":
        t,u=a["temporal_quality"],b["temporal_quality"]
        if any(t[k]>u[k]+.08 for k in ("p90_blur","p90_noise","p90_weak_grid")):return False
    return (x["blur_reblur"]+.04<y["blur_reblur"] or x["haar_noise_mad"]+.005<y["haar_noise_mad"] or
            (x["weak_grid"]+.05<y["weak_grid"] and y["grid_support"]>=.15) or
            a["clipped_fraction"]+.01<b["clipped_fraction"] or x["ringing_proxy"]+.10<y["ringing_proxy"])

def evaluate(scores,labels,threshold):
    decisive=np.asarray(labels)!=0
    predicted=np.where(np.abs(scores)>=threshold,np.sign(scores),0)
    answered=decisive&(predicted!=0)
    correct=int(np.sum(answered&(predicted==labels)))
    n=int(np.sum(answered));d=int(np.sum(decisive));ties=int(np.sum(~decisive))
    return {"decisive":d,"ties":ties,"correct":correct,"answered":n,
            "precision":correct/max(1,n),"coverage":n/max(1,d),
            "tie_false_preference":int(np.sum((~decisive)&(predicted!=0)))/max(1,ties)}

def fit(train,calibration):
    def convert(rows):
        x=[];y=[];eligible=[]
        for r in rows:
            x.append(feature_vector(r["left"])-feature_vector(r["right"]))
            y.append({"left":1,"right":-1,"tie":0}[r["preferred"]])
            eligible.append(comparable(r["left"],r["right"]))
        return np.asarray(x),np.asarray(y),np.asarray(eligible,dtype=bool)
    x,y,e=convert(train)
    z,v,f=convert(calibration)
    require(int(np.sum((y!=0)&e))>=200 and int(np.sum(v!=0))>=200 and int(np.sum(v==0))>=50,
            "Insufficient independent calibration labels")
    keep=(y!=0)&e
    groups=np.asarray([r.get("content_id",str(i)) for i,r in enumerate(train)])[keep]
    x=x[keep];y=y[keep]
    scale=np.maximum(np.sqrt(np.mean(x*x,axis=0)),.01)
    x=x/scale;z=z/scale
    support=np.maximum(1.,np.max(np.abs(x),axis=0)*1.25)
    f &= np.all(np.abs(z)<=support,axis=1)
    require(np.any(y==1) and np.any(y==-1),"Both preference orientations required")
    # No intercept: swapping left/right exactly negates the score.
    weights=np.zeros(x.shape[1])
    for _ in range(100):
        margin=np.clip(y*(x@weights),-50,50)
        p=1/(1+np.exp(margin))
        gradient=-(x.T@(y*p))/len(y)+.05*weights
        hessian=(x.T*(p*(1-p)))@x/len(y)+.05*np.eye(x.shape[1])
        step=np.linalg.solve(hessian,gradient)
        weights-=step
        if np.max(np.abs(step))<1e-9:break
    # Cluster sandwich covariance: correlations among variants of the same
    # content must not be treated as independent evidence.
    margin=np.clip(y*(x@weights),-50,50)
    p=1/(1+np.exp(margin))
    hessian=(x.T*(p*(1-p)))@x+len(y)*.05*np.eye(x.shape[1])
    inv=np.linalg.inv(hessian)
    _,inverse=np.unique(groups,return_inverse=True)
    cluster=np.zeros((int(inverse.max())+1,x.shape[1]))
    np.add.at(cluster,inverse,x*(y*p)[:,None])
    covariance=inv@(cluster.T@cluster)@inv
    covariance=(covariance+covariance.T)*.5
    require(np.all(np.isfinite(covariance)),"Invalid uncertainty covariance")
    raw=z@weights
    standard=np.sqrt(np.maximum(0.,np.einsum("ij,jk,ik->i",z,covariance,z)))
    scores=np.sign(raw)*np.maximum(0.,np.abs(raw)-1.96*standard)
    scores[~f]=0
    for i,r in enumerate(calibration):
        a,b=(r['left'],r['right']) if scores[i]>=0 else (r['right'],r['left'])
        if not direction_allowed(a,b,r['media']):scores[i]=0
    # Search only on the calibration split. Abstention counts against
    # coverage, and ties contribute to their own false-preference gate.
    # Sort once and accumulate at distinct margin values, rather than
    # rescanning the entire corpus at every threshold (O(N log N)).
    order=np.argsort(-np.abs(scores),kind="stable")
    abs_scores=np.abs(scores[order])
    labels=v[order];signed=np.sign(scores[order])
    decisive=int(np.sum(v!=0));ties=int(np.sum(v==0))
    answered=correct=tie_wrong=0
    best=None
    for i,threshold in enumerate(abs_scores):
        if threshold<1e-6:break
        if labels[i]==0:tie_wrong+=1
        else:
            answered+=1
            correct+=int(signed[i]==labels[i])
        if i+1<len(abs_scores) and abs_scores[i+1]==threshold:continue
        result={"decisive":decisive,"ties":ties,"correct":correct,"answered":answered,
                "precision":correct/max(1,answered),"coverage":answered/max(1,decisive),
                "tie_false_preference":tie_wrong/max(1,ties)}
        if result["precision"]>=.95 and result["coverage"]>=.80 and result["tie_false_preference"]<=.05:
            if best is None or (result["coverage"],result["precision"],-result["tie_false_preference"],threshold)>(
                best[1]["coverage"],best[1]["precision"],-best[1]["tie_false_preference"],best[0]):
                best=(float(threshold),result)
    require(best is not None,"Calibration failed precision/coverage/tie gate")
    lower=float(np.max(np.abs(scores)[np.abs(scores)<best[0]],initial=0.))
    threshold=max(1e-6,(lower+best[0])/2)
    require(best[1]==evaluate(scores,v,threshold),"Calibration threshold oracle mismatch")
    return {"weights":weights.tolist(),"scale":scale.tolist(),"threshold":threshold,"calibration":best[1],
            "support":support.tolist(),"covariance":covariance.tolist()}

def read_measurements(path):
    require(path.stat().st_size<=128*1024*1024,"Measurement budget")
    data=json.loads(path.read_text(encoding="utf-8"))
    require(data["schema"]==3 and data["provenance"].strip(),"Invalid measurement schema or provenance")
    require(isinstance(data["rows"],list) and len(data["rows"])<=100000,"Measurement row budget")
    groups=set();digests=set();identity=LabelIdentity();rows={"image":[],"video":[]}
    for r in data["rows"]:
        require(r["media"] in rows and r["content_id"].strip() and r["preferred"] in ("left","right","tie"),"Invalid label")
        ids=(r["left_sha256"],r["right_sha256"])
        identity.add(*ids,r["content_id"],r["preferred"])
        groups.add(r["content_id"]);digests.update(ids)
        rows[r["media"]].append(r)
    require(len(identity.pairs)<=100000,"Measurement row budget")
    for media,subset in rows.items():
        require(len({r["content_id"] for r in subset})>=100 and
                len({r[k] for r in subset for k in ("left_sha256","right_sha256")})>=200,
                "Insufficient distinct content for "+media)
    return data,rows,groups,digests

def load_model(path,expected):
    require(path.stat().st_size<=32*1024*1024 and digest(path)==expected,"Calibration digest mismatch")
    model=json.loads(path.read_text(encoding="utf-8"))
    require(model["schema"]==2 and model["features"]==list(FEATURES) and model["qualified"] is True,"Invalid model")
    require(set(model["media"])=={"image","video"},"Invalid model media")
    for p in model["media"].values():
        require(len(p["weights"])==len(p["scale"])==len(FEATURES) and
                all(math.isfinite(x) and abs(x)<=10000 for x in p["weights"]) and
                all(math.isfinite(x) and .01<=x<=100 for x in p["scale"]) and
                math.isfinite(p["threshold"]) and p["threshold"]>=1e-6,"Invalid model parameters")
        support=np.asarray(p["support"],dtype=np.float64)
        covariance=np.asarray(p["covariance"],dtype=np.float64)
        require(support.shape==(len(FEATURES),) and np.all(np.isfinite(support)) and np.all((support>=1)&(support<=10000)),
                "Invalid training support")
        require(covariance.shape==(len(FEATURES),len(FEATURES)) and np.all(np.isfinite(covariance)) and
                np.max(np.abs(covariance))<=10000 and np.allclose(covariance,covariance.T,rtol=0,atol=1e-9) and
                np.linalg.eigvalsh(covariance).min()>=-1e-9,"Invalid covariance")
        c=p["calibration"]
        require(c["decisive"]>=200 and c["ties"]>=50 and c["precision"]>=.95 and c["coverage"]>=.80
                and c["tie_false_preference"]<=.05,"Unqualified calibration")
    require(digest(path)==expected,"Calibration changed")
    return model

def preference_evidence(a,b,model,media):
    if not comparable(a,b):return {"decision":0,"reason":"incomparable"}
    p=model["media"][media]
    v=(feature_vector(a)-feature_vector(b))/np.asarray(p["scale"])
    if np.any(np.abs(v)>np.asarray(p["support"])):
        return {"decision":0,"reason":"outside_training_support"}
    score=float(v@np.asarray(p["weights"]))
    standard=math.sqrt(max(0.,float(v@np.asarray(p["covariance"])@v)))
    require(math.isfinite(score) and math.isfinite(standard),"Invalid preference margin")
    lower=max(0.,abs(score)-1.96*standard)
    direction=1 if score>0 else -1 if score<0 else 0
    allowed=direction_allowed(a,b,media) if direction>0 else direction_allowed(b,a,media) if direction<0 else False
    decision=direction if lower>=p["threshold"] and allowed else 0
    return {"decision":decision,"reason":"accepted" if decision else "uncertain_or_guarded",
            "margin":score,"cluster_standard_error":standard,"conservative_margin":lower,"threshold":p["threshold"]}

def preference(a,b,model,media):
    return preference_evidence(a,b,model,media)["decision"]

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("train","calibration","output"):
        p.add_argument("--"+name,type=Path,required=True)
    a=p.parse_args()
    require(not a.output.exists(),"Model exists")
    hashes=[digest(a.train),digest(a.calibration)]
    train,tr,tg,td=read_measurements(a.train);cal,cr,cg,cd=read_measurements(a.calibration)
    require(not (tg&cg) and not(td&cd),"Content group/digest leakage")
    models={m:fit(tr[m],cr[m]) for m in tr}
    require(hashes==[digest(a.train),digest(a.calibration)],"Measurements changed")
    result={"schema":2,"qualified":True,"features":list(FEATURES),"media":models,
            "measurement_sha256":hashes,"provenance":[train["provenance"],cal["provenance"]],
            "development_content_ids":sorted(tg|cg),"development_digests":sorted(td|cd)}
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"calibrated":True,"model_sha256":digest(a.output),"media":{m:v["calibration"] for m,v in models.items()}}))
if __name__=="__main__":
    main()
