"""Read-only image forensic evidence. No pixel-only certainty of AI origin."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import cv2
import numpy as np
from PIL import Image
from intelligence.image_forensics.image_precision_review import read_image,gray
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.image_forensics.image_quality_precision import diagnose
from intelligence.perceptual_quality.quality_reference_review import digest,require

CLASSES=("camera","human_created","ai_generated","ai_edited")

def metadata(path):
    # These fields are self-declared, mutable and may be missing.
    with Image.open(path) as im:
        exif=im.getexif()
        fields={}
        for key,tag in (("make",271),("model",272),("software",305),("description",270)):
            v=exif.get(tag)
            if isinstance(v,str):fields[key]=v[:512]
        text={}
        for key in ("Software","Comment","Description","parameters","prompt","workflow"):
            v=im.info.get(key)
            if isinstance(v,str):text[key]=v[:512]
        tables=getattr(im,"quantization",None)
        return {"format":im.format,"declared_exif":fields,"declared_text":text,
            "jpeg_quantization_tables":{str(k):list(v) for k,v in tables.items()} if tables else None,
            "claims_authenticated":False,"capture_origin_proven":False}

def residual_evidence(x):
    g=gray(x).astype(np.float32)/255
    h,w=g.shape
    # Local variation and spectral periodicity are nonspecific: camera
    # processing, scans, resizing and compression can all produce them.
    tile=128;rows=[]
    for y in np.linspace(0,max(0,h-tile),min(8,max(1,h//tile)),dtype=int):
        for z in np.linspace(0,max(0,w-tile),min(8,max(1,w//tile)),dtype=int):
            v=g[y:y+tile,z:z+tile]
            if min(v.shape)<64:continue
            residual=v-cv2.GaussianBlur(v,(0,0),1.)
            energy=float(np.mean(residual**2))
            if energy<1e-9:continue
            win=np.hanning(v.shape[0])[:,None]*np.hanning(v.shape[1])[None,:]
            spec=np.abs(np.fft.fftshift(np.fft.fft2(residual*win)))**2
            fy,fx=np.meshgrid(np.fft.fftshift(np.fft.fftfreq(v.shape[0])),
                np.fft.fftshift(np.fft.fftfreq(v.shape[1])),indexing="ij")
            radius=np.hypot(fy,fx)
            band=spec[(radius>=.12)&(radius<=.45)]
            rows.append({"x":int(z),"y":int(y),"width":v.shape[1],"height":v.shape[0],
                "residual_rms":float(np.sqrt(energy)),
                "spectral_peak_to_median":float(np.quantile(band,.99)/max(np.median(band),1e-12))})
    return {"tiles":rows,"forensic_origin_specific":False}

def model_scores(x,session,manifest):
    gray(x)
    require(manifest["schema"]==1 and manifest["kind"]=="image_origin_classifier" and
        tuple(manifest["classes"])==CLASSES,"Explicit four-class classifier contract")
    tile=manifest["tile"];require(type(tile) is int and 64<=tile<=512 and tile%16==0,"Model tile policy")
    mean=np.asarray(manifest["mean"],np.float32);std=np.asarray(manifest["std"],np.float32)
    require(mean.shape==std.shape==(3,) and np.isfinite(mean).all() and np.isfinite(std).all() and
        np.max(np.abs(mean))<=2 and np.min(std)>=.01 and np.max(std)<=4,"Preprocessing contract")
    ins,outs=session.get_inputs(),session.get_outputs()
    require(len(ins)==len(outs)==1 and ins[0].type==outs[0].type=="tensor(float)" and
        ins[0].shape==[1,3,tile,tile] and outs[0].shape==[1,4],"Classifier geometry")
    h,w=x.shape[:2]
    views=[cv2.resize(x,(tile,tile),interpolation=cv2.INTER_AREA if max(h,w)>tile else cv2.INTER_LINEAR)]
    for y in sorted(set(np.linspace(0,max(0,h-tile),3,dtype=int))):
        for z in sorted(set(np.linspace(0,max(0,w-tile),3,dtype=int))):
            v=x[y:y+tile,z:z+tile]
            if min(v.shape[:2])<tile:continue
            views.append(v)
    values=[]
    for v in views:
        a=((v.astype(np.float32)/255-mean)/std).transpose(2,0,1)[None].copy()
        z=session.run([outs[0].name],{ins[0].name:a})[0]
        require(z.shape==(1,4) and np.isfinite(z).all(),"Classifier output")
        z=z[0].astype(np.float64);e=np.exp(z-z.max());values.append(e/e.sum())
    values=np.stack(values)
    return {"classes":list(CLASSES),"mean_scores":values.mean(0).tolist(),"views":len(values),
        "minimum_scores":values.min(0).tolist(),"maximum_scores":values.max(0).tolist(),
        "view_disagreement":bool(len(set(np.argmax(values,axis=1)))>1),
        "scores_are_calibrated_probabilities":False,"localization_proven":False}

def assessment(scores=None):
    # Never turn raw classifier softmax, EXIF or pixel heuristics into a verdict.
    return {"conclusion":"undetermined","model_scores":scores,
        "reason":"independent_domain_calibration_required" if scores else "no_qualified_model",
        "ai_origin_proven":False,"human_origin_proven":False,
        "mutation_authorized":False}

def calibrated_assessment(scores,calibration,model_sha,manifest_sha,domain):
    require(calibration["schema"]==1 and calibration["qualified"] is True and
        calibration["independent_evidence_attested"] is True and calibration["model_sha256"]==model_sha and
        calibration["manifest_sha256"]==manifest_sha and calibration["domain"]==domain and domain.strip(),
        "Calibration identity/domain mismatch")
    thresholds=calibration["thresholds"]
    require(len(thresholds)==4 and all(isinstance(v,(float,int)) and .5<=v<=.99 for v in thresholds),"Invalid selective thresholds")
    require(set(calibration["heldout"]["classes"])==set(CLASSES) and
        all(v["precision_lower95"]>=.90 and v["group_recall"]>=.60 for v in calibration["heldout"]["classes"].values()),
        "Held-out qualification insufficient")
    from intelligence.image_forensics.image_forensic_calibration import decision
    result=assessment(scores)
    label=decision({"scores":scores["mean_scores"],"view_disagreement":scores["view_disagreement"]},thresholds)
    result.update(conclusion="model_indicates_"+label if label else "undetermined",
        reason="domain_attested_selective_classifier" if label else "low_score_or_view_disagreement",
        calibration_domain=domain,domain_membership_independently_verified=False)
    return result

def analyze(source,model=None,model_sha=None,manifest=None,manifest_sha=None,calibration=None,calibration_sha=None,domain=None):
    sha=digest(source);x=read_image(source)
    out={"source_sha256":sha,"metadata":metadata(source),"diagnostics":diagnose(x),
        "residual_evidence":residual_evidence(x),"provenance_signature_verified":False}
    scores=None
    if model is not None:
        require(manifest and model_sha and manifest_sha and manifest.stat().st_size<=65536 and
            digest(manifest)==manifest_sha,"Classifier manifest identity")
        data=json.loads(manifest.read_text(encoding="utf-8"))
        scores=model_scores(x,session_for(model,model_sha),data)
        require(digest(model)==model_sha and digest(manifest)==manifest_sha,"Classifier asset changed")
        out.update(model_sha256=model_sha,manifest_sha256=manifest_sha)
    require(digest(source)==sha,"Source changed")
    result=assessment(scores)
    if calibration is not None:
        require(scores and domain and calibration_sha and calibration.stat().st_size<=1024**2 and
            digest(calibration)==calibration_sha,"Calibration identity")
        result=calibrated_assessment(scores,json.loads(calibration.read_text(encoding="utf-8")),model_sha,manifest_sha,domain)
        require(digest(calibration)==calibration_sha,"Calibration changed")
        out["calibration_sha256"]=calibration_sha
    out.update(result,complete=True,review_only=True)
    return out

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","output"):p.add_argument("--"+k,type=Path,required=True)
    for k in ("model","manifest"):p.add_argument("--"+k,type=Path)
    for k in ("source-sha256","model-sha256","manifest-sha256"):p.add_argument("--"+k,required=k=="source-sha256")
    p.add_argument("--calibration",type=Path);p.add_argument("--calibration-sha256");p.add_argument("--domain")
    p.add_argument("--trusted-images",action="store_true",required=True)
    a=p.parse_args()
    require(not a.output.exists() and digest(a.source)==a.source_sha256,"Source identity/output")
    require(all((a.model,a.model_sha256,a.manifest,a.manifest_sha256)) or
        not any((a.model,a.model_sha256,a.manifest,a.manifest_sha256)),"Complete model identity required")
    require(all((a.calibration,a.calibration_sha256,a.domain)) or not any((a.calibration,a.calibration_sha256,a.domain)),"Complete calibration identity required")
    out=analyze(a.source,a.model,a.model_sha256,a.manifest,a.manifest_sha256,a.calibration,a.calibration_sha256,a.domain)
    require(out["source_sha256"]==a.source_sha256,"Source changed")
    with a.output.open("x",encoding="utf-8") as f:json.dump(out,f,indent=2,allow_nan=False)
    print(json.dumps(out))
if __name__=="__main__":main()
