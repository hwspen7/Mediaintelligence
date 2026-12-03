"""Bounded restoration of clipped speech/music and single-channel late reverberation.

These are explicit estimated restorations, not recovery of unknown samples.
All outputs are candidates for listening and reference-based validation.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import numpy as np
from intelligence.audio_intelligence.audio_enhancement import require,geometry

def declip(x,rate,level=.98,max_ms=30,iterations=24):
    x=geometry(x,rate)
    require(.7<=level<=.9999 and 2<=max_ms<=50 and 4<=iterations<=40,"Declip policy")
    # Alternating projection of each short damaged region onto a local
    # low-dimensional DCT model and the known clipping inequalities.
    from scipy.fft import dct,idct
    y=x.copy();count=0;skipped=0
    limit=int(rate*max_ms/1000);context=max(128,int(rate*.025))
    for c in range(x.shape[1]):
        clipped=np.abs(x[:,c])>=level
        bounds=np.flatnonzero(np.diff(np.r_[False,clipped,False]))
        for lo,hi in zip(bounds[::2],bounds[1::2]):
            if hi-lo>limit or lo<context or hi+context>len(x):skipped+=hi-lo;continue
            a,b=lo-context,hi+context
            if np.count_nonzero(clipped[a:b])> (b-a)*.45:skipped+=hi-lo;continue
            original=x[a:b,c];mask=clipped[a:b];v=original.copy()
            known=~mask
            v[mask]=np.interp(np.flatnonzero(mask),np.flatnonzero(known),v[known])
            # Iteratively preserve energetic components and enforce reliable samples.
            for k in range(iterations):
                coeff=dct(v,norm="ortho")
                keep=max(8,int(len(v)*(.06+.12*k/max(1,iterations-1))))
                threshold=np.partition(np.abs(coeff),-keep)[-keep]
                coeff[np.abs(coeff)<threshold]=0
                v=idct(coeff,norm="ortho")
                v[known]=original[known]
                v[mask]=np.sign(original[mask])*np.maximum(level,np.sign(original[mask])*v[mask])
                v=np.clip(v,-2,2)
            y[lo:hi,c]=v[context:context+hi-lo];count+=hi-lo
    require(np.isfinite(y).all(),"Nonfinite declip")
    return y,{"estimated_samples":count,"unprocessed_clipped_samples":skipped,
        "scope":"bounded_sparse_dct_clipping_projection_not_original_waveform_recovery"}

def dereverb(x,rate,delay_frames=3,taps=8):
    x=geometry(x,rate)
    require(2<=delay_frames<=6 and 4<=taps<=12 and len(x)<=rate*45 and x.shape[1]<=2,"Dereverberation budget")
    # Single-/dual-channel per-frequency weighted delayed linear prediction.
    # Restrict to late reverberation; do not claim blind room impulse recovery.
    n=2**round(np.log2(rate*.032));hop=n//4;window=np.sqrt(np.hanning(n+1)[:-1])
    padded=np.pad(x,((n,n),(0,0)));starts=list(range(0,len(padded)-n+1,hop))
    require(len(starts)*(n//2+1)*x.shape[1]<=3_000_000,"Spectral memory budget")
    spec=np.stack([np.fft.rfft(padded[i:i+n]*window[:,None],axis=0) for i in starts])
    out=spec.copy();first=delay_frames+taps-1
    require(len(starts)>first+20,"Insufficient prediction support")
    for k in range(1,spec.shape[1]):
        for c in range(x.shape[1]):
            s=spec[:,k,c];target=s[first:]
            X=np.column_stack([s[first-delay_frames-j:len(s)-delay_frames-j] for j in range(taps)])
            power=np.abs(target)**2;floor=max(1e-12,float(np.mean(power))*.02)
            w=1/np.maximum(power,floor)
            gram=X.conj().T@(w[:,None]*X)
            reg=max(1e-9,float(np.trace(gram).real)/taps*.02)
            coef=np.linalg.solve(gram+reg*np.eye(taps),X.conj().T@(w*target))
            predicted=X@coef
            # Conservative bound on subtractive energy to avoid cancelling
            # all periodic content. Phase of each prediction is retained.
            cap=.65*np.abs(target)
            predicted*=np.minimum(1,cap/np.maximum(np.abs(predicted),1e-12))
            out[first:,k,c]=target-predicted
    y=np.zeros_like(padded);weight=np.zeros(len(padded))
    for i,s in zip(starts,out):
        y[i:i+n]+=np.fft.irfft(s,n=n,axis=0)*window[:,None];weight[i:i+n]+=window*window
    require(np.min(weight[n:n+len(x)])>.1,"Incomplete dereverb overlap")
    result=y[n:n+len(x)]/weight[n:n+len(x),None]
    require(np.isfinite(result).all(),"Nonfinite dereverb")
    return result,{"scope":"regularized_delayed_prediction_late_reverb_estimate",
        "delay_frames":delay_frames,"prediction_taps":taps,"subjective_improvement_proven":False}
