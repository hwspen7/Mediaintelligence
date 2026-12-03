"""Reference-preserving image quality evidence, not an AI-origin classifier."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import cv2
import numpy as np
from intelligence.image_forensics.image_precision_review import read_image,gray
from intelligence.image_forensics.image_restoration import linear
from intelligence.perceptual_quality.quality_reference_review import spatial,detail_evidence,digest,require

def block_grid(g):
    scores=[]
    for a in (g,g.T):
        diff=np.mean(np.abs(np.diff(a,axis=1)),axis=0)
        phase=np.asarray([np.mean(diff[k::8]) for k in range(8)])
        baseline=float(np.median(phase))
        scores.append({"phase":int(np.argmax(phase)+1)%8,
            "excess":float(max(0,phase.max()-baseline)/(baseline+1e-5)),
            "mean_boundary_jump":float(phase.max())})
    return scores

def diagnose(x):
    g=gray(x).astype(np.float32)/255
    require(min(g.shape)>=64,"Quality support too small")
    low=cv2.GaussianBlur(g,(0,0),1.2)
    residual=g-low
    dx=cv2.Sobel(low,cv2.CV_32F,1,0,ksize=3)/8;dy=cv2.Sobel(low,cv2.CV_32F,0,1,ksize=3)/8
    gradient=np.hypot(dx,dy);quiet=gradient<.008
    noise=None
    if quiet.sum()>=1024:
        v=residual[quiet];noise=float(1.4826*np.median(np.abs(v-np.median(v))))
    scales=[]
    for s in (2,3,4):
        h,w=g.shape;small=cv2.resize(g,(max(1,w//s),max(1,h//s)),interpolation=cv2.INTER_AREA)
        up=cv2.resize(small,(w,h),interpolation=cv2.INTER_CUBIC)
        scales.append({"factor":s,"roundtrip_mse":float(np.mean((g-up)**2))})
    # Edge-normal profile: the width is a proxy conditional on edge texture,
    # not a measurement of the original camera sensor resolution.
    strong=gradient>max(.035,float(np.quantile(gradient,.95)))
    yi,xi=np.nonzero(strong);take=np.arange(0,len(yi),max(1,(len(yi)+4095)//4096))
    yi,xi=yi[take],xi[take];norm=gradient[yi,xi]
    widths=[];overs=[]
    if len(yi):
        keep=(yi>=6)&(yi<g.shape[0]-6)&(xi>=6)&(xi<g.shape[1]-6)
        yi,xi,norm=yi[keep],xi[keep],norm[keep]
        if len(yi):
            offsets=np.arange(-5,6,dtype=np.float32)
            mx=(xi[:,None]+dx[yi,xi,None]/norm[:,None]*offsets).astype(np.float32)
            my=(yi[:,None]+dy[yi,xi,None]/norm[:,None]*offsets).astype(np.float32)
            profiles=cv2.remap(g,mx,my,cv2.INTER_LINEAR)
            for p in profiles:
                lo=float(np.mean(p[:2]));hi=float(np.mean(p[-2:]));amp=hi-lo
                if amp<.12:continue
                z=(p-lo)/amp
                if np.sum(np.diff(z)<-.15)>2:continue
                mid=np.flatnonzero((z>=.1)&(z<=.9))
                widths.append(float(len(mid)))
                overs.append(float(max(0.,-z.min(),z.max()-1)))
    return {"shape":list(x.shape),"flat_region_noise_proxy":noise,"flat_region_pixels":int(quiet.sum()),
        "block_grid":block_grid(g),"resampling_residuals":scales,"edge_profiles":len(widths),
        "edge_width_px_proxy":float(np.median(widths)) if widths else None,
        "edge_overshoot_p90":float(np.quantile(overs,.9)) if overs else None,
        "dark_clipping_fraction":float(np.mean(g<=1/255)),"bright_clipping_fraction":float(np.mean(g>=254/255)),
        "native_resolution_proven":False,"ai_origin_proven":False,"compression_history_proven":False}

def reference_metrics(reference,candidate):
    require(reference.shape==candidate.shape,"Registered equal-size image required")
    a,b=gray(reference).astype(np.float32)/255,gray(candidate).astype(np.float32)/255
    require(min(a.shape)>=64,"Quality support too small")
    result=spatial(a,b)
    result["detail"]=detail_evidence(a,b)
    rgb_a,rgb_b=linear(reference),linear(candidate)
    result["linear_rgb_mse"]=float(np.mean((rgb_a-rgb_b)**2,dtype=np.float64))
    # CIE76 on color-managed sRGB (not CIEDE2000).
    lab_a=cv2.cvtColor(reference.astype(np.float32)/255,cv2.COLOR_RGB2Lab)
    lab_b=cv2.cvtColor(candidate.astype(np.float32)/255,cv2.COLOR_RGB2Lab)
    delta=np.linalg.norm(lab_a-lab_b,axis=2)
    result["delta_e76_mean"]=float(delta.mean());result["delta_e76_p95"]=float(np.quantile(delta,.95))
    return result

def restoration_gate(reference,before,after):
    base=reference_metrics(reference,before);new=reference_metrics(reference,after)
    # Predeclared conservative dominance; no universal perceptual preference.
    passed=(base["linear_rgb_mse"]>1e-10 and new["linear_rgb_mse"]<=.95*base["linear_rgb_mse"] and
        new["ssim"]>=base["ssim"]-.005 and new["delta_e76_mean"]<=base["delta_e76_mean"]+.2 and
        new["gmsd"]<=base["gmsd"]+.005)
    return {"reference_improvement_supported":bool(passed),"before":base,"after":new,
        "subjective_improvement_proven":False,"mutation_authorized":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--candidate",type=Path,required=True);p.add_argument("--reference",type=Path)
    p.add_argument("--before",type=Path);p.add_argument("--output",type=Path,required=True)
    p.add_argument("--trusted-images",action="store_true",required=True)
    a=p.parse_args();require(not a.output.exists() and (a.before is None or a.reference is not None),"Distinct evidence and reference")
    paths=[x for x in (a.candidate,a.reference,a.before) if x is not None];ids=[digest(x) for x in paths]
    candidate=read_image(a.candidate);e={"diagnostics":diagnose(candidate)}
    if a.reference:
        ref=read_image(a.reference)
        e["reference"]=reference_metrics(ref,candidate)
        if a.before:e["restoration_gate"]=restoration_gate(ref,read_image(a.before),candidate)
    require(ids==[digest(x) for x in paths],"Source changed")
    e.update(input_sha256=ids,review_only=True,mutation_authorized=False)
    with a.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
