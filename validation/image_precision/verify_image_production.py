"""Independent real-image acceptance; actual inference and explicit abstentions.

Labels are externally supplied and provenance is operator-attested, not
verified by the runner. Missing stages cannot qualify the product.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from collections import defaultdict
import json
from pathlib import Path
import sqlite3
from contextlib import closing
import traceback
import numpy as np
from PIL import Image
from intelligence.image_forensics.image_precision_review import read_image,compare
from intelligence.image_forensics.image_version_review import select_group
from intelligence.image_forensics.image_model_precision import session_for,score as quality_score
from intelligence.image_forensics.image_localization import infer,mask_metrics
from intelligence.image_forensics.image_learned_matching import match as learned_match
from intelligence.perceptual_quality.quality_reference_review import require,digest

def checked(root,entry):
    p=(root/entry["path"]).resolve(strict=True)
    require(p.is_relative_to(root) and p.is_file() and digest(p)==entry["sha256"],"Corpus asset identity")
    return p

def pairs_metrics(rows):
    require(len(rows)>0,"Empty pairs")
    tp=sum(t and p for t,p in rows);fp=sum(not t and p for t,p in rows)
    fn=sum(t and not p for t,p in rows);tn=sum(not t and not p for t,p in rows)
    precision=tp/max(1,tp+fp);recall=tp/max(1,tp+fn)
    return {"tp":tp,"fp":fp,"fn":fn,"tn":tn,"precision":precision,"recall":recall,
        "f1":2*precision*recall/max(1e-12,precision+recall)}

def group_count(rows):
    require(all(isinstance(x["group"],str) and x["group"].strip() for x in rows),"Content group required")
    return len({x["group"] for x in rows})

def model(s):
    path=Path(s["model"]).resolve(strict=True);m=Path(s["manifest"]).resolve(strict=True)
    require(m.stat().st_size<=65536 and digest(m)==s["manifest_sha256"],"Model manifest identity")
    data=json.loads(m.read_text(encoding="utf-8"))
    return session_for(path,s["model_sha256"]),data,path,m

def matching(root,s,learned=False):
    rows=s["rows"];require(400<=len(rows)<=10000 and group_count(rows)>=100,"Independent matching pairs")
    if learned:session,manifest,mp,fp=model(s)
    measured=defaultdict(list);seen=set()
    required={"small_crop","geometry","reflection","overlay_collage","repeated_texture","unrelated"}
    for row in rows:
        a,b=checked(root,row["source"]),checked(root,row["target"])
        key=tuple(sorted((row["source"]["sha256"],row["target"]["sha256"])))
        require(key not in seen and key[0]!=key[1] and type(row["same_source_region"]) is bool and row["stratum"] in required,"Duplicate/invalid pair")
        seen.add(key);x,y=read_image(a),read_image(b)
        e=learned_match(x,y,session,manifest) if learned else compare(x,y)
        measured[row["stratum"]].append((row["same_source_region"],e["verified_containment"]))
        require(digest(a)==row["source"]["sha256"] and digest(b)==row["target"]["sha256"],"Pair changed")
    all_rows=[x for v in measured.values() for x in v];total=pairs_metrics(all_rows)
    strata={k:pairs_metrics(v) for k,v in measured.items()}
    # All difficult positive strata need recall; hard negatives need specificity.
    ok=set(strata)==required and all(len(measured[k])>=30 for k in required)
    for k in ("small_crop","geometry","reflection","overlay_collage"):
        z=strata.get(k,{})
        ok=ok and z.get("tp",0)+z.get("fn",0)>=30 and z.get("recall",0)>=.90
    for k in ("repeated_texture","unrelated"):
        z=strata.get(k,{})
        ok=ok and z.get("tn",0)+z.get("fp",0)>=30 and z.get("fp",1)/max(1,z.get("tn",0)+z.get("fp",0))<=.02
    if learned:require(digest(mp)==s["model_sha256"] and digest(fp)==s["manifest_sha256"],"Model changed")
    return {"passed":bool(ok and min(total["precision"],total["recall"])>=.95),"overall":total,"strata":strata}

def localization(root,s):
    session,m,mp,fp=model(s);rows=s["rows"];threshold=float(s["threshold"])
    require(100<=len(rows)<=10000 and group_count(rows)>=50 and .05<=threshold<=.95,"Independent mask corpus")
    positive=defaultdict(list);negative=defaultdict(list);seen=set()
    for row in rows:
        path=checked(root,row["image"]);mask=checked(root,row["mask"])
        require(row["image"]["sha256"] not in seen,"Duplicate mask source");seen.add(row["image"]["sha256"])
        x=read_image(path)
        with Image.open(mask) as im:
            require(im.mode=="L" and im.size==(x.shape[1],x.shape[0]) and getattr(im,"n_frames",1)==1,"Registered L mask")
            y=np.asarray(im)
            require(np.isin(y,[0,255]).all(),"Binary mask values")
            truth=y==255
        score=infer(x,session,m);e=mask_metrics(score,truth,threshold)
        if truth.any():positive[row["group"]].append(e["iou"])
        else:negative[row["group"]].append(e["false_positive_fraction"])
        require(digest(path)==row["image"]["sha256"] and digest(mask)==row["mask"]["sha256"],"Mask source changed")
    a=float(np.mean([np.mean(v) for v in positive.values()])) if positive else 0.
    b=float(np.mean([np.mean(v) for v in negative.values()])) if negative else 1.
    require(digest(mp)==s["model_sha256"] and digest(fp)==s["manifest_sha256"],"Model changed")
    return {"passed":len(positive)>=30 and len(negative)>=20 and a>=.65 and b<=.02,
        "positive_group_iou":a,"negative_group_false_positive_area":b,"positive_groups":len(positive),"negative_groups":len(negative)}

def binary(root,s):
    from intelligence.image_forensics.image_binary_forensics import open_model,score,DETECTRA_SHA
    path=Path(s["model"]).resolve(strict=True);session=open_model(path);threshold=float(s["threshold"])
    rows=s["rows"];require(400<=len(rows)<=10000 and group_count(rows)>=200 and .05<=threshold<=.95,"Independent AI corpus")
    strata=defaultdict(list);seen=set()
    for row in rows:
        asset=checked(root,row["image"])
        require(type(row["ai_generated"]) is bool and row["image"]["sha256"] not in seen and row["stratum"].strip(),"Binary label identity")
        seen.add(row["image"]["sha256"]);v=score(read_image(asset),session)
        strata[row["stratum"]].append((row["ai_generated"],v>=threshold))
        require(digest(asset)==row["image"]["sha256"],"Image changed")
    require(digest(path)==DETECTRA_SHA,"Model changed")
    total=pairs_metrics([x for v in strata.values() for x in v]);details={k:pairs_metrics(v) for k,v in strata.items()}
    ok=len(details)>=4 and all(len(v)>=30 for v in strata.values())
    ok=ok and all((z["tp"]+z["fn"]==0 or z["recall"]>=.85) and
        (z["tn"]+z["fp"]==0 or z["fp"]/(z["tn"]+z["fp"])<=.05) for z in details.values())
    return {"passed":bool(ok and total["tp"]+total["fn"]>=200 and total["tn"]+total["fp"]>=200 and
        total["precision"]>=.95 and total["recall"]>=.90),"overall":total,"strata":details}

def quality(root,s):
    from scipy.stats import spearmanr
    session,m,mp,fp=model(s);rows=s["rows"];require(200<=len(rows)<=10000 and group_count(rows)>=50,"Independent quality labels")
    require(m["kind"]=="quality" and s["score_direction"] in ("higher_better","lower_better"),"Quality direction")
    sign=1 if s["score_direction"]=="higher_better" else -1;groups=defaultdict(list);seen=set()
    for row in rows:
        path=checked(root,row["image"]);mos=float(row["mos"])
        require(1<=mos<=5 and type(row["rating_count"]) is int and row["rating_count"]>=5 and row["image"]["sha256"] not in seen,"MOS label")
        seen.add(row["image"]["sha256"]);pred=quality_score(read_image(path),session,m)["mean"]*sign
        groups[row["group"]].append((mos,pred));require(digest(path)==row["image"]["sha256"],"Image changed")
    a,b=np.asarray([np.mean(v,axis=0) for v in groups.values()]).T
    rho=float(spearmanr(a,b).statistic);require(np.isfinite(rho),"Degenerate quality ranks")
    require(digest(mp)==s["model_sha256"] and digest(fp)==s["manifest_sha256"],"Model changed")
    return {"passed":rho>=.80,"group_spearman":rho,"groups":len(groups),"absolute_mos_calibration_proven":False}

def keeper(root,s):
    rows=s["rows"];require(100<=len(rows)<=1000 and group_count(rows)>=100,"Independent version groups")
    correct=wrong=abstained=0;seen=set()
    for row in rows:
        entries=row["images"];require(2<=len(entries)<=16,"Version group size")
        ids=[v["sha256"] for v in entries]
        require(len(set(ids))==len(ids) and not seen.intersection(ids),"Duplicate version asset");seen.update(ids)
        acceptable=row["acceptable_indices"]
        require(isinstance(acceptable,list) and all(type(v) is int and 0<=v<len(ids) for v in acceptable),"Keeper label")
        paths=[checked(root,v) for v in entries];result=select_group([read_image(v) for v in paths]);p=result["preferred_index"]
        if p is None:
            if acceptable:abstained+=1
            else:correct+=1
        elif p in acceptable:correct+=1
        else:wrong+=1
        require(ids==[digest(v) for v in paths],"Version changed")
    return {"passed":correct/len(rows)>=.90 and wrong/len(rows)<=.01,
        "correct":correct,"wrong":wrong,"abstained_on_decidable_group":abstained,"groups":len(rows)}

def scale(root,s):
    dbpath=checked(root,s["database"])
    with closing(sqlite3.connect(dbpath.as_uri()+"?mode=ro&immutable=1",uri=True)) as db:
        require(db.execute("PRAGMA integrity_check").fetchone()==("ok",),"Index integrity")
        meta=dict(db.execute("SELECT key,value FROM metadata"));lib=Path(meta["library"]).resolve(strict=True)
        require(meta["status"]=="complete" and lib.is_relative_to(root),"Index identity")
        n=0
        for path,sha in db.execute("SELECT path,sha FROM file WHERE media='image'"):
            checked(lib,{"path":path,"sha256":sha});n+=1
        distinct=db.execute("SELECT count(DISTINCT sha) FROM file WHERE media='image'").fetchone()[0]
        features=db.execute("SELECT count(*) FROM image_precision_feature").fetchone()[0]
        pairs=s["rows"];require(400<=len(pairs)<=10000 and group_count(pairs)>=100,"Index ground truth")
        measured=[];seen=set()
        for row in pairs:
            ids=[]
            for entry in (row["source"],row["target"]):
                path=checked(root,entry);require(path.is_relative_to(lib),"Pair outside library")
                m=db.execute("SELECT id FROM file WHERE path=? AND sha=?",(path.relative_to(lib).as_posix(),entry["sha256"])).fetchone()
                require(m is not None,"Missing indexed asset");ids.append(m[0])
            a,b=sorted(ids);require(a<b and (a,b) not in seen and type(row["same_source_region"]) is bool,"Pair identity")
            seen.add((a,b));hit=db.execute("SELECT 1 FROM image_precision_edge WHERE a=? AND b=?",(a,b)).fetchone()
            measured.append((row["same_source_region"],bool(hit)))
        metric=pairs_metrics(measured)
    require(digest(dbpath)==s["database"]["sha256"],"Database changed")
    return {"passed":n>=1_000_000 and distinct>=500_000 and features>=500_000 and metric["tp"]+metric["fn"]>=200 and
        metric["tn"]+metric["fp"]>=200 and min(metric["precision"],metric["recall"])>=.95,
        "files":n,"distinct":distinct,"features":features,"pair_metrics":metric,"throughput_qualified":False}

def four_class_origin(root,s):
    from intelligence.image_forensics.image_forensics import model_scores
    from intelligence.image_forensics.image_forensic_calibration import fit
    session,m,mp,fp=model(s)
    rows=s["rows"];require(400<=len(rows)<=100000,"Independent four-class corpus")
    measured=[]
    for row in rows:
        path=checked(root,row["image"])
        z=model_scores(read_image(path),session,m)
        measured.append({"split":row["split"],"label":row["label"],"group":row["group"],
            "sha256":row["image"]["sha256"],"scores":z["mean_scores"],"view_disagreement":z["view_disagreement"]})
        require(digest(path)==row["image"]["sha256"],"Source changed")
    result=fit(measured)
    require(digest(mp)==s["model_sha256"] and digest(fp)==s["manifest_sha256"],"Model changed")
    return {"passed":result["qualified"],**result}

def compression_history(root,s):
    from intelligence.image_forensics.image_compression_forensics import analyze
    rows=s["rows"];require(300<=len(rows)<=10000 and group_count(rows)>=100,"Independent JPEG history corpus")
    q=float(s["aligned_threshold"]);g=float(s["displaced_threshold"])
    require(.05<=q<=.9 and .2<=g<=5,"Predeclared thresholds")
    groups=defaultdict(list);seen=set()
    for row in rows:
        path=checked(root,row["image"]);kind=row["history"]
        require(kind in ("single","aligned_double","displaced_double") and row["image"]["sha256"] not in seen,"JPEG label")
        seen.add(row["image"]["sha256"]);e=analyze(path)
        qscore=max((h["hole_excess"] for f in e["frequencies"] for h in f["top_hypotheses"]),default=0.)
        gscore=max((v["median_excess"] for axis in e.get("displaced_grid",{}).get("axes",[]) for v in axis["phases"]
            if v["phase"]!=0 and v["support_fraction"]>=.6),default=0.)
        groups[kind].append((kind!="single",qscore>=q or gscore>=g))
        require(digest(path)==row["image"]["sha256"],"JPEG changed")
    results={k:pairs_metrics(v) for k,v in groups.items()}
    ok=set(results)=={"single","aligned_double","displaced_double"} and all(len(v)>=100 for v in groups.values())
    if ok:
        ok=results["single"]["fp"]/len(groups["single"])<=.02 and all(results[k]["recall"]>=.90 for k in ("aligned_double","displaced_double"))
    return {"passed":bool(ok),"strata":results,"scope":"double_compression_detection_not_exact_history"}

def signed_provenance(root,s):
    from intelligence.image_forensics.image_provenance import verify
    anchors=checked(root,s["anchors"])
    rows=s["rows"];require(40<=len(rows)<=1000,"Independent signed, modified and unsigned assets")
    counts=defaultdict(lambda:[0,0]);seen=set()
    for row in rows:
        path=checked(root,row["image"]);kind=row["case"]
        require(kind in ("trusted","tampered","untrusted","unsigned") and row["image"]["sha256"] not in seen,"Provenance label")
        seen.add(row["image"]["sha256"])
        e=verify(path,anchors,s["anchors"]["sha256"])
        status=e["status"]
        # Arbitrary SDK failures do not count as valid negative evidence.
        ok=(status=="trusted_manifest" if kind=="trusted" else
            status=="unverified_or_invalid" if kind=="tampered" else
            status=="valid_not_trusted" if kind=="untrusted" else
            status=="manifest_not_established")
        counts[kind][0]+=int(ok);counts[kind][1]+=1
        require(digest(path)==row["image"]["sha256"],"Provenance asset changed")
    require(digest(anchors)==s["anchors"]["sha256"],"Trust bundle changed")
    ok=set(counts)=={"trusted","tampered","untrusted","unsigned"} and all(n>=10 and k==n for k,n in counts.values())
    return {"passed":ok,"cases":dict(counts),"scope":"local_trust_bundle_validation_not_claim_truth"}

STAGES={"matching":matching,"learned_matching":lambda r,s:matching(r,s,True),"localization":localization,
    "binary_ai":binary,"deep_quality":quality,"keeper":keeper,"million_index":scale,
    "four_class_origin":four_class_origin,"compression_history":compression_history,"signed_provenance":signed_provenance}
OTHER=("ai_upscale","encoded_hdr_display","sandbox_stress")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("root","manifest","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--manifest-sha256",required=True);p.add_argument("--trusted-corpus",action="store_true",required=True)
    a=p.parse_args();root=a.root.resolve(strict=True)
    require(not a.output.exists() and not a.output.resolve().is_relative_to(root) and a.manifest.stat().st_size<=128*1024**2 and
        digest(a.manifest)==a.manifest_sha256,"Manifest identity")
    data=json.loads(a.manifest.read_text(encoding="utf-8"))
    require(data["schema"]==1 and data["provenance"].strip(),"Independent corpus provenance")
    result={"scope":"independent_real_image_acceptance","stages":{},"manifest_sha256":a.manifest_sha256}
    for name,fn in STAGES.items():
        s=data.get("stages",{}).get(name)
        if s is None:result["stages"][name]={"status":"not_supplied"};continue
        try:
            require(s["independent_evidence_attested"] is True and s["provenance"].strip(),"Independent stage provenance")
            e=fn(root,s);result["stages"][name]={"status":"passed" if e["passed"] else "failed","evidence":e}
        except Exception as exc:result["stages"][name]={"status":"failed","error":str(exc),"traceback":traceback.format_exc()}
        print(name,result["stages"][name]["status"],flush=True)
    for name in OTHER:result["stages"][name]={"status":"separate_qualification_required"}
    require(digest(a.manifest)==a.manifest_sha256,"Manifest changed")
    result["evaluated_stages_passed"]=all(result["stages"][k]["status"]=="passed" for k in STAGES)
    result["release_passed"]=False
    with a.output.open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,allow_nan=False)
    if not result["evaluated_stages_passed"]:raise SystemExit(1)
if __name__=="__main__":main()
