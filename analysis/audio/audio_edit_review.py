"""Bounded spectral sequence review of authenticated native audio fingerprints.

Tempo and pitch are separate hypotheses. Returned segments identify excerpts,
not duplicate files. Native features use 8 kHz mono; high-band information,
speaker identity, source separation and arbitrary polyphonic remix equivalence
are not established. Unknown and ambiguous evidence must not authorize deletion.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import bisect
import hashlib
import json
import math
from pathlib import Path
import subprocess
import numpy as np

HOP=.016
PITCH_LIMIT=(.70,1.42)
RATE_LIMIT=(.5,2.)
MAX_FRAMES=400000
STEP=8
MIN_POINTS=10
MAX_PROPOSALS=256

def require(ok,message):
    if not ok:raise ValueError(message)

def digest(path):
    with Path(path).open("rb") as stream:return hashlib.file_digest(stream,"sha256").hexdigest()

def load_native(obj):
    require(obj["schema"]==2 and obj["hop_ms"]==16 and len(obj["source_sha256"])==64,"Invalid native fingerprint")
    rows=obj["frames"]
    require(0<len(rows)<=MAX_FRAMES,"Audio observation budget")
    peak=np.empty(len(rows),dtype=np.int16)
    spectra=np.empty((len(rows),32),dtype=np.float32)
    for i,row in enumerate(rows):
        require(isinstance(row,list) and len(row)==2 and type(row[0]) is int and 0<=row[0]<512 and
                isinstance(row[1],str) and len(row[1])==64,"Invalid native spectral frame")
        values=np.frombuffer(bytes.fromhex(row[1]),dtype=np.uint8).astype(np.float32)
        energy=float(values@values)
        require((row[0]==0 and energy==0) or (row[0]>0 and 62000<=energy<=68000),"Invalid native spectral normalization")
        peak[i]=row[0];spectra[i]=values/255
    return peak,spectra

def observe(cli,workspace,worker,path):
    before=digest(path);worker_sha=digest(worker)
    command=[str(cli),"audio-fingerprint-appcontainer",str(workspace),str(worker),str(worker.stat().st_size),worker_sha,str(path)]
    proc=subprocess.run(command,capture_output=True,timeout=600)
    require(proc.returncode==0,f"Native audio exit {proc.returncode}: {proc.stderr.decode(errors='replace')[-4000:]}")
    obj=json.loads(proc.stdout)
    require(obj["source_sha256"]==before==digest(path) and digest(worker)==worker_sha,"Audio identity changed")
    return obj

def events(peak):
    # Stable dominant-frequency runs yield anchors independent of hop phase.
    # Noise-induced brief transitions do not become landmarks.
    out=[];start=0
    while start<len(peak):
        end=start+1
        center=int(peak[start])
        while end<len(peak) and abs(int(peak[end])-center)<=2:end+=1
        if end-start>=5 and center>=12:
            out.append((start,end,int(np.median(peak[start:end]))))
        start=end
    return out

def keys(ev):
    # Adjacent frequency ratios are invariant to a common pitch shift.
    # The two time gaps are checked separately by the hypothesis verifier.
    for i in range(len(ev)-2):
        a,b,c=ev[i:i+3]
        if a[2]==b[2] or b[2]==c[2] or a[2]<12 or b[2]<12 or c[2]<12:continue
        if max(b[0]-a[1],c[0]-b[1])>16:continue
        yield (round(24*math.log2(b[2]/a[2])),round(24*math.log2(c[2]/b[2]))),i

def proposals(a,b,max_work):
    ea,eb=events(a),events(b)
    postings={}
    for key,i in keys(ea):postings.setdefault(key,[]).append(i)
    votes={};work=0;frequent=0
    for key,j in keys(eb):
        for x in range(-1,2):
            for y in range(-1,2):
                bucket=postings.get((key[0]+x,key[1]+y),())
                if len(bucket)>256:
                    frequent+=1;continue
                for i in bucket:
                    work+=1
                    require(work<=max_work,"Audio landmark retrieval budget exceeded")
                    u,v=ea[i:i+3],eb[j:j+3]
                    pitch=float(np.median([z[2]/w[2] for w,z in zip(u,v)]))
                    rate=(u[2][0]-u[0][0])/(v[2][0]-v[0][0])
                    if not PITCH_LIMIT[0]<=pitch<=PITCH_LIMIT[1] or not RATE_LIMIT[0]<=rate<=RATE_LIMIT[1]:continue
                    if max(abs(z[2]-pitch*w[2]) for w,z in zip(u,v))>max(3,pitch*2):continue
                    # Quantized transform votes are only retrieval; continuous
                    # parameters are subsequently fitted on temporal evidence.
                    off=u[1][0]-rate*v[1][0]
                    k=(round(rate*40),round(48*math.log2(pitch)),round(off/8))
                    votes.setdefault(k,[]).append((rate,pitch,off,u[1][0],v[1][0]))
                    require(len(votes)<=65536,"Audio transform hypothesis budget exceeded")
    ordered=sorted(votes.values(),key=lambda z:(-len(z),z[0]))
    return ordered[:MAX_PROPOSALS],{"posting_work":work,"frequent_keys_skipped":frequent,
        "hypotheses":len(ordered),"hypotheses_pruned":max(0,len(ordered)-MAX_PROPOSALS)}

def shifted_spectrum(s,pitch):
    # Transport spectral energy, not magnitudes, with linear fractional
    # frequency-bin overlap approximation. Restrict to common passband.
    centers=(np.arange(32)+.5)/pitch-.5
    low=np.floor(centers).astype(int);f=centers-low
    p=s*s
    result=p[:,np.clip(low,0,31)]*(1-f)+p[:,np.clip(low+1,0,31)]*f
    mask=(centers>=0)&(centers<=31)
    return np.sqrt(np.maximum(result,0)),mask

def common_bandwidth(x):
    # Quantized 125 Hz bins cannot preserve sub-bin location under a pitch
    # transform. Compare both signals at the same broadened energy bandwidth.
    # The independently fitted spectral peak remains a strict constraint.
    power=x*x
    padded=np.pad(power,((0,0),(1,1)),mode="constant")
    return np.sqrt(.25*padded[:,:-2]+.5*padded[:,1:-1]+.25*padded[:,2:])

def verify_hypothesis(ap,af,bp,bf,votes,max_work):
    # Fit rate to landmark times only when sufficiently separated.
    v=np.asarray(votes,dtype=np.float64)
    rate,pitch,off=np.median(v[:,:3],axis=0)
    x,y=v[:,4],v[:,3]
    if len(v)>=2 and np.ptp(x)>=64:
        centered=x-x.mean()
        fitted=float(np.dot(centered,y-y.mean())/np.dot(centered,centered))
        if abs(fitted-rate)<=.06:
            rate=fitted;off=float(np.median(y-rate*x))
    require(RATE_LIMIT[0]-.01<=rate<=RATE_LIMIT[1]+.01,"Invalid fitted rate")
    begin=max(0,math.ceil(-off/rate));end=min(len(bp),math.floor((len(ap)-1-off)/rate)+1)
    if end-begin<MIN_POINTS*STEP:return [],0
    j=np.arange(begin,end,STEP,dtype=np.int64);i=np.rint(rate*j+off).astype(np.int64)
    work=len(j)*32*5*4
    require(work<=max_work,"Audio spectral verification budget exceeded")
    # Peak correspondence is independent of the coarsely warped spectrum.
    # Pick a local +/- two-hop timing tolerance, never count a missing point.
    scores=np.zeros(len(j),dtype=np.float64);chosen=i.copy()
    for delta in (0,-1,1,-2,2):
        ii=np.clip(i+delta,0,len(ap)-1)
        a,mask=shifted_spectrum(af[ii],pitch);b=common_bandwidth(bf[j])[:,mask];a=common_bandwidth(a)[:,mask]
        norm=np.linalg.norm(a,axis=1)*np.linalg.norm(b,axis=1)
        cosine=np.clip(np.divide(np.sum(a*b,axis=1),norm,out=np.zeros(len(j)),where=norm>1e-9),0,1)
        error=np.abs(ap[ii]*pitch-bp[j])
        score=np.where((ap[ii]>=12)&(bp[j]>=12)&(error<=np.maximum(3.,bp[j]*.018)),cosine,0)
        better=score>scores;scores[better]=score[better];chosen[better]=ii[better]
    # Repeated near-identical tone sequences must span different frequencies.
    # Trim to supported contiguous runs, allow one missed point, never count it.
    result=[];start=None;last=None;hits=[]
    def finish():
        if len(hits)<MIN_POINTS:return
        first,last_hit=hits[0],hits[-1];span=last_hit-first+1
        if len(hits)/span<.86 or len(np.unique(bp[j[hits]]//8))<4:return
        if float(np.mean(scores[hits]))<.86:return
        source_first=int(chosen[first]);source_last=int(chosen[last_hit])
        if source_last<=source_first:return
        result.append({"source_first":source_first,"source_last":source_last,"target_first":int(j[first]),
            "target_last":int(j[last_hit]),"matched_points":len(hits),"mean_similarity":float(np.mean(scores[hits])),
            "rate":float(rate),"pitch":float(pitch),"pitch_semitones":float(12*math.log2(pitch)),
            "target_support":len(hits)/span})
    for k,score in enumerate(scores):
        if score>=.82:
            if last is not None and k-last>2:finish();hits=[]
            hits.append(k);last=k
    finish()
    return result,work

def select_segments(segments):
    # Maximum supported nonoverlapping target intervals, source reuse allowed.
    # Exact only for the retrieved, verified segment set.
    seg=sorted(segments,key=lambda s:(s["target_last"],s["target_first"],s["source_first"],-s["matched_points"]))
    ends=[s["target_last"] for s in seg];dp=[(0,0.,0,())]
    for k,s in enumerate(seg):
        prior=dp[bisect.bisect_left(ends,s["target_first"],0,k)]
        candidate=(prior[0]+s["matched_points"],prior[1]+s["matched_points"]*s["mean_similarity"],prior[2]-1,prior[3]+(k,))
        dp.append(candidate if candidate[:3]>dp[-1][:3] else dp[-1])
    return [seg[k] for k in dp[-1][3]]

def review(left,right,max_work=20_000_000):
    ap,af=load_native(left);bp,bf=load_native(right)
    hypotheses,diagnostics=proposals(ap,bp,max_work)
    candidates=[];work=diagnostics["posting_work"]
    for votes in hypotheses:
        seg,charge=verify_hypothesis(ap,af,bp,bf,votes,max_work-work)
        work+=charge;candidates.extend(seg)
        require(len(candidates)<=4096,"Audio segment budget exceeded")
    selected=select_segments(candidates)
    ambiguous=False
    for s in selected:
        for other in candidates:
            if (abs(other["source_first"]-s["source_first"])>STEP*4 and
                min(other["target_last"],s["target_last"])-max(other["target_first"],s["target_first"])>=.8*(s["target_last"]-s["target_first"]) and
                other["matched_points"]>=.8*s["matched_points"] and other["mean_similarity"]>=s["mean_similarity"]-.025):
                ambiguous=True
    def coverage(side,n):
        mask=np.zeros(n,dtype=bool)
        for s in selected:
            mask[s[side+"_first"]:s[side+"_last"]+1]=True
        return float(mask.mean())
    return {"review_only":True,"mutation_authorized":False,"source_sha256":left["source_sha256"],
        "target_sha256":right["source_sha256"],"approximate_retrieval":True,"search_incomplete":False,
        "source_frames":len(ap),"target_frames":len(bp),"work":work,"retrieval":diagnostics,
        "ambiguous":ambiguous,"verified":bool(selected) and not ambiguous,"segments":selected,
        "source_interval_coverage":coverage("source",len(ap)),"target_interval_coverage":coverage("target",len(bp)),
        "scope":"dominant_frequency_landmarks_and_spectral_excerpts_not_full_track_equivalence"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("cli","worker","workspace","left","right","output"):p.add_argument("--"+k,type=Path,required=True)
    a=p.parse_args()
    require(not a.output.exists(),"Evidence output exists")
    x=observe(a.cli,a.workspace,a.worker,a.left);y=observe(a.cli,a.workspace,a.worker,a.right)
    result=review(x,y)
    require(digest(a.left)==x["source_sha256"] and digest(a.right)==y["source_sha256"],"Audio source changed")
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"verified":result["verified"],"report":str(a.output)}))

if __name__=="__main__":main()
