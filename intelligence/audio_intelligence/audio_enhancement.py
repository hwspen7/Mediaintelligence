"""Explicit, non-destructive PCM restoration for trusted audio.

No automatic repair or replacement of a library file. Noise intervals and
hum frequency must be supplied by the operator. Output is lossless PCM24,
not invented high-frequency detail or a guarantee of subjective improvement.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import math
from pathlib import Path
import wave
import numpy as np

def require(ok,message):
    if not ok:raise ValueError(message)

def digest(path):
    with path.open("rb") as f:return hashlib.file_digest(f,"sha256").hexdigest()

def read_pcm(path,max_seconds=120):
    with wave.open(str(path),"rb") as f:
        rate,channels,width,n=f.getframerate(),f.getnchannels(),f.getsampwidth(),f.getnframes()
        require(8000<=rate<=96000 and 1<=channels<=8 and width in (2,3,4) and
            rate<=n<=max_seconds*rate and n*channels<=8_000_000,"Unsupported PCM or sample budget")
        raw=f.readframes(n)
        require(len(raw)==n*channels*width,"Truncated PCM")
    if width==3:
        b=np.frombuffer(raw,dtype=np.uint8).reshape(-1,3).astype(np.int32)
        v=b[:,0]|(b[:,1]<<8)|(b[:,2]<<16)
        v=(v^0x800000)-0x800000
    else:v=np.frombuffer(raw,dtype="<i2" if width==2 else "<i4")
    return v.reshape(n,channels).astype(np.float64)/(2**(8*width-1)),rate

def geometry(x,rate):
    x=np.asarray(x,dtype=np.float64)
    require(x.ndim==2 and 1<=x.shape[1]<=8 and 8000<=rate<=96000 and
        rate<=len(x)<=120*rate and x.size<=8_000_000 and
        np.isfinite(x).all() and np.max(np.abs(x))<=2,"Invalid audio geometry")
    return x

def diagnostics(x):
    return {"peak":float(np.max(np.abs(x))),"rms":np.sqrt(np.mean(x*x,axis=0)).tolist(),
        "dc":x.mean(0).tolist(),"clipped_fraction":np.mean(np.abs(x)>=.999,axis=0).tolist()}

def remove_hum(x,rate,hz,harmonics):
    require(hz in (50,60) and 1<=harmonics<=5,"Invalid explicit hum frequency")
    y=x.copy();time=np.arange(len(x))/rate
    for h in range(1,harmonics+1):
        phase=2*np.pi*hz*h*time
        basis=np.column_stack([np.cos(phase),np.sin(phase)])
        coeff=np.linalg.solve(basis.T@basis,basis.T@y)
        y-=basis@coeff
    return y

def repair_clipped(x,rate,max_ms=1.):
    require(0<max_ms<=2,"Clipped-run bound")
    y=x.copy();count=0;limit=max(1,int(rate*max_ms/1000))
    for ch in range(x.shape[1]):
        bad=np.abs(x[:,ch])>=.999
        transitions=np.flatnonzero(np.diff(np.r_[False,bad,False]))
        for lo,hi in zip(transitions[::2],transitions[1::2]):
            # Short bounded interpolation only; long plateaus cannot recover.
            if lo==0 or hi==len(x) or hi-lo>limit:continue
            y[lo:hi,ch]=np.linspace(x[lo-1,ch],x[hi,ch],hi-lo+2)[1:-1]
            count+=hi-lo
    return y,count

def repair_clicks(x,rate,threshold=12.):
    """Explicit conservative single-sample impulse interpolation.

    Use both surrounding first differences and a local robust residual.
    A transient is not necessarily damage; no automatic enablement.
    """
    from scipy.ndimage import median_filter
    require(math.isfinite(threshold) and 8<=threshold<=30,"Click threshold policy")
    y=x.copy();repaired=0
    width=max(9,2*int(rate*.0005)+1)
    for ch in range(x.shape[1]):
        v=x[:,ch];median=median_filter(v,size=width,mode="nearest")
        residual=np.abs(v-median)
        scale=1.4826*median_filter(residual,size=width,mode="nearest")
        indices=np.flatnonzero((residual>threshold*np.maximum(scale,.003))&(residual>.10))
        for i in indices:
            if i<2 or i>=len(v)-2:continue
            local=max(abs(v[i-1]-v[i-2]),abs(v[i+2]-v[i+1]),.003)
            if (abs(v[i-1]-v[i+1])<=3*local and
                min(abs(v[i]-v[i-1]),abs(v[i]-v[i+1]))>threshold*local):
                y[i,ch]=(v[i-1]+v[i+1])/2;repaired+=1
    return y,repaired

def spectral_denoise(x,rate,noise_interval,strength=1.0,floor=.18):
    require(0<strength<=2 and .08<=floor<=1,"Invalid spectral suppression")
    lo,hi=noise_interval
    require(math.isfinite(lo) and math.isfinite(hi) and 0<=lo<hi<=len(x)/rate and hi-lo>=.2,"Noise-only interval required")
    n=2**round(math.log2(rate*.032));hop=n//4
    win=np.sqrt(np.hanning(n+1)[:-1])
    a,b=round(lo*rate),round(hi*rate)
    require(b-a>=2*n,"Noise profile too short")
    # Bound the profile sample count without a full-signal STFT allocation.
    starts=np.arange(a,b-n+1,hop);starts=starts[::max(1,math.ceil(len(starts)/512))]
    profile=np.median(np.stack([np.abs(np.fft.rfft(x[i:i+n]*win[:,None],axis=0))**2 for i in starts]),axis=0)
    padded=np.pad(x,((n,n),(0,0)));out=np.zeros_like(padded);weight=np.zeros(len(padded))
    # Joint channel attenuation preserves stereo balance and interchannel phase.
    noise=profile.sum(axis=1);prev=None
    for i in range(0,len(padded)-n+1,hop):
        spec=np.fft.rfft(padded[i:i+n]*win[:,None],axis=0)
        power=np.sum(np.abs(spec)**2,axis=1)
        gain=np.sqrt(np.maximum(floor**2,1-strength*noise/np.maximum(power,1e-20)))
        gain=np.convolve(np.pad(gain,1,mode="edge"),[.2,.6,.2],mode="valid")
        if prev is not None:gain=.75*gain+.25*prev
        prev=gain
        out[i:i+n]+=np.fft.irfft(spec*gain[:,None],n=n,axis=0)*win[:,None]
        weight[i:i+n]+=win*win
    require(np.min(weight[n:n+len(x)])>.1,"Incomplete spectral reconstruction")
    return out[n:n+len(x)]/weight[n:n+len(x),None]

def enhance(x,rate,*,dc=False,hum=None,harmonics=3,noise_interval=None,strength=1.,repair=False,declick=False,peak_db=None):
    x=geometry(x,rate);y=x.copy();steps=[];repaired=0;clicks=0
    require(dc or hum is not None or noise_interval is not None or repair or declick or peak_db is not None,"Select explicit restoration operations")
    if repair:y,repaired=repair_clipped(y,rate);steps.append("short_clip_interpolation")
    if declick:y,clicks=repair_clicks(y,rate);steps.append("isolated_click_interpolation")
    if dc:y-=y.mean(0);steps.append("dc_removal")
    if hum is not None:y=remove_hum(y,rate,hum,harmonics);steps.append("explicit_hum_subtraction")
    if noise_interval is not None:y=spectral_denoise(y,rate,noise_interval,strength);steps.append("profile_spectral_denoise")
    peak=float(np.max(np.abs(y)));gain=1.
    if peak_db is not None:
        require(math.isfinite(peak_db) and -24<=peak_db<=-1,"Invalid sample peak target")
        if peak>1e-9:gain=min(4.,10**(peak_db/20)/peak)
        steps.append("sample_peak_normalization")
    if peak*gain>.999:gain=min(gain,.999/peak)
    y*=gain
    require(np.isfinite(y).all() and y.shape==x.shape and np.max(np.abs(y))<=.99900001,"Invalid restoration result")
    return y,{"operations":steps,"short_clip_samples_repaired":repaired,"click_samples_repaired":clicks,"linear_gain":gain,
        "before":diagnostics(x),"after":diagnostics(y),"sample_count":len(y),"rate":rate,"channels":y.shape[1],
        "subjective_improvement_proven":False,"true_peak_limited":False,"original_detail_recovered":False}

def write_pcm24(path,x,rate):
    x=geometry(x,rate)
    require(np.max(np.abs(x))<=.99900001,"PCM24 amplitude bound")
    v=np.rint(x*8388608).astype(np.int32).ravel()
    b=np.column_stack([v&255,(v>>8)&255,(v>>16)&255]).astype(np.uint8)
    with path.open("xb") as stream:
        with wave.open(stream,"wb") as f:
            f.setnchannels(x.shape[1]);f.setsampwidth(3);f.setframerate(rate);f.writeframes(b.tobytes())

def loudness_gain(measured,target_lufs,ceiling_dbtp):
    require(math.isfinite(target_lufs) and -36<=target_lufs<=-12 and
        math.isfinite(ceiling_dbtp) and -6<=ceiling_dbtp<=-1,"Loudness target policy")
    lu=measured["integrated_lufs"];tp=measured["true_peak_dbtp"]
    require(lu is not None and tp is not None and math.isfinite(lu) and math.isfinite(tp),"Silent or unmeasurable audio")
    requested=target_lufs-lu
    # Leave margin for quantization and independent meter rounding.
    gain_db=min(requested,ceiling_dbtp-tp-.1,12.)
    require(gain_db>=-60,"Excessive attenuation")
    return 10**(gain_db/20),gain_db

def normalize_loudness(x,rate,ffmpeg,target_lufs,ceiling_dbtp):
    from tempfile import TemporaryDirectory
    from intelligence.audio_intelligence.audio_reference_quality import loudness
    x=geometry(x,rate);ffmpeg=ffmpeg.resolve(strict=True);identity=digest(ffmpeg)
    require(np.max(np.abs(x))<=.99900001,"PCM staging peak")
    with TemporaryDirectory() as tmp:
        root=Path(tmp);before=root/"before.wav";after=root/"after.wav"
        write_pcm24(before,x,rate)
        measured=loudness(ffmpeg,before,120)
        gain,gain_db=loudness_gain(measured,target_lufs,ceiling_dbtp)
        # Conservative sample-domain ceiling in addition to measured true peak.
        peak=float(np.max(np.abs(x)))
        if peak*gain>.999:gain=.999/peak;gain_db=20*math.log10(gain)
        y=x*gain
        write_pcm24(after,y,rate)
        result=loudness(ffmpeg,after,120)
        require(result["true_peak_dbtp"] is not None and result["true_peak_dbtp"]<=ceiling_dbtp+.02,
            "Independent true peak ceiling not satisfied")
        require(digest(ffmpeg)==identity,"Loudness decoder changed")
        reached=result["integrated_lufs"] is not None and abs(result["integrated_lufs"]-target_lufs)<=.5
    return y,{"measurement_before":measured,"measurement_after":result,"target_lufs":target_lufs,
        "ceiling_dbtp":ceiling_dbtp,"gain_db":gain_db,"target_reached":reached,
        "ffmpeg_sha256":identity,"method":"measured_linear_gain_no_dynamic_limiter"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("source","output","report"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-pcm",action="store_true",required=True)
    p.add_argument("--source-sha256",required=True)
    p.add_argument("--dc",action="store_true");p.add_argument("--hum",type=int,choices=(50,60))
    p.add_argument("--harmonics",type=int,default=3);p.add_argument("--noise-interval",type=float,nargs=2)
    p.add_argument("--strength",type=float,default=1.);p.add_argument("--repair-short-clips",action="store_true")
    p.add_argument("--declick",action="store_true")
    p.add_argument("--estimate-clipping",type=float,help="Explicit clipped sample threshold")
    p.add_argument("--dereverb",action="store_true")
    p.add_argument("--peak-db",type=float)
    p.add_argument("--target-lufs",type=float);p.add_argument("--ceiling-dbtp",type=float,default=-1.)
    p.add_argument("--ffmpeg",type=Path)
    p.add_argument("--ffmpeg-sha256")
    a=p.parse_args()
    source=a.source.resolve(strict=True);output=a.output.absolute();report=a.report.absolute()
    require(output.suffix.lower()==".wav" and not output.exists() and not report.exists() and
        len({source,output.resolve(),report.resolve()})==3,"Output must be a distinct new WAV and report")
    before=digest(source);require(before==a.source_sha256,"Source digest mismatch")
    x,rate=read_pcm(source)
    require(a.target_lufs is None or (a.peak_db is None and a.ffmpeg is not None and a.ffmpeg_sha256 and
        digest(a.ffmpeg)==a.ffmpeg_sha256),"Loudness requires a digest-bound trusted FFmpeg and no competing peak target")
    original=x.copy();advanced={}
    if a.estimate_clipping is not None or a.dereverb:
        from intelligence.audio_intelligence.audio_quality_recovery import declip,dereverb
        if a.estimate_clipping is not None:x,advanced["declip"]=declip(x,rate,a.estimate_clipping)
        if a.dereverb:x,advanced["dereverb"]=dereverb(x,rate)
        # Fit subsequent restoration to a bounded estimate; preserve global gain.
        safe=min(1.,1.99/max(float(np.max(np.abs(x))),1e-12));x*=safe
        advanced["intermediate_gain"]=safe
    if any((a.dc,a.hum,a.noise_interval,a.repair_short_clips,a.declick)) or a.peak_db is not None:
        y,e=enhance(x,rate,dc=a.dc,hum=a.hum,harmonics=a.harmonics,noise_interval=a.noise_interval,
            strength=a.strength,repair=a.repair_short_clips,declick=a.declick,peak_db=a.peak_db)
    else:
        require(a.target_lufs is not None or advanced,"Select explicit restoration operations")
        y,e=enhance(x,rate,peak_db=-1.)
        e["operations"]=["safe_staging_peak"]
    if advanced:
        e["advanced_estimates"]=advanced;e["before"]=diagnostics(original)
    if a.target_lufs is not None:
        y,l=normalize_loudness(y,rate,a.ffmpeg,a.target_lufs,a.ceiling_dbtp)
        require(digest(a.ffmpeg)==a.ffmpeg_sha256,"Loudness decoder changed")
        e["loudness"]=l;e["operations"].append("measured_loudness_normalization")
        e["after"]=diagnostics(y);e["true_peak_limited"]=True
    require(digest(source)==before,"Source changed")
    write_pcm24(output,y,rate)
    decoded,r=read_pcm(output);require(r==rate and decoded.shape==y.shape and np.max(np.abs(decoded-y))<=1/8388608,"PCM24 output parity")
    require(digest(source)==before,"Source changed")
    e.update(source_sha256=before,output_sha256=digest(output),review_only=True,mutation_authorized=False,complete=True)
    with report.open("x",encoding="utf-8") as f:json.dump(e,f,indent=2,allow_nan=False)
    print(json.dumps(e))
if __name__=="__main__":main()
