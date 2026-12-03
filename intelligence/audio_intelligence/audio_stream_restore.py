"""Bounded-memory, multi-pass restoration of explicitly trusted audio.

The input decoder is independent FFmpeg; never point it at untrusted media.
Raw PCM spools reside in a newly created private temporary directory.
Original files are never modified. Output is a new, verified PCM24 WAV.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import wave
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import digest,require,repair_clipped,repair_clicks,loudness_gain
from intelligence.audio_intelligence.audio_reference_quality import probe_audio,loudness

MAX_BYTES=8*1024**3
BLOCK=32768

def decode_spool(ffmpeg,source,raw,rate,channels,max_seconds,timeout):
    cap=min(MAX_BYTES,int(max_seconds*rate)*channels*4)
    import threading
    with raw.open("xb") as out, tempfile.TemporaryFile() as err:
        p=subprocess.Popen([str(ffmpeg),"-v","error","-nostdin","-xerror","-err_detect","explode",
            "-threads","1","-protocol_whitelist","file,pipe","-i",str(source),"-map","0:a:0",
            "-vn","-sn","-dn","-f","f32le","-acodec","pcm_f32le","-"],stdout=subprocess.PIPE,stderr=err)
        expired=threading.Event()
        def expire():
            expired.set()
            if p.poll() is None:p.kill()
        timer=threading.Timer(timeout,expire);timer.daemon=True;timer.start()
        try:
            total=0
            while True:
                block=p.stdout.read(min(1024*1024,cap-total+1))
                if not block:break
                total+=len(block)
                require(total<=cap,"Decode disk budget exceeded")
                out.write(block)
            code=p.wait(timeout=5)
            if code or expired.is_set():
                err.seek(0,2);err.seek(max(0,err.tell()-4096))
                raise ValueError(f"Trusted decoder exit {code}, timeout={expired.is_set()}: "+err.read(4096).decode(errors="replace"))
        finally:
            timer.cancel()
            if p.poll() is None:p.kill();p.wait()
            p.stdout.close()
    size=raw.stat().st_size
    require(0<size<=cap and size%(channels*4)==0,"Incomplete or oversized PCM spool")
    return size//(channels*4)

def chunks(x,block=BLOCK):
    for i in range(0,len(x),block):
        yield i,np.asarray(x[i:i+block],dtype=np.float64)

def basis(start,length,rate,dc,hum,harmonics):
    t=np.arange(start,start+length,dtype=np.float64)/rate
    cols=[np.ones(length)] if dc else []
    if hum:
        for k in range(1,harmonics+1):
            phase=2*np.pi*hum*k*t
            cols.extend((np.sin(phase),np.cos(phase)))
    return np.column_stack(cols) if cols else None

def fit_baseline(x,rate,dc,hum,harmonics):
    require(hum in (None,50,60) and 1<=harmonics<=5,"Hum policy")
    n=int(dc)+(2*harmonics if hum else 0)
    if not n:return None
    gram=np.zeros((n,n));rhs=np.zeros((n,x.shape[1]))
    for i,y in chunks(x):
        require(np.isfinite(y).all() and np.max(np.abs(y))<=8,"Invalid PCM")
        b=basis(i,len(y),rate,dc,hum,harmonics)
        gram+=b.T@b;rhs+=b.T@y
    require(np.linalg.cond(gram)<1e8,"Ill-conditioned global baseline")
    return np.linalg.solve(gram,rhs)

def restore_spool(x,out,rate,*,dc=False,hum=None,harmonics=3,noise_interval=None,strength=1.,repair=False,declick=False):
    require(x.ndim==2 and out.shape==x.shape and len(x)>=rate and 8000<=rate<=192000 and 1<=x.shape[1]<=8,
        "Invalid streaming geometry")
    require(dc or hum is not None or noise_interval is not None or repair or declick,"Select restoration operations")
    coeff=fit_baseline(x,rate,dc,hum,harmonics)
    # Fixed halo gives identical local repair decisions across block boundaries.
    halo=max(256,int(rate*.004))
    for i,y in chunks(x):
        lo=max(0,i-halo);hi=min(len(x),i+len(y)+halo)
        v=np.asarray(x[lo:hi],dtype=np.float64)
        require(np.isfinite(v).all() and np.max(np.abs(v))<=8,"Invalid PCM")
        if repair:v,_=repair_clipped(v,rate)
        if declick:v,_=repair_clicks(v,rate)
        if coeff is not None:v=v-basis(lo,len(v),rate,dc,hum,harmonics)@coeff
        out[i:i+len(y)]=v[i-lo:i-lo+len(y)]
    out.flush()
    if noise_interval is None:return
    require(0<strength<=2,"Noise strength")
    lo,hi=noise_interval
    require(math.isfinite(lo) and math.isfinite(hi) and 0<=lo<hi<=len(x)/rate and .2<=hi-lo<=60,"Noise interval")
    n=2**round(math.log2(rate*.032));hop=n//4;win=np.sqrt(np.hanning(n+1)[:-1])
    a,b=round(lo*rate),round(hi*rate)
    starts=range(a,b-n+1,hop);require(len(starts)>=2,"Noise profile too short")
    step=max(1,math.ceil(len(starts)/256))
    noise=np.median(np.stack([np.abs(np.fft.rfft(np.asarray(out[i:i+n])*win[:,None],axis=0))**2
        for i in starts[::step]]),axis=0).sum(1)
    # Sequential STFT overlap-add: keep only N samples of state and write
    # only finalized hops. Read each input window before writing earlier
    # samples into the same spool. The original block always begins at i.
    acc=np.zeros((n,x.shape[1]));weight=np.zeros(n);prev=None
    for start in range(-n,len(x),hop):
        frame=np.zeros_like(acc);lo=max(0,start);hi=min(len(x),start+n)
        if hi>lo:frame[lo-start:hi-start]=out[lo:hi]
        spec=np.fft.rfft(frame*win[:,None],axis=0)
        power=np.sum(np.abs(spec)**2,axis=1)
        gain=np.sqrt(np.maximum(.18**2,1-strength*noise/np.maximum(power,1e-20)))
        gain=np.convolve(np.pad(gain,1,mode="edge"),[.2,.6,.2],mode="valid")
        if prev is not None:gain=.75*gain+.25*prev
        prev=gain
        acc+=np.fft.irfft(spec*gain[:,None],n=n,axis=0)*win[:,None];weight+=win*win
        lo=max(0,start);hi=min(len(x),start+hop)
        if hi>lo:
            sl=slice(lo-start,hi-start)
            require(np.min(weight[sl])>.1,"Incomplete overlap-add")
            out[lo:hi]=acc[sl]/weight[sl,None]
        acc[:-hop]=acc[hop:];acc[-hop:]=0
        weight[:-hop]=weight[hop:];weight[-hop:]=0
    out.flush()

def encode_wav(path,x,rate,gain):
    require(0<gain<=4 and len(x)*x.shape[1]*3<0xffff0000,"RIFF output budget")
    with path.open("xb") as stream:
        with wave.open(stream,"wb") as f:
            f.setnchannels(x.shape[1]);f.setsampwidth(3);f.setframerate(rate)
            f.setnframes(len(x))
            for _,y in chunks(x):
                y*=gain
                require(np.isfinite(y).all() and np.max(np.abs(y))<=.999001,"Output peak bound")
                v=np.rint(y*8388608).astype(np.int32).ravel()
                f.writeframesraw(np.column_stack([v&255,(v>>8)&255,(v>>16)&255]).astype(np.uint8).tobytes())

def measure(x):
    peak=0.;energy=np.zeros(x.shape[1]);dc=np.zeros_like(energy)
    for _,y in chunks(x):
        require(np.isfinite(y).all() and np.max(np.abs(y))<=16,"Invalid streaming PCM")
        peak=max(peak,float(np.max(np.abs(y))));energy+=np.sum(y*y,axis=0);dc+=y.sum(0)
    return {"peak":peak,"rms":np.sqrt(energy/len(x)).tolist(),"dc":(dc/len(x)).tolist()}

def restore_file(source,output,ffmpeg,ffprobe,scratch,expected,*,max_seconds=3600,timeout=3600,
        dc=False,hum=None,harmonics=3,noise_interval=None,strength=1.,repair=False,declick=False,
        target_lufs=None,ceiling_dbtp=-1.):
    source=source.resolve(strict=True);output=output.resolve();scratch=scratch.resolve(strict=True)
    ffmpeg=ffmpeg.resolve(strict=True);ffprobe=ffprobe.resolve(strict=True)
    require(not output.exists() and output.suffix.lower()==".wav" and output!=source and
        1<=max_seconds<=14400 and 1<=timeout<=14400,"Output or processing policy")
    ids=[digest(v) for v in (source,ffmpeg,ffprobe)];require(ids[0]==expected,"Source digest")
    rate,channels,layout=probe_audio(ffprobe,source,min(timeout,120))
    require(8000<=rate<=192000 and 1<=channels<=8,"Unsupported stream")
    with tempfile.TemporaryDirectory(prefix="audio-stream-",dir=scratch) as tmp:
        root=Path(tmp);raw=root/"source.f32";processed=root/"restored.f32"
        n=decode_spool(ffmpeg,source,raw,rate,channels,max_seconds,timeout)
        require(n>=rate and n*channels*3<0xffff0000,"RIFF duration/size budget")
        x=np.memmap(raw,dtype="<f4",mode="r",shape=(n,channels))
        y=np.memmap(processed,dtype="<f4",mode="w+",shape=x.shape)
        try:
            before=measure(x)
            require(before["peak"]<=8,"Decoded amplitude bound")
            if dc or hum or noise_interval is not None or repair or declick:
                restore_spool(x,y,rate,dc=dc,hum=hum,harmonics=harmonics,noise_interval=noise_interval,
                    strength=strength,repair=repair,declick=declick)
            else:
                require(target_lufs is not None,"Select operations")
                for i,v in chunks(x):y[i:i+len(v)]=v
            after=measure(y);gain=min(1.,.999/max(after["peak"],1e-12));loud=None
            if target_lufs is not None:
                stage=root/"meter.wav";encode_wav(stage,y,rate,gain)
                measured=loudness(ffmpeg,stage,timeout)
                adjustment,_=loudness_gain(measured,target_lufs,ceiling_dbtp)
                gain=min(gain*adjustment,4.,.999/max(after["peak"],1e-12))
                loud={"before":measured,"target_lufs":target_lufs,"ceiling_dbtp":ceiling_dbtp}
            candidate=root/"candidate.wav";encode_wav(candidate,y,rate,gain)
            with wave.open(str(candidate),"rb") as f:
                require((f.getnframes(),f.getframerate(),f.getnchannels(),f.getsampwidth())==(n,rate,channels,3),"Output geometry")
            if loud is not None:
                m=loudness(ffmpeg,candidate,timeout)
                require(m["true_peak_dbtp"] is not None and m["true_peak_dbtp"]<=ceiling_dbtp+.02,"True peak gate")
                loud.update(after=m,target_reached=m["integrated_lufs"] is not None and abs(m["integrated_lufs"]-target_lufs)<=.5)
            require(ids==[digest(v) for v in (source,ffmpeg,ffprobe)],"Processing input changed")
            candidate_sha=digest(candidate)
            # No replace: hard-link publication within a volume, or exclusive
            # copy to the explicitly requested output on another volume.
            import shutil
            with candidate.open("rb") as src,output.open("xb") as dst:
                shutil.copyfileobj(src,dst,1024*1024);dst.flush();os.fsync(dst.fileno())
            require(digest(output)==candidate_sha and digest(source)==expected,"Published derivative mismatch")
        finally:
            y.flush();y._mmap.close();x._mmap.close()
    return {"complete":True,"review_only":True,"mutation_authorized":False,"source_sha256":expected,
        "output_sha256":candidate_sha,"decoder_sha256":ids[1],"probe_sha256":ids[2],"rate":rate,"channels":channels,
        "source_channel_layout":layout,"frames":n,"input":before,"processed_before_gain":after,"gain":gain,
        "loudness":loud,"scope":"bounded_disk_spooled_trusted_decode_and_streaming_dsp",
        "subjective_improvement_proven":False,"metadata_preservation_certified":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","output","report","ffmpeg","ffprobe","scratch"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True);p.add_argument("--source-sha256",required=True)
    p.add_argument("--ffmpeg-sha256",required=True);p.add_argument("--ffprobe-sha256",required=True)
    p.add_argument("--max-seconds",type=int,default=3600);p.add_argument("--timeout",type=int,default=3600)
    p.add_argument("--dc",action="store_true");p.add_argument("--hum",type=int,choices=(50,60))
    p.add_argument("--noise-interval",nargs=2,type=float);p.add_argument("--strength",type=float,default=1.)
    p.add_argument("--repair-short-clips",action="store_true");p.add_argument("--declick",action="store_true")
    p.add_argument("--target-lufs",type=float);p.add_argument("--ceiling-dbtp",type=float,default=-1.)
    a=p.parse_args();require(not a.report.exists() and a.report.resolve()!=a.output.resolve(),"Distinct report required")
    require(digest(a.ffmpeg)==a.ffmpeg_sha256 and digest(a.ffprobe)==a.ffprobe_sha256,"Trusted binary identity")
    result=restore_file(a.source,a.output,a.ffmpeg,a.ffprobe,a.scratch,a.source_sha256,max_seconds=a.max_seconds,
        timeout=a.timeout,dc=a.dc,hum=a.hum,noise_interval=a.noise_interval,strength=a.strength,
        repair=a.repair_short_clips,declick=a.declick,target_lufs=a.target_lufs,ceiling_dbtp=a.ceiling_dbtp)
    require(result["decoder_sha256"]==a.ffmpeg_sha256 and result["probe_sha256"]==a.ffprobe_sha256,"Binary changed")
    with a.report.open("x",encoding="utf-8") as f:json.dump(result,f,indent=2,allow_nan=False)
    print(json.dumps(result))
if __name__=="__main__":main()
