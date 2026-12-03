"""Dense local manipulation-score inference with independent mask metrics.

Only explicit fixed-shape ONNX logits are accepted. Score maps are not
qualified localization until evaluated on independent annotated masks.
"""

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
from intelligence.image_forensics.image_precision_review import gray,read_image
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import require,digest

def infer(x,session,manifest):
    gray(x)
    require(manifest["schema"]==1 and manifest["kind"]=="manipulation_mask_logits","Localization contract")
    n=manifest["tile"];overlap=manifest.get("overlap",n//4)
    require(type(n) is int and 64<=n<=512 and n%16==0 and type(overlap) is int and n//8<=overlap<=n//2,"Tile contract")
    mean=np.asarray(manifest["mean"],np.float32);std=np.asarray(manifest["std"],np.float32)
    require(mean.shape==std.shape==(3,) and np.isfinite(mean).all() and np.isfinite(std).all() and
        np.max(np.abs(mean))<=2 and np.min(std)>=.01 and np.max(std)<=4,"Preprocessing contract")
    ins,outs=session.get_inputs(),session.get_outputs()
    require(len(ins)==len(outs)==1 and ins[0].type==outs[0].type=="tensor(float)" and
        ins[0].shape==[1,3,n,n] and outs[0].shape==[1,1,n,n],"Dense model shape")
    h,w=x.shape[:2];ph=max(h,n);pw=max(w,n)
    require(ph*pw<=24_000_000,"Localization pixel budget")
    p=np.pad(x,((0,ph-h),(0,pw-w),(0,0)),mode="reflect")
    ys=sorted(set(list(range(0,ph-n+1,n-overlap))+[ph-n]))
    xs=sorted(set(list(range(0,pw-n+1,n-overlap))+[pw-n]))
    require(len(ys)*len(xs)<=2048,"Localization tile budget")
    win=np.maximum(.01,np.hanning(n+2)[1:-1]).astype(np.float32)
    win=win[:,None]*win[None,:]
    acc=np.zeros((ph,pw),np.float32);weight=np.zeros_like(acc)
    for y in ys:
        for z in xs:
            v=((p[y:y+n,z:z+n].astype(np.float32)/255-mean)/std).transpose(2,0,1)[None].copy()
            logits=session.run([outs[0].name],{ins[0].name:v})[0]
            require(logits.shape==(1,1,n,n) and np.isfinite(logits).all(),"Invalid localization output")
            # Blend logits consistently before sigmoid; do not normalize per image.
            acc[y:y+n,z:z+n]+=np.clip(logits[0,0],-40,40)*win;weight[y:y+n,z:z+n]+=win
    require(np.min(weight)>0,"Uncovered mask pixels")
    logits=acc[:h,:w]/weight[:h,:w]
    return (1/(1+np.exp(-logits))).astype(np.float32)

def mask_metrics(score,truth,threshold):
    require(score.shape==truth.shape and score.ndim==2 and np.isfinite(score).all() and
        np.min(score)>=0 and np.max(score)<=1 and truth.dtype==np.bool_ and 0<threshold<1,"Mask geometry/threshold")
    p=score>=threshold
    tp=int((p&truth).sum());fp=int((p&~truth).sum());fn=int((~p&truth).sum());tn=int((~p&~truth).sum())
    return {"tp":tp,"fp":fp,"fn":fn,"tn":tn,
        "iou":tp/(tp+fp+fn) if tp+fp+fn else None,
        "dice":2*tp/(2*tp+fp+fn) if 2*tp+fp+fn else None,
        "false_positive_fraction":fp/(fp+tn) if fp+tn else None}

def export(x,score,root,existing_group=False):
    require(score.shape==x.shape[:2] and (root.is_dir() if existing_group else not root.exists()),"Localization output")
    if not existing_group:root.mkdir()
    raw=root/"localization.npz";overlay=root/"localization.png"
    with raw.open("xb") as f:np.savez_compressed(f,scores=score)
    h,w=score.shape;ratio=min(1.,1280/max(h,w));size=(max(1,round(w*ratio)),max(1,round(h*ratio)))
    v=cv2.resize(score,size,interpolation=cv2.INTER_AREA);base=cv2.resize(x,size,interpolation=cv2.INTER_AREA)
    color=cv2.applyColorMap(np.rint(v*255).astype(np.uint8),cv2.COLORMAP_TURBO)[:,:,::-1]
    out=np.rint(.45*base+.55*color).astype(np.uint8)
    with overlay.open("xb") as f:Image.fromarray(out).save(f,format="PNG")
    return {"numeric":raw.name,"numeric_sha256":digest(raw),"overlay":overlay.name,"overlay_sha256":digest(overlay),
        "source_shape":list(x.shape),"units":"uncalibrated_manipulation_model_score",
        "display_limits":[0,1],"meaning":"Dense model score; not calibrated probability or proof of AI modification",
        "valid_cells":int(score.size),"total_cells":int(score.size),"localization_qualified":False,"ai_origin_proven":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","model","manifest","output"):p.add_argument("--"+k,type=Path,required=True)
    for k in ("source-sha256","model-sha256","manifest-sha256"):p.add_argument("--"+k,required=True)
    p.add_argument("--trusted-images-and-model",action="store_true",required=True)
    a=p.parse_args();paths=[a.source,a.model,a.manifest];ids=[digest(v) for v in paths]
    require(ids==[a.source_sha256,a.model_sha256,a.manifest_sha256] and a.manifest.stat().st_size<=65536 and not a.output.exists(),"Asset identity")
    x=read_image(a.source);s=infer(x,session_for(a.model,a.model_sha256),json.loads(a.manifest.read_text(encoding="utf-8")))
    e=export(x,s,a.output);require(ids==[digest(v) for v in paths],"Asset changed")
    e.update(complete=True,input_sha256=ids,review_only=True,mutation_authorized=False)
    with (a.output/"evidence.json").open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
