"""Explicit trusted ONNX restoration and perceptual quality inference."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
from pathlib import Path
import numpy as np
from intelligence.image_forensics.image_precision_review import read_image,gray,MAX_PIXELS
from intelligence.perceptual_quality.quality_reference_review import digest,require

def session_for(model,expected):
    import onnx
    from onnx import TensorProto
    import onnxruntime as ort
    require(model.stat().st_size<=1024**3 and digest(model)==expected,"Model identity/budget")
    graph=onnx.load(str(model),load_external_data=False)
    def tensor(t):
        require(t.data_location!=TensorProto.EXTERNAL and not t.external_data,"External tensor")
    def audit(g):
        require(not g.sparse_initializer,"Sparse tensor policy")
        for t in g.initializer:tensor(t)
        for n in g.node:
            require(n.domain in ("","ai.onnx"),"Custom operator")
            for a in n.attribute:
                if a.HasField("t"):tensor(a.t)
                for t in a.tensors:tensor(t)
                if a.HasField("g"):audit(a.g)
                for child in a.graphs:audit(child)
                require(not a.HasField("sparse_tensor") and not a.sparse_tensors,"Sparse attribute policy")
    require(not graph.functions and not graph.training_info,"Model function policy")
    audit(graph.graph)
    opts=ort.SessionOptions();opts.intra_op_num_threads=2;opts.inter_op_num_threads=1
    return ort.InferenceSession(str(model),sess_options=opts,providers=["CPUExecutionProvider"])

def contract(session,data):
    kind=data["kind"];tile=data["tile"];scale=data.get("scale",1)
    require(kind in ("restoration","quality","reference_distance") and type(tile) is int and
        64<=tile<=512 and tile%16==0 and type(scale) is int and scale in (1,2,3,4),"Model geometry")
    mean=np.asarray(data["mean"],np.float32);std=np.asarray(data["std"],np.float32)
    require(mean.shape==std.shape==(3,) and np.isfinite(mean).all() and np.isfinite(std).all() and
        np.max(np.abs(mean))<=2 and np.min(std)>=.01 and np.max(std)<=4,"Model preprocessing")
    ins,outs=session.get_inputs(),session.get_outputs()
    require(len(ins)==(2 if kind=="reference_distance" else 1) and len(outs)==1 and
        all(i.type=="tensor(float)" and i.shape==[1,3,tile,tile] for i in ins) and outs[0].type=="tensor(float)","Model inputs")
    if kind=="restoration":
        require(outs[0].shape==[1,3,tile*scale,tile*scale],"Restoration output")
    else:require(scale==1 and outs[0].shape in ([],[1],[1,1]),"Scalar quality output")
    def prep(x):return ((x.astype(np.float32)/255-mean)/std).transpose(2,0,1)[None].copy()
    return kind,tile,scale,ins,outs,prep

def starts(n,tile,step):
    return sorted(set(list(range(0,max(1,n-tile+1),step))+[max(0,n-tile)]))

def restore(x,session,data):
    gray(x);kind,tile,scale,ins,outs,prep=contract(session,data)
    require(kind=="restoration" and data.get("output_encoding")=="rgb_unit_srgb","RGB model contract")
    overlap=int(data.get("overlap",tile//4))
    require(tile//8<=overlap<=tile//2,"Overlap policy")
    h,w=x.shape[:2];ph=max(h,tile);pw=max(w,tile)
    require(ph*pw*scale*scale<=MAX_PIXELS,"Model output pixel budget")
    padded=np.pad(x,((0,ph-h),(0,pw-w),(0,0)),mode="reflect")
    ys=starts(ph,tile,tile-overlap);xs=starts(pw,tile,tile-overlap)
    require(len(ys)*len(xs)<=4096,"Tile budget")
    n=tile*scale;win=np.maximum(.01,np.hanning(n+2)[1:-1]).astype(np.float32);win=win[:,None]*win[None,:]
    out=np.zeros((ph*scale,pw*scale,3),np.float32);weight=np.zeros(out.shape[:2],np.float32)
    clipped=0;total=0
    for y in ys:
        for z in xs:
            v=session.run([outs[0].name],{ins[0].name:prep(padded[y:y+tile,z:z+tile])})[0]
            require(v.shape==(1,3,n,n) and np.isfinite(v).all() and np.max(np.abs(v))<=4,"Invalid model RGB")
            a=v[0].transpose(1,2,0);clipped+=int(np.count_nonzero((a<0)|(a>1)));total+=a.size
            yy,zz=y*scale,z*scale
            out[yy:yy+n,zz:zz+n]+=np.clip(a,0,1)*win[:,:,None];weight[yy:yy+n,zz:zz+n]+=win
    require(np.min(weight)>0,"Uncovered pixels")
    result=np.rint(np.clip(out[:h*scale,:w*scale]/weight[:h*scale,:w*scale,None],0,1)*255).astype(np.uint8)
    return result,{"tiles":len(ys)*len(xs),"scale":scale,"output_clip_fraction":clipped/total,
        "original_detail_recovered":False,"subjective_improvement_proven":False}

def score(x,session,data,reference=None):
    gray(x);kind,tile,_,ins,outs,prep=contract(session,data)
    require(kind in ("quality","reference_distance") and (reference is not None)==(kind=="reference_distance"),"Quality task")
    if reference is not None:require(reference.shape==x.shape,"Registered reference required")
    h,w=x.shape[:2];ph=max(h,tile);pw=max(w,tile)
    def pad(a):return np.pad(a,((0,ph-h),(0,pw-w),(0,0)),mode="reflect")
    a=pad(x);b=pad(reference) if reference is not None else None
    ys=starts(ph,tile,tile);xs=starts(pw,tile,tile)
    require(len(ys)*len(xs)<=4096,"Quality tile budget")
    values=[]
    for y in ys:
        for z in xs:
            inp={ins[0].name:prep(a[y:y+tile,z:z+tile])}
            if b is not None:inp[ins[1].name]=prep(b[y:y+tile,z:z+tile])
            v=session.run([outs[0].name],inp)[0]
            require(v.size==1 and np.isfinite(v).all(),"Invalid quality score")
            values.append(float(v.ravel()[0]))
    return {"patches":len(values),"mean":float(np.mean(values)),"p10":float(np.quantile(values,.1)),
        "p90":float(np.quantile(values,.9)),"calibrated_mos":False,"qualified_accuracy":False}

def main():
    from PIL import Image,ImageCms
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","model","manifest","report"):p.add_argument("--"+k,type=Path,required=True)
    for k in ("source-sha256","model-sha256","manifest-sha256"):p.add_argument("--"+k,required=True)
    p.add_argument("--reference",type=Path);p.add_argument("--output",type=Path)
    p.add_argument("--trusted-images-and-model",action="store_true",required=True)
    a=p.parse_args();paths=[a.source,a.model,a.manifest]+([a.reference] if a.reference else [])
    ids=[digest(v) for v in paths]
    require(ids[:3]==[a.source_sha256,a.model_sha256,a.manifest_sha256] and a.manifest.stat().st_size<=65536 and
        not a.report.exists() and (not a.output or (not a.output.exists() and a.output.resolve()!=a.report.resolve())),"Asset identity/output")
    data=json.loads(a.manifest.read_text(encoding="utf-8"));require(data["schema"]==1,"Contract version")
    session=session_for(a.model,a.model_sha256);x=read_image(a.source)
    if data["kind"]=="restoration":
        require(a.output and a.output.suffix.lower()==".png" and not a.reference,"New PNG required")
        y,e=restore(x,session,data)
        require(ids==[digest(v) for v in paths],"Asset changed")
        profile=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        with a.output.open("xb") as f:Image.fromarray(y).save(f,format="PNG",icc_profile=profile)
        require(np.array_equal(read_image(a.output),y),"Derivative parity")
        e["output_sha256"]=digest(a.output)
    else:
        require(not a.output,"Quality review cannot write a derivative")
        e=score(x,session,data,read_image(a.reference) if a.reference else None)
    require(ids==[digest(v) for v in paths],"Asset changed")
    e.update(complete=True,input_sha256=ids,review_only=True,mutation_authorized=False)
    with a.report.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
