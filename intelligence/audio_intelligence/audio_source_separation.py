"""Bounded CPU instantaneous multichannel separation for trusted audio.

FastICA separates statistically independent sources when the mixing matrix
has full column rank. It does not solve general monaural music separation,
underdetermined mixtures, reverberation or arbitrary nonlinear remixing.
Never use external FFmpeg on untrusted library media.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
import numpy as np
from intelligence.audio_intelligence.audio_reference_quality import probe_audio,decode
from intelligence.perceptual_quality.quality_reference_review import digest,require

def decorrelate(w):
    values,vectors=np.linalg.eigh(w@w.T)
    require(np.min(values)>1e-12,"Degenerate ICA rotation")
    return (vectors*(1/np.sqrt(values)))@vectors.T@w

def separate(pcm,max_iterations=200,tolerance=1e-6):
    x=np.asarray(pcm,dtype=np.float64)
    require(x.ndim==2 and 2<=x.shape[1]<=8 and 8000<=len(x)<=6_000_000 and
        x.size<=24_000_000 and np.all(np.isfinite(x)) and np.max(np.abs(x))<=8 and
        10<=max_iterations<=500 and 0<tolerance<=1e-4,"Invalid bounded ICA signal")
    # Uniformly subsample for fitting; apply to every original PCM sample.
    stride=max(1,math.ceil(len(x)/200000))
    fit=x[::stride];mean=fit.mean(0)
    centered=fit-mean
    eigenvalues,eigenvectors=np.linalg.eigh(centered.T@centered/len(centered))
    require(eigenvalues[-1]>1e-9 and eigenvalues[0]/eigenvalues[-1]>=1e-5,
        "Rank-deficient or ill-conditioned mixture")
    whitening=eigenvectors/np.sqrt(eigenvalues)
    z=centered@whitening
    rng=np.random.default_rng(919)
    w=decorrelate(rng.normal(size=(x.shape[1],x.shape[1])))
    converged=False
    for iteration in range(max_iterations):
        u=z@w.T;g=np.tanh(u)
        updated=decorrelate(g.T@z/len(z)-(1-g*g).mean(0)[:,None]*w)
        error=float(np.max(np.abs(np.abs(np.diag(updated@w.T))-1)))
        w=updated
        if error<tolerance:converged=True;break
    require(converged,"ICA did not converge")
    transform=whitening@w.T
    components=(x-mean)@transform
    mixing=np.linalg.inv(transform)
    recovered=components@mixing+mean
    residual=float(np.sqrt(np.mean((recovered-x)**2)))
    require(residual<=1e-7 and np.all(np.isfinite(components)),"Invalid ICA reconstruction")
    # Orientation and amplitude of ICA components are arbitrary. Normalize
    # only for output, keep linear scale factors and mixing evidence.
    amplitude=np.maximum(np.max(np.abs(components),axis=0),1e-12)
    normalized=(components/amplitude).astype(np.float32)
    return normalized,{"iterations":iteration+1,"converged":True,"condition_ratio":float(eigenvalues[-1]/eigenvalues[0]),
        "reconstruction_rms":residual,"component_scales":amplitude.tolist(),"mixing":mixing.tolist(),"mean":mean.tolist(),
        "independent_source_identity_proven":False,"scope":"instantaneous_full_rank_linear_ica"}

def harmonic_percussive(pcm,rate):
    """Two complementary time-frequency masks, with shared channel weights."""
    from scipy.ndimage import median_filter
    x=np.asarray(pcm,dtype=np.float64)
    require(x.ndim==2 and 1<=x.shape[1]<=8 and 8000<=rate<=96000 and
        rate<=len(x)<=60*rate and x.size<=8_000_000 and np.isfinite(x).all() and
        np.max(np.abs(x))<=2,"Invalid HPSS geometry")
    n=2**round(math.log2(rate*.064));hop=n//4
    win=np.sqrt(np.hanning(n+1)[:-1])
    padded=np.pad(x,((n,n),(0,0)))
    starts=range(0,len(padded)-n+1,hop)
    require(len(starts)*(n//2+1)*x.shape[1]<=4_000_000,"HPSS spectral memory budget")
    spec=np.stack([np.fft.rfft(padded[i:i+n]*win[:,None],axis=0) for i in starts])
    magnitude=np.sqrt(np.sum(np.abs(spec)**2,axis=2))
    harmonic=median_filter(magnitude,size=(17,1),mode="nearest")
    percussive=median_filter(magnitude,size=(1,17),mode="nearest")
    mask=harmonic**2/np.maximum(harmonic**2+percussive**2,1e-20)
    out=np.zeros_like(padded);weight=np.zeros(len(padded))
    for k,i in enumerate(starts):
        out[i:i+n]+=np.fft.irfft(spec[k]*mask[k,:,None],n=n,axis=0)*win[:,None]
        weight[i:i+n]+=win*win
    require(np.min(weight[n:n+len(x)])>.1,"Incomplete HPSS reconstruction")
    h=out[n:n+len(x)]/weight[n:n+len(x),None]
    p=x-h
    require(np.isfinite(h).all() and np.isfinite(p).all(),"Invalid HPSS output")
    return np.stack([h,p],axis=0),{"scope":"harmonic_percussive_not_vocal_or_instrument_identity",
        "component_names":["harmonic","percussive"],"reconstruction_rms":float(np.sqrt(np.mean((h+p-x)**2))),
        "independent_source_identity_proven":False}

def separate_model(pcm,rate,model_path,expected,manifest):
    """Trusted waveform ONNX contract: [1,C,N] -> [1,S,C,N].

    Model preparation is external; no weights or universal stem identity
    are asserted. Fixed-size overlapping blocks, common window and a
    separately recorded residual; never silently normalize each stem.
    """
    import onnx
    import onnxruntime as ort
    from intelligence.audio_intelligence.audio_enhancement import geometry
    x=geometry(pcm,rate)
    require(digest(model_path)==expected and model_path.stat().st_size<=2*1024**3,"Model identity")
    require(manifest["rate"]==rate and manifest["channels"]==x.shape[1],"Model audio geometry")
    names=manifest["stems"];n=manifest["block_samples"]
    require(isinstance(names,list) and 2<=len(names)<=8 and len(set(names))==len(names) and
        all(isinstance(v,str) and 0<len(v)<=64 for v in names) and type(n) is int and
        rate<=n<=rate*10 and n%2==0 and len(names)*x.size<=16_000_000,"Stem budget")
    model=onnx.load(str(model_path),load_external_data=False)
    require(all(a.domain in ("","ai.onnx") for a in model.opset_import) and
        all(not t.external_data for t in model.graph.initializer),"External/custom ONNX data prohibited")
    opts=ort.SessionOptions();opts.intra_op_num_threads=2;opts.inter_op_num_threads=1
    session=ort.InferenceSession(str(model_path),sess_options=opts,providers=["CPUExecutionProvider"])
    inputs,outputs=session.get_inputs(),session.get_outputs()
    require(len(inputs)==len(outputs)==1 and inputs[0].type==outputs[0].type=="tensor(float)" and
        inputs[0].shape==[1,x.shape[1],n] and outputs[0].shape==[1,len(names),x.shape[1],n],"Wrong waveform model contract")
    hop=n//2;win=np.hanning(n+1)[:-1];padded=np.pad(x,((hop,n),(0,0)))
    result=np.zeros((len(names),len(padded),x.shape[1]),dtype=np.float64);weight=np.zeros(len(padded))
    for i in range(0,len(padded)-n+1,hop):
        block=padded[i:i+n].T[None].astype(np.float32)
        y=session.run([outputs[0].name],{inputs[0].name:block})[0]
        require(y.shape==(1,len(names),x.shape[1],n) and np.isfinite(y).all() and np.max(np.abs(y))<=8,"Invalid model output")
        result[:,i:i+n]+=y[0].transpose(0,2,1)*win[None,:,None]
        weight[i:i+n]+=win
    require(np.min(weight[hop:hop+len(x)])>.1,"Stem overlap incomplete")
    result=result[:,hop:hop+len(x)]/weight[None,hop:hop+len(x),None]
    residual=x-result.sum(0)
    require(digest(model_path)==expected,"Separation model changed")
    return np.concatenate([result,residual[None]],axis=0),{"scope":"trusted_waveform_onnx_stems_unqualified",
        "component_names":names+["unexplained_residual"],"model_sha256":expected,
        "residual_rms":float(np.sqrt(np.mean(residual**2))),"independent_source_identity_proven":False}

def separate_hdemucs(pcm,rate,checkpoint,expected):
    """Explicit local Hybrid Demucs checkpoint; no implicit downloads."""
    import torch
    from torchaudio.models import hdemucs_high
    from intelligence.audio_intelligence.audio_enhancement import geometry
    x=geometry(pcm,rate)
    require(rate==44100 and x.shape[1] in (1,2) and len(x)<=30*rate,
        "Hybrid Demucs requires 44.1 kHz mono/stereo and <=30 seconds")
    require(checkpoint.stat().st_size<=1024**3 and digest(checkpoint)==expected,"Hybrid Demucs checkpoint identity")
    names=["drums","bass","other","vocals"]
    torch.set_num_threads(2)
    model=hdemucs_high(sources=names).eval()
    state=torch.load(checkpoint,map_location="cpu",weights_only=True)
    model.load_state_dict(state,strict=True);del state
    stereo=np.repeat(x,2,axis=1) if x.shape[1]==1 else x
    reference=stereo.mean(1);mean=float(reference.mean());scale=float(reference.std())
    require(scale>1e-5 and scale>=.1*np.sqrt(np.mean(stereo**2)),"Silent or cancelling Hybrid Demucs input")
    n=rate*6;hop=n//2;win=np.hanning(n+1)[:-1]
    padded=np.pad((stereo-mean)/scale,((hop,n),(0,0)))
    result=np.zeros((4,len(padded),2),dtype=np.float64);weight=np.zeros(len(padded))
    with torch.inference_mode():
        for i in range(0,len(padded)-n+1,hop):
            y=model(torch.from_numpy(padded[i:i+n].T[None].astype(np.float32))).cpu().numpy()
            require(y.shape==(1,4,2,n) and np.isfinite(y).all() and np.max(np.abs(y))<=100,"Invalid Hybrid Demucs output")
            result[:,i:i+n]+=y[0].transpose(0,2,1)*win[None,:,None];weight[i:i+n]+=win
    require(np.min(weight[hop:hop+len(x)])>.1,"Stem overlap incomplete")
    result=result[:,hop:hop+len(x)]/weight[None,hop:hop+len(x),None]*scale
    if x.shape[1]==1:result=result.mean(2,keepdims=True)
    # Put DC and any unexplained energy in a separately labeled residual.
    residual=x-result.sum(0)
    require(digest(checkpoint)==expected,"Hybrid Demucs checkpoint changed")
    return np.concatenate([result,residual[None]],axis=0),{"scope":"hybrid_demucs_pretrained_unqualified",
        "component_names":names+["unexplained_residual"],"model_sha256":expected,
        "residual_rms":float(np.sqrt(np.mean(residual**2))),"independent_source_identity_proven":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("ffmpeg","ffprobe","source","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    p.add_argument("--max-seconds",type=int,default=30)
    p.add_argument("--method",choices=("ica","hpss","onnx","hdemucs"),default="ica")
    p.add_argument("--model",type=Path);p.add_argument("--model-sha256")
    p.add_argument("--model-manifest",type=Path);p.add_argument("--model-manifest-sha256")
    p.add_argument("--wav-derivatives",action="store_true")
    a=p.parse_args();require(1<=a.max_seconds<=60 and not a.output.exists(),"Invalid separation output")
    files=[x.resolve(strict=True) for x in (a.ffmpeg,a.ffprobe,a.source)]
    hashes=[digest(x) for x in files]
    rate,channels,layout=probe_audio(*files[1:],120)
    require((a.method!="ica" or channels>=2) and a.max_seconds*rate*channels<=24_000_000,"Separation memory policy")
    x=decode(files[0],files[2],rate,channels,a.max_seconds,120)
    if a.method=="ica":
        separated,evidence=separate(x)
        components=[separated[:,i] for i in range(channels)]
    elif a.method=="hpss":
        components,evidence=harmonic_percussive(x,rate)
    elif a.method=="hdemucs":
        require(a.model and a.model_sha256,"Explicit trusted Hybrid Demucs checkpoint required")
        components,evidence=separate_hdemucs(x,rate,a.model,a.model_sha256)
    else:
        require(all((a.model,a.model_sha256,a.model_manifest,a.model_manifest_sha256)) and
            a.model_manifest.stat().st_size<=65536 and digest(a.model_manifest)==a.model_manifest_sha256,"Explicit trusted model manifest required")
        components,evidence=separate_model(x,rate,a.model,a.model_sha256,json.loads(a.model_manifest.read_text(encoding="utf-8")))
        require(digest(a.model_manifest)==a.model_manifest_sha256,"Model manifest changed")
        evidence["model_manifest_sha256"]=a.model_manifest_sha256
    require([digest(x) for x in files]==hashes,"Separation source changed")
    a.output.mkdir()
    # Preserve original amplitude for HPSS/ONNX. ICA has arbitrary scales.
    for i,component in enumerate(components,1):
        with (a.output/f"component-{i}.npy").open("xb") as out:np.save(out,component.astype(np.float32),allow_pickle=False)
    if a.wav_derivatives:
        from intelligence.audio_intelligence.audio_enhancement import write_pcm24
        peak=max(float(np.max(np.abs(c))) for c in components)
        gain=min(1.,.999/max(peak,1e-9))
        for i,c in enumerate(components,1):
            pcm=np.asarray(c,dtype=np.float64)
            if pcm.ndim==1:pcm=pcm[:,None]
            write_pcm24(a.output/f"component-{i}.wav",pcm*gain,rate)
        evidence["wav_common_gain"]=gain
        evidence["wav_derivative_sha256"]={p.name:digest(p) for p in a.output.glob("*.wav")}
    require([digest(x) for x in files]==hashes,"Separation source changed before evidence")
    evidence.update(rate=rate,channels=channels,layout=layout,source_sha256=hashes[2],review_only=True,mutation_authorized=False)
    with (a.output/"evidence.json").open("x",encoding="utf-8") as out:json.dump(evidence,out,indent=2,allow_nan=False)
    print(json.dumps(evidence))
if __name__=="__main__":main()
