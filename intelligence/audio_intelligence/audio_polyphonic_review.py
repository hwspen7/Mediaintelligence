"""Multi-peak constellation matching for explicitly trusted PCM audio.

Fixed-rate, fixed-pitch excerpt containment even when a stronger unrelated
source is mixed in. Separate from the native tempo/pitch matcher; not an
arbitrary music identification or full-track equivalence oracle.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from collections import defaultdict,Counter
import json
from pathlib import Path
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import read_pcm,digest,require,geometry

RATE=8000
N=512
HOP=128
MAX_WORK=25_000_000
MAX_FRAMES=112500

def resample(x,rate):
    x=geometry(x,rate)
    # Anti-aliased rational resampling also accepts ordinary 44.1 kHz music.
    if rate==RATE:return x
    import math
    from scipy.signal import resample_poly
    g=math.gcd(rate,RATE)
    return resample_poly(x,RATE//g,rate//g,axis=0)

def peak_frames(x,stop=None):
    win=np.hanning(N)
    result=[]
    for start in range(0,min(len(x)-N+1,stop if stop is not None else len(x)),HOP):
        spectrum=np.sum(np.abs(np.fft.rfft(x[start:start+N]*win[:,None],axis=0))**2,axis=1)
        local=np.flatnonzero((spectrum[1:-1]>spectrum[:-2])&(spectrum[1:-1]>=spectrum[2:]))+1
        local=local[(local>=5)&(local<=185)]
        if len(local):
            local=local[spectrum[local]>=max(1e-7,spectrum[local].max()*.015)]
            local=sorted(sorted(local,key=lambda i:-spectrum[i])[:8])
        result.append(tuple(map(int,local)))
    return result

def peaks(x,rate):
    result=peak_frames(resample(x,rate))
    require(60<=len(result)<=MAX_FRAMES,"Fingerprint duration budget")
    return result

def peaks_file(path):
    """Bounded PCM decoding; keep a full second of resampling context."""
    import wave
    with wave.open(str(path),"rb") as f:
        rate,ch,width,n=f.getframerate(),f.getnchannels(),f.getsampwidth(),f.getnframes()
        require(8000<=rate<=96000 and 1<=ch<=8 and width in (2,3,4) and rate<=n<=rate*1800,
            "PCM constellation duration/format policy")
        result=[]
        for start in range(0,n,8*rate):
            lo=max(0,start-rate);hi=min(n,start+9*rate)
            f.setpos(lo);raw=f.readframes(hi-lo)
            require(len(raw)==(hi-lo)*ch*width,"Incomplete PCM block")
            if width==3:
                b=np.frombuffer(raw,dtype=np.uint8).reshape(-1,3).astype(np.int32)
                v=(b[:,0]|(b[:,1]<<8)|(b[:,2]<<16));v=(v^0x800000)-0x800000
            else:v=np.frombuffer(raw,dtype="<i2" if width==2 else "<i4")
            x=v.reshape(-1,ch).astype(np.float64)/(2**(width*8-1))
            y=resample(x,rate)
            offset=(start-lo)*RATE//rate
            # Exclude frames touching padding at the actual EOF.
            valid=(n-start)*RATE//rate
            result.extend(peak_frames(y[offset:offset+valid],8*RATE))
            require(len(result)<=MAX_FRAMES,"Fingerprint duration budget")
        require(60<=len(result)<=MAX_FRAMES,"Fingerprint duration budget")
        return result

def landmarks(frames):
    # Two simultaneous frequencies and a third frequency 16 hops later.
    # Quantized frequencies are deliberately narrow; this channel is not
    # tempo/pitch invariant. Suppress stationary common constellations.
    result=defaultdict(list);work=0
    for i in range(0,len(frames)-16,4):
        row=frames[i];later=frames[i+16]
        for j,a in enumerate(row):
            for b in row[j+1:]:
                if b-a<4:continue
                for c in later:
                    if abs(c-a)<3 or abs(c-b)<3:continue
                    work+=1
                    require(work<=5_000_000,"Constellation construction budget")
                    key=(a//2,b//2,c//2)
                    if len(result[key])<=32:result[key].append(i)
    return result

def compare(source,target,max_work=MAX_WORK):
    require(0<max_work<=MAX_WORK,"Invalid constellation work budget")
    require(60<=len(source)<=MAX_FRAMES and 60<=len(target)<=MAX_FRAMES,"Invalid timeline")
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

def build_library(db,root,max_postings=2_000_000,max_pairs=100_000):
    """Add independent polyphonic evidence to the existing audio catalog.

    Explicitly trusted PCM WAV only. Unsupported geometry fails closed;
    non-WAV files remain covered by the original native index.
    """
    root=Path(root).resolve(strict=True)
    require(root.is_dir(),"Polyphonic library root must be a directory")
    db.executescript("""
    CREATE TABLE poly_feature(sha TEXT PRIMARY KEY,frames TEXT NOT NULL);
    CREATE TABLE poly_posting(key INTEGER NOT NULL,sha TEXT NOT NULL,ordinal INTEGER NOT NULL,PRIMARY KEY(key,sha,ordinal));
    CREATE TABLE poly_candidate(a INTEGER NOT NULL,b INTEGER NOT NULL,PRIMARY KEY(a,b),CHECK(a<b));
    CREATE TABLE poly_edge(a INTEGER NOT NULL,b INTEGER NOT NULL,evidence TEXT NOT NULL,PRIMARY KEY(a,b),CHECK(a<b));
    """)
    n=0;postings=0;skipped=0
    for path,sha in db.execute("SELECT path,sha FROM file ORDER BY id"):
        if Path(path).suffix.lower()!=".wav":skipped+=1;continue
        source=(root/path).resolve(strict=True)
        require(source.is_relative_to(root) and digest(source)==sha,"Polyphonic source changed")
        n+=1
        if db.execute("SELECT 1 FROM poly_feature WHERE sha=?",(sha,)).fetchone():continue
        frames=peaks_file(source)
        require(digest(source)==sha,"Polyphonic source changed during decode")
        db.execute("INSERT INTO poly_feature VALUES(?,?)",(sha,json.dumps(frames,separators=(",",":"))))
        for (a,b,c),positions in landmarks(frames).items():
            if len(positions)>32:continue
            key=(a*128+b)*128+c
            values=set(positions);postings+=len(values)
            require(postings<=max_postings,"Polyphonic posting budget")
            db.executemany("INSERT INTO poly_posting VALUES(?,?,?)",((key,sha,i) for i in values))
    # Bound posting joins before executing SQL. Common keys contribute
    # no evidence; exact byte copies bypass approximate candidate retrieval.
    db.execute("CREATE TEMP TABLE poly_keys AS SELECT key,count(*) AS n FROM poly_posting GROUP BY key HAVING count(*)<=64")
    join_work=db.execute("SELECT coalesce(sum(n*(n-1)/2),0) FROM poly_keys").fetchone()[0]
    require(join_work<=10*max_postings,"Polyphonic posting join budget")
    db.execute("""INSERT INTO poly_candidate
        SELECT min(a.id,b.id),max(a.id,b.id) FROM file a JOIN file b ON a.sha=b.sha AND a.id<b.id
        JOIN poly_feature f ON f.sha=a.sha
        WHERE lower(substr(a.path,-4))='.wav' AND lower(substr(b.path,-4))='.wav' LIMIT ?""",(max_pairs+1,))
    require(db.execute("SELECT count(*) FROM poly_candidate").fetchone()[0]<=max_pairs,"Polyphonic exact pair budget")
    # Two independently timed constellation keys, at a consistent offset.
    db.execute("""CREATE TEMP TABLE poly_vote AS SELECT p.sha AS l,q.sha AS r,q.ordinal-p.ordinal AS offset
        FROM poly_keys k JOIN poly_posting p ON p.key=k.key JOIN poly_posting q ON q.key=k.key AND p.sha<q.sha
        GROUP BY p.sha,q.sha,q.ordinal-p.ordinal HAVING count(DISTINCT p.key)>=2""")
    remaining=max_pairs-db.execute("SELECT count(*) FROM poly_candidate").fetchone()[0]
    db.execute("""INSERT OR IGNORE INTO poly_candidate SELECT DISTINCT min(a.id,b.id),max(a.id,b.id)
        FROM poly_vote v JOIN file a ON a.sha=v.l JOIN file b ON b.sha=v.r
        WHERE lower(substr(a.path,-4))='.wav' AND lower(substr(b.path,-4))='.wav' AND NOT EXISTS
        (SELECT 1 FROM poly_candidate c WHERE c.a=min(a.id,b.id) AND c.b=max(a.id,b.id)) LIMIT ?""",(remaining+1,))
    count=db.execute("SELECT count(*) FROM poly_candidate").fetchone()[0]
    require(count<=max_pairs,"Polyphonic candidate budget")
    verify_work=0;verified=0
    for a,b,ls,rs in db.execute("SELECT c.a,c.b,l.sha,r.sha FROM poly_candidate c JOIN file l ON l.id=c.a JOIN file r ON r.id=c.b ORDER BY c.a,c.b"):
        left=json.loads(db.execute("SELECT frames FROM poly_feature WHERE sha=?",(ls,)).fetchone()[0])
        right=json.loads(db.execute("SELECT frames FROM poly_feature WHERE sha=?",(rs,)).fetchone()[0])
        f=compare([tuple(x) for x in left],[tuple(x) for x in right])
        g=compare([tuple(x) for x in right],[tuple(x) for x in left])
        verify_work+=f["work"]+g["work"]
        require(verify_work<=100*max_postings,"Polyphonic total verification budget")
        if f["verified"] or g["verified"]:
            db.execute("INSERT INTO poly_edge VALUES(?,?,?)",(a,b,json.dumps({"forward":f,"backward":g},allow_nan=False)));verified+=1
    db.commit()
    return {"trusted_pcm_files":n,"non_wav_files_skipped":skipped,"postings":postings,"join_work":join_work,
        "candidates":count,"verified_pairs":verified,"verification_work":verify_work,"approximate_retrieval":True}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","target","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-pcm",action="store_true",required=True)
    a=p.parse_args();require(not a.output.exists(),"Evidence exists")
    source=a.source.resolve(strict=True);target=a.target.resolve(strict=True)
    hashes=[digest(source),digest(target)]
    result=compare(peaks_file(source),peaks_file(target))
    require([digest(source),digest(target)]==hashes,"Source changed")
    result.update(source_sha256=hashes[0],target_sha256=hashes[1])
    with a.output.open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,allow_nan=False)
    print(json.dumps(result))
if __name__=="__main__":main()
