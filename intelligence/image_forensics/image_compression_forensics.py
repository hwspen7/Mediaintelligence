"""JPEG coefficient-domain quantization compatibility evidence.

Exact stored DCT coefficients require optional jpeglib. This is a
restricted aligned coarse-to-fine double-quantization hypothesis, not
general JPEG history reconstruction. Image content can mimic the pattern.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image
from intelligence.perceptual_quality.quality_reference_review import require,digest

def coefficient_evidence(y,qt):
    y=np.asarray(y);qt=np.asarray(qt)
    require(y.ndim==4 and y.shape[2:]==(8,8) and y.shape[0]*y.shape[1]<=500000 and
        np.issubdtype(y.dtype,np.integer) and qt.shape==(8,8) and np.all(qt>=1) and np.all(qt<=255),"JPEG coefficient policy")
    results=[]
    for u,v in ((0,1),(1,0),(1,1),(0,2),(2,0),(1,2),(2,1),(2,2)):
        # Pool signed values by absolute magnitude; exclude DC/zero.
        x=np.abs(y[:,:,u,v].astype(np.int32)).ravel();x=x[(x>=1)&(x<=64)]
        if len(x)<256:continue
        hist=np.bincount(x,minlength=65)[1:65].astype(float)
        # Restrict to bins with adjacent evidence; absence in the remote
        # tail is not evidence of double quantization.
        support=np.convolve(hist,[.25,.5,.25],mode="same")
        q2=int(qt[u,v]);hypotheses=[]
        for q1 in range(q2+1,min(255,8*q2)+1):
            k=np.arange(1,int(65*q2/q1)+2)
            # Include both nearest-integer tie conventions. Codec rounding
            # and nonaligned re-encoding can violate this idealized model.
            v0=k*q1/q2
            allowed=set(np.floor(v0+.5).astype(int))|set(np.ceil(v0-.5).astype(int))
            possible=np.asarray([i in allowed for i in range(1,65)])
            missing=~possible;expected=float(support[missing].sum()/max(support.sum(),1))
            if expected<.12 or possible.sum()<5:continue
            observed=float(hist[missing].sum()/hist.sum())
            score=max(0.,expected-observed)
            hypotheses.append({"previous_step_candidate":q1,"expected_forbidden_mass":expected,
                "observed_forbidden_mass":observed,"hole_excess":score})
        hypotheses.sort(key=lambda a:-a["hole_excess"])
        if hypotheses:results.append({"frequency":[u,v],"current_step":q2,"sample_count":len(x),
            "top_hypotheses":hypotheses[:3]})
    return {"frequencies":results,"scope":"aligned_coarse_to_fine_double_quantization_compatibility",
        "compression_history_proven":False,"ai_origin_proven":False}

def displaced_grid_evidence(x):
    """Look for persistent nonzero JPEG block phase in decoded luminance.

    This is a boundary-discontinuity proxy, not proof of nonaligned double
    JPEG compression. Repeated structures and resampling can imitate it.
    """
    from intelligence.image_forensics.image_precision_review import gray
    g=gray(x).astype(np.float32)/255
    require(min(g.shape)>=128,"Grid analysis support")
    rows=[]
    for a in (g,g.T):
        profiles=[]
        for start in range(0,len(a)-31,32):
            v=np.mean(np.minimum(np.abs(np.diff(a[start:start+32],axis=1)),.10),axis=0)
            if v.mean()<1e-5:continue
            n=len(v)//8;z=v[:n*8].reshape(n,8).mean(0)
            profiles.append(z/max(float(z.mean()),1e-5))
        if len(profiles)<4:rows.append({"supported":False,"phases":[]});continue
        z=np.asarray(profiles);mean=np.median(z,axis=0)
        details=[]
        for k in range(8):
            phase=(k+1)%8
            other=np.delete(z,k,axis=1)
            excess=z[:,k]-np.median(other,axis=1)
            details.append({"phase":phase,"median_excess":float(np.median(excess)),
                "support_fraction":float(np.mean(excess>.2))})
        rows.append({"supported":True,"strips":len(profiles),
            "phases":sorted(details,key=lambda d:-d["median_excess"])})
    return {"axes":rows,"nonaligned_double_jpeg_proven":False,"compression_history_proven":False}

def analyze(source):
    import jpeglib
    sha=digest(source)
    with Image.open(source) as im:
        require(im.format=="JPEG" and im.width*im.height<=24_000_000,"Trusted JPEG required")
    from intelligence.image_forensics.image_precision_review import read_image
    jpeg=jpeglib.read_dct(str(source));e=coefficient_evidence(jpeg.Y,jpeg.get_component_qt(0))
    x=read_image(source)
    if min(x.shape[:2])>=128:e["displaced_grid"]=displaced_grid_evidence(x)
    require(digest(source)==sha,"JPEG changed")
    e.update(complete=True,source_sha256=sha,review_only=True,mutation_authorized=False)
    return e

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("--source",type=Path,required=True)
    p.add_argument("--source-sha256",required=True);p.add_argument("--output",type=Path,required=True)
    p.add_argument("--trusted-images",action="store_true",required=True);a=p.parse_args()
    require(not a.output.exists() and digest(a.source)==a.source_sha256,"Source identity")
    e=analyze(a.source);require(e["source_sha256"]==a.source_sha256,"Source changed")
    with a.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
