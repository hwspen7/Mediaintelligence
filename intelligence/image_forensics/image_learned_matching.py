"""Explicit local-descriptor ONNX inference. No semantic search.

A fixed sparse keypoint model supplies pixel coordinates, descriptors and
confidence. Independent geometry/pixel verification remains mandatory.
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
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.image_forensics.image_precision_review import read_image,gray,compare_features
from intelligence.perceptual_quality.quality_reference_review import digest,require

def describe(x,session,manifest):
    gray(x)
    require(manifest["schema"]==1 and manifest["kind"]=="sparse_local_descriptor","Descriptor contract")
    tile=manifest["tile"];count=manifest["points"];dim=manifest["dimensions"];channels=manifest["channels"]
    require(type(tile) is int and 128<=tile<=768 and tile%16==0 and type(count) is int and
        32<=count<=1024 and type(dim) is int and 32<=dim<=256 and channels in (1,3),"Descriptor geometry")
    threshold=float(manifest.get("minimum_score",.1))
    require(.01<=threshold<=.99,"Confidence policy")
    ins,outs=session.get_inputs(),session.get_outputs()
    require(len(ins)==1 and ins[0].shape==[1,channels,tile,tile] and ins[0].type=="tensor(float)" and
        len(outs)==3 and all(v.type=="tensor(float)" for v in outs) and
        [v.shape for v in outs]==[[1,count,2],[1,count,dim],[1,count]],"Keypoint model output order/shape")
    h,w=x.shape[:2];points=[];descriptors=[];scores=[]
    for limit in (tile,2*tile):
        scale=min(1.,limit/max(h,w))
        y=cv2.resize(x,None,fx=scale,fy=scale,interpolation=cv2.INTER_AREA) if scale<1 else x
        ph,pw=y.shape[:2]
        padded=np.pad(y,((0,max(0,tile-ph)),(0,max(0,tile-pw)),(0,0)),mode="reflect")
        ys=sorted(set(list(range(0,max(1,len(padded)-tile+1),tile*3//4))+[len(padded)-tile]))
        xs=sorted(set(list(range(0,max(1,padded.shape[1]-tile+1),tile*3//4))+[padded.shape[1]-tile]))
        for i in ys:
            for j in xs:
                v=padded[i:i+tile,j:j+tile]
                v=gray(v)[...,None] if channels==1 else v
                a=(v.astype(np.float32)/255).transpose(2,0,1)[None].copy()
                p,d,s=session.run([v.name for v in outs],{ins[0].name:a})
                p,d,s=p[0],d[0],s[0]
                require(np.isfinite(p).all() and np.isfinite(d).all() and np.isfinite(s).all() and
                    np.min(p)>=0 and np.max(p)<tile and np.min(s)>=0 and np.max(s)<=1,"Invalid keypoint model output")
                norm=np.linalg.norm(d,axis=1)
                mask=(s>=threshold)&(norm>1e-6)&(p[:,0]+j<pw)&(p[:,1]+i<ph)
                points.extend((p[mask]+[j,i])/scale);descriptors.extend(d[mask]/norm[mask,None]);scores.extend(s[mask])
    if not points:return np.empty((0,2)),np.empty((0,dim),np.float32)
    # Cap duplicate coordinates and spatial dominance.
    chosen=[];seen=set();quota={}
    for k in np.argsort(-np.asarray(scores),kind="stable"):
        px,py=points[k];key=(round(px/3),round(py/3));cell=(min(7,int(px*8/w)),min(7,int(py*8/h)))
        if key in seen or quota.get(cell,0)>=64:continue
        seen.add(key);quota[cell]=quota.get(cell,0)+1;chosen.append(k)
    return np.asarray(points)[chosen],np.asarray(descriptors,np.float32)[chosen]

def match(a,b,session,manifest):
    p,d=describe(a,session,manifest);q,e=describe(b,session,manifest)
    result=compare_features(a,b,p,d,q,e)
    result.update(learned_descriptor=True,model_accuracy_qualified=False)
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","target","model","manifest","output"):p.add_argument("--"+k,type=Path,required=True)
    for k in ("model-sha256","manifest-sha256"):p.add_argument("--"+k,required=True)
    p.add_argument("--trusted-images-and-model",action="store_true",required=True)
    a=p.parse_args();paths=[a.source,a.target,a.model,a.manifest];ids=[digest(v) for v in paths]
    require(not a.output.exists() and ids[2:]==[a.model_sha256,a.manifest_sha256] and a.manifest.stat().st_size<=65536,"Asset identity")
    e=match(read_image(a.source),read_image(a.target),session_for(a.model,a.model_sha256),json.loads(a.manifest.read_text(encoding="utf-8")))
    require(ids==[digest(v) for v in paths],"Assets changed")
    e.update(input_sha256=ids,complete=True)
    with a.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
