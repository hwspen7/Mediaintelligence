"""Bounded CPU instantaneous multichannel separation for trusted audio.

FastICA separates statistically independent sources when the mixing matrix
has full column rank. It does not solve general monaural music separation,
underdetermined mixtures, reverberation or arbitrary nonlinear remixing.
Never use external FFmpeg on untrusted library media.
"""
import argparse
import json
import math
from pathlib import Path
import numpy as np
from audio_reference_quality import probe_audio,decode
from quality_reference_review import digest,require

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

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("ffmpeg","ffprobe","source","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    p.add_argument("--max-seconds",type=int,default=30)
    a=p.parse_args();require(1<=a.max_seconds<=60 and not a.output.exists(),"Invalid separation output")
    files=[x.resolve(strict=True) for x in (a.ffmpeg,a.ffprobe,a.source)]
    hashes=[digest(x) for x in files]
    rate,channels,layout=probe_audio(*files[1:],120)
    require(channels>=2 and a.max_seconds*rate*channels<=24_000_000,"Separation memory policy")
    x=decode(files[0],files[2],rate,channels,a.max_seconds,120)
    separated,evidence=separate(x)
    require([digest(x) for x in files]==hashes,"Separation source changed")
    a.output.mkdir()
    # Store normalized PCM arrays, not claimed original isolated source files.
    for i in range(channels):
        with (a.output/f"component-{i+1}.npy").open("xb") as out:np.save(out,separated[:,i],allow_pickle=False)
    evidence.update(rate=rate,channels=channels,layout=layout,source_sha256=hashes[2],review_only=True,mutation_authorized=False)
    with (a.output/"evidence.json").open("x",encoding="utf-8") as out:json.dump(evidence,out,indent=2,allow_nan=False)
    print(json.dumps(evidence))
if __name__=="__main__":main()
