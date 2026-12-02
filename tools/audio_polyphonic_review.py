"""Multi-peak constellation matching for explicitly trusted PCM audio.

Fixed-rate, fixed-pitch excerpt containment even when a stronger unrelated
source is mixed in. Separate from the native tempo/pitch matcher; not an
arbitrary music identification or full-track equivalence oracle.
"""
import argparse
from collections import defaultdict,Counter
import json
from pathlib import Path
import numpy as np
from audio_enhancement import read_pcm,digest,require,geometry

RATE=8000
N=512
HOP=128
MAX_WORK=3_000_000

def resample(x,rate):
    x=geometry(x,rate)
    require(rate%RATE==0,"Constellation rate must be an integer multiple of 8 kHz")
    # Box prefilter; usable band restricted below 3 kHz.
    factor=rate//RATE
    x=x[:len(x)//factor*factor].reshape(-1,factor,x.shape[1]).mean(1)
    return x

def peaks(x,rate):
    x=resample(x,rate);win=np.hanning(N)
    result=[]
    for start in range(0,len(x)-N+1,HOP):
        spectrum=np.sum(np.abs(np.fft.rfft(x[start:start+N]*win[:,None],axis=0))**2,axis=1)
        local=np.flatnonzero((spectrum[1:-1]>spectrum[:-2])&(spectrum[1:-1]>=spectrum[2:]))+1
        local=local[(local>=5)&(local<=185)]
        if len(local):
            local=local[spectrum[local]>=max(1e-7,spectrum[local].max()*.015)]
            local=sorted(sorted(local,key=lambda i:-spectrum[i])[:8])
        result.append(tuple(map(int,local)))
    require(60<=len(result)<=7500,"Fingerprint duration budget")
    return result

def landmarks(frames):
    # Two simultaneous frequencies and a third frequency 16 hops later.
    # Quantized frequencies are deliberately narrow; this channel is not
    # tempo/pitch invariant. Suppress stationary common constellations.
    result=defaultdict(list)
    for i in range(0,len(frames)-16,4):
        row=frames[i];later=frames[i+16]
        for j,a in enumerate(row):
            for b in row[j+1:]:
                if b-a<4:continue
                for c in later:
                    if abs(c-a)<3 or abs(c-b)<3:continue
                    result[(a//2,b//2,c//2)].append(i)
    return result

def compare(source,target,max_work=MAX_WORK):
    require(0<max_work<=MAX_WORK,"Invalid constellation work budget")
    require(60<=len(source)<=7500 and 60<=len(target)<=7500,"Invalid timeline")
    a,b=landmarks(source),landmarks(target)
    votes=Counter();work=0;skipped=0
    for key,origins in a.items():
        dest=b.get(key,[])
        if not dest:continue
        if len(origins)>32 or len(dest)>32:skipped+=1;continue
        for i in origins:
            for j in dest:
                work+=1
                require(work<=max_work,"Constellation budget exceeded")
                votes[j-i]+=1
    # Independent frame verification, not the landmark vote score.
    candidates=[]
    for offset,count in votes.most_common(32):
        if count<12:continue
        start=max(0,-offset);end=min(len(source),len(target)-offset)
        if end-start<125:continue
        hit=[]
        for i in range(start,end):
            left=source[i];right=target[i+offset]
            work+=max(1,len(left)*len(right))
            require(work<=max_work,"Constellation verification budget exceeded")
            matched=sum(any(abs(x-y)<=1 for y in right) for x in left)
            hit.append(len(left)>=2 and matched>=2 and matched/len(left)>=.66)
        # Trim weak ends and separate unsupported regions; tolerate brief
        # spectral changes, but require 80% verified frames in a span.
        positions=np.flatnonzero(hit)
        if not len(positions):continue
        cuts=np.flatnonzero(np.diff(positions)>8)+1
        for run in np.split(positions,cuts):
            lo,hi=int(run[0])+start,int(run[-1])+start+1
            support=len(run)/(hi-lo)
            patterns={source[i] for i in range(lo,hi) if hit[i-start]}
            if hi-lo>=125 and support>=.8 and len(patterns)>=12:
                candidates.append({"source_first":lo,"source_last":hi-1,
                    "target_first":lo+offset,"target_last":hi-1+offset,"support":support,
                    "matched_frames":len(run),"distinct_peak_patterns":len(patterns),"offset_hops":offset})
    candidates.sort(key=lambda x:-x["matched_frames"])
    selected=[];ambiguous=False
    for x in candidates:
        conflicts=[y for y in selected if max(x["target_first"],y["target_first"])<=min(x["target_last"],y["target_last"])]
        if conflicts:
            if any(abs(x["offset_hops"]-y["offset_hops"])>8 and x["matched_frames"]>=.9*y["matched_frames"] for y in conflicts):
                ambiguous=True
            continue
        selected.append(x)
    selected.sort(key=lambda x:x["target_first"])
    return {"verified":bool(selected) and not ambiguous,"ambiguous":ambiguous,"segments":selected,
        "hop_seconds":HOP/RATE,"verified_target_fraction":sum(x["matched_frames"] for x in selected)/len(target),
        "work":work,"frequent_keys_skipped":skipped,"approximate_retrieval":True,
        "review_only":True,"mutation_authorized":False,"whole_track_equivalence_proven":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","target","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-pcm",action="store_true",required=True)
    a=p.parse_args();require(not a.output.exists(),"Evidence exists")
    source=a.source.resolve(strict=True);target=a.target.resolve(strict=True)
    hashes=[digest(source),digest(target)]
    x,rx=read_pcm(source);y,ry=read_pcm(target)
    result=compare(peaks(x,rx),peaks(y,ry))
    require([digest(source),digest(target)]==hashes,"Source changed")
    result.update(source_sha256=hashes[0],target_sha256=hashes[1])
    with a.output.open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,allow_nan=False)
    print(json.dumps(result))
if __name__=="__main__":main()
