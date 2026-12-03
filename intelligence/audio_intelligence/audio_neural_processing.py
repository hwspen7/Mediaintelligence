"""Long-form model inference with bounded working blocks and disk-backed output.
Explicitly trusted PCM/model only. Supports DPDFNet speech enhancement and
a waveform model contract for restoration or stem separation. No hidden downloads.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
import tempfile
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import digest,require
from intelligence.audio_intelligence.audio_reference_quality import probe_audio
from intelligence.audio_intelligence.audio_stream_restore import decode_spool,encode_wav,measure,MAX_BYTES

def overlap_process(x,outputs,rate,block,predict):
    require(x.ndim==2 and rate<=block<=rate*20 and block%2==0 and 1<=len(outputs)<=9 and
        all(o.shape==x.shape for o in outputs),"Invalid model block geometry")
    hop=block//2;win=np.hanning(block+1)[:-1]
    acc=np.zeros((len(outputs),block,x.shape[1]));weights=np.zeros(block)
    for start in range(-hop,len(x),hop):
        lo=max(0,start);hi=min(len(x),start+block)
        frame=np.zeros((block,x.shape[1]),dtype=np.float32)
        if hi>lo:frame[lo-start:hi-start]=x[lo:hi]
        require(np.isfinite(frame).all() and np.max(np.abs(frame))<=8,"Invalid model input")
        y=np.asarray(predict(frame),dtype=np.float64)
        require(y.shape==acc.shape and np.isfinite(y).all() and np.max(np.abs(y))<=16,"Invalid model output")
        acc+=y*win[None,:,None];weights+=win
        lo=max(0,start);hi=min(len(x),start+hop)
        if hi>lo:
            sl=slice(lo-start,hi-start)
            require(np.min(weights[sl])>.1,"Incomplete overlap")
            for k,out in enumerate(outputs):out[lo:hi]=acc[k,sl]/weights[sl,None]
        acc[:,:hop]=acc[:,hop:];acc[:,hop:]=0;weights[:hop]=weights[hop:];weights[hop:]=0
    for out in outputs:out.flush()

def dpdfnet(model,rate,channels):
    import sherpa_onnx as so
    require(rate==16000 and channels==1,"DPDFNet speech model requires 16 kHz mono input")
    config=so.OfflineSpeechDenoiserConfig(model=so.OfflineSpeechDenoiserModelConfig(
        dpdfnet=so.OfflineSpeechDenoiserDpdfNetModelConfig(model=str(model)),num_threads=2,debug=False,provider="cpu"))
    require(config.validate(),"Invalid DPDFNet model")
    engine=so.OfflineSpeechDenoiser(config)
    def predict(x):
        y=engine.run(np.ascontiguousarray(x[:,0]),rate)
        v=np.asarray(y.samples,dtype=np.float32)
        require(y.sample_rate==rate and len(v)==len(x),"DPDFNet sample alignment differs; no silent padding")
        return v[None,:,None]
    return ["enhanced_speech"],rate*10,predict

def hdemucs(checkpoint,rate,channels):
    import torch
    from torchaudio.models import hdemucs_high
    require(rate==44100 and channels in (1,2),"Hybrid Demucs requires 44.1 kHz mono/stereo")
    names=["drums","bass","other","vocals"]
    torch.set_num_threads(2)
    model=hdemucs_high(sources=names).eval()
    model.load_state_dict(torch.load(checkpoint,map_location="cpu",weights_only=True),strict=True)
    def predict(x):
        stereo=np.repeat(x,2,axis=1) if channels==1 else x
        ref=stereo.mean(1);mean=float(ref.mean());std=float(ref.std())
        if np.max(np.abs(stereo))<1e-6:return np.zeros((4,len(x),channels))
        require(std>=1e-5 and std>=.1*np.sqrt(np.mean(stereo**2)),"Cancelling Demucs block")
        with torch.inference_mode():
            y=model(torch.from_numpy(((stereo-mean)/std).T[None].copy())).cpu().numpy()
        require(y.shape==(1,4,2,len(x)) and np.isfinite(y).all(),"Invalid Demucs output")
        y=y[0].transpose(0,2,1)*std
        return y.mean(2,keepdims=True) if channels==1 else y
    return names,rate*6,predict

def waveform(model,rate,channels,manifest):
    import onnx
    import onnxruntime as ort
    from onnx import TensorProto
    require(manifest["rate"]==rate and manifest["channels"]==channels,"Waveform geometry")
    names=manifest["outputs"];block=manifest["block_samples"]
    require(type(block) is int and rate<=block<=rate*20 and block%2==0 and
        isinstance(names,list) and 1<=len(names)<=8 and len(set(names))==len(names) and
        all(isinstance(n,str) and 0<len(n)<=64 for n in names),"Waveform contract")
    graph=onnx.load(str(model),load_external_data=False)
    # Reject externally stored tensors in all nested subgraphs and custom ops.
    def audit(g):
        for tensor in g.initializer:require(tensor.data_location!=TensorProto.EXTERNAL and not tensor.external_data,"External tensor")
        require(not g.sparse_initializer,"Sparse external tensor policy")
        for node in g.node:
            require(node.domain in ("","ai.onnx"),"Custom operator")
            for attr in node.attribute:
                if attr.HasField("t"):require(attr.t.data_location!=TensorProto.EXTERNAL and not attr.t.external_data,"External attribute tensor")
                for v in attr.tensors:require(v.data_location!=TensorProto.EXTERNAL and not v.external_data,"External attribute tensor")
                if attr.HasField("g"):audit(attr.g)
                for child in attr.graphs:audit(child)
    require(not graph.functions and not graph.training_info,"Model function policy")
    audit(graph.graph)
    opts=ort.SessionOptions();opts.intra_op_num_threads=2;opts.inter_op_num_threads=1
    session=ort.InferenceSession(str(model),sess_options=opts,providers=["CPUExecutionProvider"])
    ins,outs=session.get_inputs(),session.get_outputs()
    require(len(ins)==len(outs)==1 and ins[0].type==outs[0].type=="tensor(float)" and
        ins[0].shape==[1,channels,block] and outs[0].shape==[1,len(names),channels,block],"Waveform tensor contract")
    def predict(x):return session.run([outs[0].name],{ins[0].name:x.T[None].copy()})[0][0].transpose(0,2,1)
    return names,block,predict

def process(source,output,scratch,ffmpeg,ffprobe,model,expected,model_sha,method,manifest=None,max_seconds=3600):
    require(not output.exists() and digest(source)==expected and digest(model)==model_sha and
        model.stat().st_size<=2*1024**3 and 1<=max_seconds<=14400,"Trusted model/source policy")
    artifacts=[source,ffmpeg,ffprobe,model];before=[digest(p) for p in artifacts]
    rate,channels,layout=probe_audio(ffprobe,source,120)
    if method=="dpdfnet":names,block,predict=dpdfnet(model,rate,channels)
    elif method=="hdemucs":names,block,predict=hdemucs(model,rate,channels)
    elif method=="waveform":names,block,predict=waveform(model,rate,channels,manifest)
    else:raise ValueError("Unknown model method")
    require(rate<=96000,"Model rate policy")
    with tempfile.TemporaryDirectory(prefix="audio-neural-",dir=scratch) as tmp:
        root=Path(tmp);raw=root/"source.raw"
        n=decode_spool(ffmpeg,source,raw,rate,channels,max_seconds,3600)
        require(n>=rate and n*channels*4*(len(names)+2)<=MAX_BYTES and n*channels*3<0xffff0000,"Model spool disk budget")
        x=np.memmap(raw,dtype="<f4",mode="r",shape=(n,channels))
        outputs=[np.memmap(root/f"{i}.raw",dtype="<f4",mode="w+",shape=x.shape) for i in range(len(names))]
        try:
            overlap_process(x,outputs,rate,block,predict)
            if len(names)>1:
                residual=np.memmap(root/"residual.raw",dtype="<f4",mode="w+",shape=x.shape);outputs.append(residual)
                for i in range(0,n,32768):
                    residual[i:i+32768]=x[i:i+32768]-sum(y[i:i+32768] for y in outputs[:-1])
                residual.flush();names=names+["unexplained_residual"]
            peak=max(measure(y)["peak"] for y in outputs);gain=min(1.,.999/max(peak,1e-12))
            require(before==[digest(p) for p in artifacts],"Model dependency changed")
            output.mkdir();rows=[]
            for i,(name,y) in enumerate(zip(names,outputs)):
                path=output/f"component-{i+1}.wav";encode_wav(path,y,rate,gain)
                rows.append({"name":name,"path":path.name,"sha256":digest(path)})
            require(before==[digest(p) for p in artifacts],"Model dependency changed")
        finally:
            for y in outputs:y._mmap.close()
            x._mmap.close()
    return {"complete":True,"review_only":True,"mutation_authorized":False,"model_sha256":model_sha,
        "source_sha256":expected,"decoder_sha256":before[1],"probe_sha256":before[2],"rate":rate,
        "channels":channels,"source_layout":layout,"frames":n,"components":rows,"common_gain":gain,
        "method":method,"qualified_accuracy":False,"scope":"bounded_overlapping_offline_model_blocks"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","output","scratch","ffmpeg","ffprobe","model"):p.add_argument("--"+k,type=Path,required=True)
    for k in ("source-sha256","model-sha256","ffmpeg-sha256","ffprobe-sha256"):p.add_argument("--"+k,required=True)
    p.add_argument("--method",choices=("dpdfnet","waveform","hdemucs"),required=True);p.add_argument("--manifest",type=Path)
    p.add_argument("--manifest-sha256");p.add_argument("--max-seconds",type=int,default=3600)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    a=p.parse_args()
    require(digest(a.ffmpeg)==a.ffmpeg_sha256 and digest(a.ffprobe)==a.ffprobe_sha256,"Decoder digest")
    manifest=None
    if a.method=="waveform":
        require(a.manifest and a.manifest_sha256 and a.manifest.stat().st_size<=65536 and digest(a.manifest)==a.manifest_sha256,"Manifest digest")
        manifest=json.loads(a.manifest.read_text(encoding="utf-8"))
    result=process(a.source,a.output,a.scratch,a.ffmpeg,a.ffprobe,a.model,a.source_sha256,a.model_sha256,a.method,manifest,a.max_seconds)
    require(result["decoder_sha256"]==a.ffmpeg_sha256 and result["probe_sha256"]==a.ffprobe_sha256 and
        (manifest is None or digest(a.manifest)==a.manifest_sha256),"Model dependencies changed")
    with (a.output/"evidence.json").open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,allow_nan=False)
    print(json.dumps(result))
if __name__=="__main__":main()
