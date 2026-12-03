"""Explicit provisioning and offline inference for named image precision models.

Only immutable upstream revisions and allowlisted files are acquired.
Review upstream model licensing and independent accuracy before use.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import shutil
import numpy as np
import cv2
from PIL import Image
from intelligence.image_forensics.image_precision_review import gray,read_image,compare_features
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import digest,require

ASSETS={
 "superpoint":("magic-leap-community/superpoint","cf91a30f8e2a4c57c672ecf547024cc58ef4d7ec",
    ("config.json","preprocessor_config.json","model.safetensors")),
 "maniqa":("86Cao/IQA-ONNX-Models","fd48975492e4e59b4fee69756e3ec94f9f66c965",("maniqa_model.onnx",)),
 "musiq":("86Cao/IQA-ONNX-Models","fd48975492e4e59b4fee69756e3ec94f9f66c965",("musiq_model.onnx",)),
}

def provision(kind,root,manifest):
    from huggingface_hub import HfApi,hf_hub_download
    repo,revision,names=ASSETS[kind]
    require(not root.exists() and not manifest.exists() and not manifest.resolve().is_relative_to(root.resolve()),"New local model assets")
    info=HfApi().model_info(repo,revision=revision,files_metadata=True)
    require(info.sha==revision,"Upstream revision identity")
    files={v.rfilename:v for v in info.siblings}
    require(all(n in files and files[n].size is not None and 0<files[n].size<=1024**3 for n in names),"Upstream asset unavailable/budget")
    root.mkdir();hashes={}
    for n in names:
        meta=files[n]
        cache=Path(hf_hub_download(repo_id=repo,filename=n,revision=revision))
        out=root/n
        with cache.open("rb") as f,out.open("xb") as g:shutil.copyfileobj(f,g,1024*1024)
        sha=digest(out);require(out.stat().st_size==meta.size,"Asset size changed")
        if meta.lfs is not None:require(sha==meta.lfs.sha256,"Upstream LFS digest")
        hashes[n]=sha
    data={"schema":1,"kind":kind,"upstream":repo,"revision":revision,"files":hashes}
    with manifest.open("x",encoding="utf-8") as f:json.dump(data,f,indent=2,allow_nan=False)
    return {"model_directory":str(root),"manifest":str(manifest),"manifest_sha256":digest(manifest),"kind":kind}

def verify(root,manifest,sha):
    require(manifest.stat().st_size<=65536 and digest(manifest)==sha,"Model manifest identity")
    data=json.loads(manifest.read_text(encoding="utf-8"));kind=data["kind"]
    repo,rev,names=ASSETS[kind]
    require(data["schema"]==1 and data["upstream"]==repo and data["revision"]==rev and set(data["files"])==set(names),"Named asset contract")
    require({p.name for p in root.iterdir()}==set(names),"Unexpected model assets")
    for n in names:
        p=root/n
        require(p.is_file() and not p.is_symlink() and 0<p.stat().st_size<=1024**3 and digest(p)==data["files"][n],"Local asset identity")
    return data

def superpoint_loader(root):
    import torch
    from transformers import SuperPointImageProcessor,SuperPointForKeypointDetection
    torch.set_num_threads(2)
    proc=SuperPointImageProcessor.from_pretrained(str(root),local_files_only=True)
    net=SuperPointForKeypointDetection.from_pretrained(str(root),local_files_only=True,use_safetensors=True,
        max_keypoints=1024).eval()
    def predict(x):
        with torch.inference_mode():
            output=net(**proc(Image.fromarray(x),return_tensors="pt"))
            v=proc.post_process_keypoint_detection(output,[x.shape[:2]])[0]
        return tuple(v[k].detach().cpu().numpy() for k in ("keypoints","descriptors","scores"))
    return predict

def local_features(x,predict):
    gray(x);h,w=x.shape[:2];points=[];vectors=[];scores=[]
    def add(v,ox,oy,scale):
        p,d,s=predict(v);p=np.asarray(p);d=np.asarray(d,np.float32);s=np.asarray(s)
        require(p.ndim==2 and p.shape[1]==2 and d.shape==(len(p),256) and s.shape==(len(p),) and len(p)<=1024 and
            np.isfinite(p).all() and np.isfinite(d).all() and np.isfinite(s).all(),"SuperPoint output contract")
        norm=np.linalg.norm(d,axis=1)
        keep=(p[:,0]>=0)&(p[:,0]<v.shape[1])&(p[:,1]>=0)&(p[:,1]<v.shape[0])&(s>=.005)&(norm>1e-8)
        points.extend(p[keep]/scale+[ox,oy]);vectors.extend(d[keep]/norm[keep,None]);scores.extend(s[keep])
    scale=min(1.,1024/max(h,w))
    add(cv2.resize(x,(max(1,round(w*scale)),max(1,round(h*scale))),interpolation=cv2.INTER_AREA) if scale<1 else x,0,0,scale)
    tile=640;stride=480
    ys=sorted(set(list(range(0,max(1,h-tile+1),stride))+[max(0,h-tile)]))
    xs=sorted(set(list(range(0,max(1,w-tile+1),stride))+[max(0,w-tile)]))
    require(len(xs)*len(ys)<=128,"SuperPoint native tile budget")
    for y in ys:
        for z in xs:
            v=x[y:y+tile,z:z+tile]
            if min(v.shape[:2])>=32:add(v,z,y,1.)
    chosen=[];seen=set();quota={}
    for i in np.argsort(-np.asarray(scores),kind="stable"):
        a,b=points[i];key=(round(a/3),round(b/3));cell=(min(7,int(a*8/w)),min(7,int(b*8/h)))
        if key in seen or quota.get(cell,0)>=64:continue
        seen.add(key);quota[cell]=quota.get(cell,0)+1;chosen.append(i)
    return (np.asarray(points)[chosen].reshape(-1,2),np.asarray(vectors,np.float32)[chosen].reshape(-1,256)) if chosen else (np.empty((0,2)),np.empty((0,256),np.float32))

def superpoint_match(a,b,predict):
    p,d=local_features(a,predict);q,e=local_features(b,predict)
    result=compare_features(a,b,p,d,q,e)
    result.update(model="SuperPoint",pretrained_accuracy_qualified=False)
    return result

def iqa_score(x,session,kind):
    gray(x);require(kind in ("maniqa","musiq"),"IQA kind")
    ins,outs=session.get_inputs(),session.get_outputs()
    require(len(ins)==len(outs)==1 and ins[0].type=="tensor(float)" and len(ins[0].shape)==4 and
        all(a==b or a is None or isinstance(a,str) for a,b in zip(ins[0].shape,[1,3,224,224])),"IQA model geometry")
    # Published export input is 224x224 and [-1,1], not the original
    # multi-scale MUSIQ pipeline. Use whole image and explicit local crops.
    h,w=x.shape[:2];views=[np.asarray(Image.fromarray(x).resize((224,224),Image.Resampling.BILINEAR))]
    if min(h,w)>=224:
        for y in sorted(set(np.linspace(0,h-224,3,dtype=int))):
            for z in sorted(set(np.linspace(0,w-224,3,dtype=int))):views.append(x[y:y+224,z:z+224])
    scores=[]
    for v in views:
        inp=(v.astype(np.float32)/127.5-1).transpose(2,0,1)[None].copy()
        z=session.run([outs[0].name],{ins[0].name:inp})[0]
        require(z.size==1 and np.isfinite(z).all(),"IQA scalar output")
        scores.append(float(z.ravel()[0]))
    return {"model":kind,"whole_image_score":scores[0],"crop_scores":scores[1:],
        "mean":float(np.mean(scores)),"score_direction":"higher_better","calibrated_mos":False,
        "export_scope":"published_fixed_224_input_not_original_full_resolution_pipeline"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    sub=p.add_subparsers(dest="cmd",required=True)
    a=sub.add_parser("provision");a.add_argument("--kind",choices=ASSETS,required=True)
    a.add_argument("--directory",type=Path,required=True);a.add_argument("--manifest",type=Path,required=True)
    a.add_argument("--approve-network-download",action="store_true",required=True)
    b=sub.add_parser("review")
    for k in ("source","directory","manifest","output"):b.add_argument("--"+k,type=Path,required=True)
    for k in ("source-sha256","manifest-sha256"):b.add_argument("--"+k,required=True)
    b.add_argument("--target",type=Path);b.add_argument("--target-sha256")
    b.add_argument("--trusted-images-and-model",action="store_true",required=True)
    args=p.parse_args()
    if args.cmd=="provision":print(json.dumps(provision(args.kind,args.directory,args.manifest)));return
    require(not args.output.exists() and digest(args.source)==args.source_sha256 and bool(args.target)==bool(args.target_sha256)
        and (not args.target or digest(args.target)==args.target_sha256),"Source identity")
    data=verify(args.directory,args.manifest,args.manifest_sha256);x=read_image(args.source);kind=data["kind"]
    if kind=="superpoint":
        require(args.target is not None,"SuperPoint pair required")
        e=superpoint_match(x,read_image(args.target),superpoint_loader(args.directory))
    else:
        require(not args.target,"IQA single-image input")
        name=next(iter(data["files"]));e=iqa_score(x,session_for(args.directory/name,data["files"][name]),kind)
    verify(args.directory,args.manifest,args.manifest_sha256)
    require(digest(args.source)==args.source_sha256 and (not args.target or digest(args.target)==args.target_sha256),"Source changed")
    e.update(complete=True,source_sha256=args.source_sha256,target_sha256=args.target_sha256,
        model_manifest_sha256=args.manifest_sha256,review_only=True,mutation_authorized=False)
    with args.output.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
