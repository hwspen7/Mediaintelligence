"""Conservative full-field same-source version assessment and keeper selection."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from itertools import combinations
from pathlib import Path
import cv2
import numpy as np
from intelligence.image_forensics.image_precision_review import read_image,gray,compare,project
from intelligence.image_forensics.image_quality_precision import diagnose,reference_metrics
from intelligence.perceptual_quality.quality_reference_review import digest,require

def registered_pair(a,b):
    """Explicitly distinguish full-frame correspondence from containment."""
    ga,gb=gray(a),gray(b)
    if a.shape==b.shape and np.array_equal(a,b):
        return {"full_field_supported":True,"identical_pixels":True,"matrix":np.eye(3).tolist()}
    ev=compare(a,b)
    h,w=ga.shape;u,v=gb.shape
    ca=np.array([[0,0],[w-1,0],[w-1,h-1],[0,h-1]],float)
    cb=np.array([[0,0],[v-1,0],[v-1,u-1],[0,u-1]],float)
    for region in ev["regions"]:
        if not region["verified"]:continue
        H=np.asarray(region["matrix"])
        try:
            qa=project(ca,H);qb=project(cb,np.linalg.inv(H))
        except (ValueError,np.linalg.LinAlgError):continue
        # Allow orientation changes, but do not promote crops/collages to full copies.
        def corners(x,y,diag):
            d=np.linalg.norm(x[:,None]-y[None,:],axis=2)
            return max(d.min(0).max(),d.min(1).max())/diag
        err=max(corners(qa,cb,np.hypot(u,v)),corners(qb,ca,np.hypot(h,w)))
        if err>.025:continue
        # Additional full-frame check, not just inlier-region pixel support.
        size=(min(768,v),min(768,u))
        S=np.diag([size[0]/v,size[1]/u,1.])
        l=cv2.warpPerspective(ga,S@H,size).astype(np.float32)
        rr=cv2.resize(gb,size,interpolation=cv2.INTER_AREA).astype(np.float32)
        mask=cv2.warpPerspective(np.ones(ga.shape,np.uint8),S@H,size,flags=cv2.INTER_NEAREST)>0
        if mask.mean()<.95:continue
        la=cv2.GaussianBlur(l,(0,0),2)[mask];rb=cv2.GaussianBlur(rr,(0,0),2)[mask]
        if min(la.std(),rb.std())<3:continue
        corr=float(np.corrcoef(la,rb)[0,1])
        if corr<.985:continue
        return {"full_field_supported":True,"identical_pixels":False,"matrix":H.tolist(),
            "corner_error_fraction":float(err),"full_overlap":float(mask.mean()),"lowband_correlation":corr}
    return {"full_field_supported":False,"containment_supported":ev["verified_containment"]}

def resampling_hypotheses(a,b,field):
    """Test both transform directions; never infer chronology from a fit."""
    if not field.get("full_field_supported") or field.get("identical_pixels"):return []
    h,w=a.shape[:2];u,v=b.shape[:2]
    if a.shape==b.shape or min(h,w,u,v)<64 or abs(w/h-v/u)>.005:return []
    H=np.asarray(field["matrix"],float)
    if abs(H[2,2])<1e-10:return []
    H=H/H[2,2]
    # Resizing model applies only to axis-aligned same-framing fields.
    expected=np.diag([v/w,u/h,1.])
    corners=np.array([[0,0],[w-1,0],[w-1,h-1],[0,h-1]],float)
    try:err=np.max(np.linalg.norm(project(corners,H)-project(corners,expected),axis=1))
    except ValueError:return []
    if err>max(2.,.005*np.hypot(u,v)):return []
    result=[]
    for source,target,which in ((a,b,"source_to_target"),(b,a,"target_to_source")):
        th,tw=target.shape[:2]
        methods={"area":cv2.INTER_AREA,"linear":cv2.INTER_LINEAR,"cubic":cv2.INTER_CUBIC,
            "lanczos4":cv2.INTER_LANCZOS4}
        # Report tested compatibility, never invent a generation direction.
        rows=[]
        for name,k in methods.items():
            pred=cv2.resize(source,(tw,th),interpolation=k)
            rmse=float(np.sqrt(np.mean((pred.astype(np.float32)-target)**2,dtype=np.float64)))
            rows.append({"operator":name,"rmse_code_values":rmse,"exact_decoded_pixel_fit":bool(np.array_equal(pred,target))})
        best=min(rows,key=lambda r:r["rmse_code_values"])
        result.append({"direction":which,"best":best,"tested":rows,
            "chronological_derivation_proven":False,"source_history_proven":False})
    return result

def compare_versions(a,b):
    field=registered_pair(a,b)
    out={"same_content":field,"source_order":"undetermined","preferred":None,"reason":"insufficient_full_field_evidence"}
    if not field["full_field_supported"]:return out
    if field["identical_pixels"]:
        out["reason"]="same_decoded_pixels_metadata_may_differ";return out
    # No claim about chronological origin. Compare only independently
    # measured quality on matched fields, with explicit abstention.
    qa,qb=diagnose(a),diagnose(b)
    out.update(source_quality=qa,target_quality=qb,reason="quality_tradeoff_or_insufficient_support")
    # For unequal geometries, a resampling-fit residual is useful evidence
    # but cannot establish whether the larger asset was upscaled or the
    # smaller one downsampled. Never rank solely by dimensions.
    if a.shape!=b.shape:
        out["transform_hypotheses"]=resampling_hypotheses(a,b,field)
        big,small=(a,b) if a.size>b.size else (b,a)
        if abs(big.shape[1]/big.shape[0]-small.shape[1]/small.shape[0])<.01:
            down=cv2.resize(big,(small.shape[1],small.shape[0]),interpolation=cv2.INTER_AREA)
            up=cv2.resize(small,(big.shape[1],big.shape[0]),interpolation=cv2.INTER_CUBIC)
            out["resampling_fit"]={"larger_to_smaller":reference_metrics(small,down),
                "smaller_to_larger":reference_metrics(big,up),"direction_proven":False}
        return out
    # Conservative directional quality rule: require measured flat-region
    # noise + block damage improvement, no measured blur/halo regression.
    # Only apply where enough texture support exists, not flat fields.
    def dominates(x,y):
        if min(x["edge_profiles"],y["edge_profiles"])<30:return False
        if any(z[k] is None for z in (x,y) for k in ("flat_region_noise_proxy","edge_width_px_proxy","edge_overshoot_p90")):return False
        noise=x["flat_region_noise_proxy"]+.002<y["flat_region_noise_proxy"]
        block=max(v["excess"] for v in x["block_grid"])+.3<max(v["excess"] for v in y["block_grid"])
        return (noise and block and x["edge_width_px_proxy"]<=y["edge_width_px_proxy"]+.25 and
            x["edge_overshoot_p90"]<=y["edge_overshoot_p90"]+.03 and
            x["dark_clipping_fraction"]<=y["dark_clipping_fraction"]+.01 and
            x["bright_clipping_fraction"]<=y["bright_clipping_fraction"]+.01)
    # These are quality proxies, not a source-history verdict. No automatic action.
    aa,bb=dominates(qa,qb),dominates(qb,qa)
    if aa!=bb:
        out["preferred"]="source" if aa else "target";out["reason"]="conservative_proxy_dominance"
    return out

def select_group(images):
    require(2<=len(images)<=16,"Version group budget")
    require(sum(x.size for x in images)<=100_000_000,"Group pixel memory budget")
    pairs=[];wins=[0]*len(images);full=True;edges=[]
    for i,j in combinations(range(len(images)),2):
        e=compare_versions(images[i],images[j]);pairs.append({"a":i,"b":j,"evidence":e})
        full &= e["same_content"]["full_field_supported"]
        for h in e.get("transform_hypotheses",[]):
            if h["best"]["exact_decoded_pixel_fit"]:
                a,b=(i,j) if h["direction"]=="source_to_target" else (j,i)
                edges.append({"from":a,"to":b,"operator":h["best"]["operator"],"relation":"exact_tested_transform_compatibility","chronology_proven":False})
        if e["preferred"]=="source":wins[i]+=1
        elif e["preferred"]=="target":wins[j]+=1
    winners=[i for i,n in enumerate(wins) if n==len(images)-1]
    return {"all_pairs_full_field_supported":bool(full),"preferred_index":winners[0] if full and len(winners)==1 else None,
        "pairs":pairs,"transform_compatibility_graph":{"nodes":list(range(len(images))),"edges":edges,"chronology_proven":False},
        "original_version_proven":False,"review_only":True,"mutation_authorized":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--images",type=Path,nargs="+",required=True);p.add_argument("--output",type=Path,required=True)
    p.add_argument("--trusted-images",action="store_true",required=True)
    a=p.parse_args();require(2<=len(a.images)<=16 and not a.output.exists(),"Group/output policy")
    ids=[digest(x) for x in a.images];e=select_group([read_image(x) for x in a.images])
    require(ids==[digest(x) for x in a.images],"Source changed")
    e.update(input_sha256=ids,complete=True)
    with a.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
