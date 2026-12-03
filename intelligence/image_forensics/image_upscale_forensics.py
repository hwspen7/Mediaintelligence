"""Spatial resampling and effective-detail evidence, not AI-origin proof."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import cv2
import numpy as np
from intelligence.image_forensics.image_precision_review import gray,read_image
from intelligence.image_forensics.image_version_review import registered_pair,resampling_hypotheses
from intelligence.perceptual_quality.quality_reference_review import digest,require

def phase_evidence(x):
    g=gray(x).astype(np.float32)/255
    require(min(g.shape)>=64,"Resampling evidence requires 64px support")
    rows=[]
    for a in (g,g.T):
        result=[]
        for order in (1,2):
            residual=np.abs(np.diff(a,n=order,axis=1))
            v=np.mean(np.minimum(residual,.15),axis=0,dtype=np.float64)
            if float(v.mean())<1e-5:continue
            for period in range(2,9):
                n=len(v)//period
                if n<8:continue
                z=v[:n*period].reshape(n,period)
                rel=z/np.maximum(z.mean(1,keepdims=True),1e-5)
                even=rel[::2].mean(0);odd=rel[1::2].mean(0)
                amp=float(np.std(rel.mean(0)))
                consistency=float(np.dot(even-1,odd-1)/(np.linalg.norm(even-1)*np.linalg.norm(odd-1)+1e-12))
                result.append({"derivative_order":order,"period":period,"phase_modulation":amp,"split_consistency":consistency})
        rows.append({"supported":bool(result),"periods":result})
    return rows

def detail_evidence(x):
    g=gray(x).astype(np.float32)/255
    h,w=g.shape;rows=[]
    for scale in (2,3,4):
        if min(h,w)//scale<16:continue
        s=cv2.resize(g,(w//scale,h//scale),interpolation=cv2.INTER_AREA)
        u=cv2.resize(s,(w,h),interpolation=cv2.INTER_CUBIC)
        residual=g-u
        high=g-cv2.GaussianBlur(g,(0,0),1.)
        energy=float(np.mean(high**2))
        rows.append({"factor":scale,"roundtrip_rmse":float(np.sqrt(np.mean(residual**2))),
            "highband_rms":float(np.sqrt(energy)),
            "relative_residual_energy":float(np.mean(residual**2)/energy) if energy>1e-9 else None})
    return {"scales":rows,"native_resolution_proven":False}

def analyze(x,reference=None):
    out={"resampling_phase":phase_evidence(x),"effective_detail":detail_evidence(x),
        "ai_upscale_proven":False,"native_resolution_proven":False,"conclusion":"undetermined",
        "review_only":True,"mutation_authorized":False}
    if reference is not None:
        field=registered_pair(reference,x)
        out["same_content"]=field
        out["transform_hypotheses"]=resampling_hypotheses(reference,x,field)
    return out

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--source-sha256",required=True);p.add_argument("--reference",type=Path)
    p.add_argument("--reference-sha256");p.add_argument("--trusted-images",action="store_true",required=True)
    a=p.parse_args()
    require(not a.output.exists() and digest(a.source)==a.source_sha256 and bool(a.reference)==bool(a.reference_sha256)
        and (not a.reference or digest(a.reference)==a.reference_sha256),"Input identity")
    e=analyze(read_image(a.source),read_image(a.reference) if a.reference else None)
    require(digest(a.source)==a.source_sha256 and (not a.reference or digest(a.reference)==a.reference_sha256),"Input changed")
    e.update(complete=True,source_sha256=a.source_sha256,reference_sha256=a.reference_sha256)
    with a.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
