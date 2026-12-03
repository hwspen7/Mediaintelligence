"""Trusted-corpus full-reference audio distortion and standard loudness evidence.

Not a subjective MOS estimator. FFmpeg is separate from native AppContainer.
Only compare already registered, same-rate/channel PCM. No automatic mutations.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
import subprocess
import tempfile
import threading
import numpy as np
from intelligence.perceptual_quality.quality_reference_review import bounded_json,digest,require

def probe_audio(ffprobe,path,timeout):
    data=bounded_json([str(ffprobe),"-v","error","-protocol_whitelist","file,pipe","-select_streams","a:0",
        "-show_streams","-of","json",str(path)],timeout)
    require(len(data["streams"])==1,"Expected one selected audio stream")
    stream=data["streams"][0];rate=int(stream["sample_rate"]);channels=int(stream["channels"])
    require(8000<=rate<=192000 and 1<=channels<=8,"Unsupported reference audio geometry")
    return rate,channels,stream.get("channel_layout")

def decode(ffmpeg,path,rate,channels,max_seconds,timeout):
    cap=math.ceil(max_seconds*rate)*channels*4
    with tempfile.TemporaryFile() as err:
        proc=subprocess.Popen([str(ffmpeg),"-v","error","-nostdin","-xerror","-err_detect","explode","-threads","1",
            "-protocol_whitelist","file,pipe","-i",str(path),"-map","0:a:0","-vn","-sn","-dn","-f","f32le",
            "-acodec","pcm_f32le","-"],stdout=subprocess.PIPE,stderr=err)
        timer=threading.Timer(timeout,proc.kill);timer.daemon=True;timer.start()
        try:
            raw=proc.stdout.read(cap+1)
            require(len(raw)<=cap,"Audio reference duration budget exceeded")
            code=proc.wait(timeout=5)
            if code!=0:
                err.seek(0,2);err.seek(max(0,err.tell()-4096))
                raise ValueError(f"Audio decoder exit {code}: "+err.read(4096).decode(errors="replace"))
            require(raw and len(raw)%(channels*4)==0,"Incomplete audio reference PCM")
            x=np.frombuffer(raw,dtype="<f4").reshape(-1,channels)
            require(np.all(np.isfinite(x)) and np.max(np.abs(x))<=8,"Invalid decoded audio amplitude")
            return x
        finally:
            timer.cancel()
            if proc.poll() is None:proc.kill();proc.wait()
            proc.stdout.close()

def channel_metrics(a,b,rate):
    require(a.shape==b.shape and a.ndim==1 and len(a)>=rate and np.all(np.isfinite(a)) and np.all(np.isfinite(b)),"Unregistered audio reference")
    x=a.astype(np.float64);y=b.astype(np.float64)
    mse=float(np.mean((x-y)**2))
    x-=x.mean();y-=y.mean()
    energy=float(x@x);candidate_energy=float(y@y)
    if energy>1e-10 and candidate_energy>1e-10:
        alpha=float(x@y/energy)
        signal=alpha*x;target_energy=float(signal@signal);error=float((y-signal)@(y-signal))
        si_sdr=10*math.log10((target_energy+1e-12)/(error+1e-12)) if error>1e-10 else None
        correlation=float(np.clip(x@y/math.sqrt(energy*candidate_energy),-1,1))
    else:si_sdr=None;correlation=None
    spectral=[]
    for ms in (20,40,80):
        n=max(32,round(rate*ms/1000));hop=max(1,n//2);window=np.hanning(n)
        f=np.fft.rfftfreq(n,1/rate)
        # ERB-inspired weighting; not a standardized perceptual model.
        weights=1/(24.7*(1+.00437*f));weights/=weights.sum()
        values=[]
        for begin in range(0,len(a)-n+1,hop):
            u=np.abs(np.fft.rfft(a[begin:begin+n]*window))/n
            v=np.abs(np.fft.rfft(b[begin:begin+n]*window))/n
            d=20*np.log10(np.maximum(u,1e-5)/np.maximum(v,1e-5))
            values.append(math.sqrt(float(np.dot(weights,d*d))))
        spectral.append({"window_ms":ms,"weighted_log_spectral_distance_db":float(np.mean(values))})
    return {"mse":mse,"si_sdr_db":si_sdr,"correlation":correlation,"spectral":spectral,
        "reference_rms":float(np.sqrt(np.mean(a*a,dtype=np.float64))),
        "candidate_rms":float(np.sqrt(np.mean(b*b,dtype=np.float64))),
        "reference_clip_fraction":float(np.mean(np.abs(a)>=.9999)),
        "candidate_clip_fraction":float(np.mean(np.abs(b)>=.9999))}

def loudness(ffmpeg,path,timeout):
    # FFmpeg loudnorm measurement uses EBU R128 integrated loudness,
    # true peak and LRA. JSON values may be -inf for silence; report null.
    with tempfile.TemporaryFile() as err:
        proc=subprocess.run([str(ffmpeg),"-v","info","-nostdin","-protocol_whitelist","file,pipe","-i",str(path),
            "-map","0:a:0","-vn","-af","loudnorm=print_format=json","-f","null","-"],
            stdout=subprocess.DEVNULL,stderr=err,timeout=timeout)
        err.seek(0,2);err.seek(max(0,err.tell()-65536));tail=err.read().decode(errors="replace")
    require(proc.returncode==0,"Loudness analysis failed: "+tail[-2000:])
    begin=tail.rfind("{");end=tail.rfind("}")
    require(0<=begin<end,"Missing loudnorm measurements")
    data=json.loads(tail[begin:end+1]);out={}
    for name,key in (("integrated_lufs","input_i"),("true_peak_dbtp","input_tp"),("loudness_range_lu","input_lra"),("threshold_lufs","input_thresh")):
        value=float(data[key]);out[name]=value if math.isfinite(value) else None
    return out

def compare_audio_reference(ffmpeg,ffprobe,reference,candidate,max_seconds=60,timeout=600):
    require(1<=max_seconds<=120 and 1<=timeout<=3600,"Invalid audio reference limits")
    artifacts=[Path(x).resolve(strict=True) for x in (ffmpeg,ffprobe,reference,candidate)]
    before=[digest(x) for x in artifacts];ffmpeg,ffprobe,reference,candidate=artifacts
    ra,ca,la=probe_audio(ffprobe,reference,timeout);rb,cb,lb=probe_audio(ffprobe,candidate,timeout)
    require((ra,ca,la)==(rb,cb,lb),"Audio channel layout or sampling rate mismatch")
    require(max_seconds*ra*ca*4<=256*1024*1024,"Audio reference memory policy")
    a=decode(ffmpeg,reference,ra,ca,max_seconds,timeout);b=decode(ffmpeg,candidate,ra,ca,max_seconds,timeout)
    require(a.shape==b.shape,"Audio duration mismatch; explicit alignment required")
    metrics=[channel_metrics(a[:,i],b[:,i],ra) for i in range(ca)]
    loud_a=loudness(ffmpeg,reference,timeout);loud_b=loudness(ffmpeg,candidate,timeout)
    require([digest(x) for x in artifacts]==before,"Audio evidence changed")
    return {"complete":True,"review_only":True,"mutation_authorized":False,"source_sha256":before[2],"candidate_sha256":before[3],
        "decoder_sha256":before[0],"probe_sha256":before[1],"rate":ra,"channels":ca,"channel_layout":la,
        "frames":len(a),"channel_metrics":metrics,"reference_loudness":loud_a,"candidate_loudness":loud_b,
        "perceptual_mos_qualified":False,"scope":"registered_pcm_reference_and_ebu_r128_loudness"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("ffmpeg","ffprobe","reference","candidate","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    p.add_argument("--max-seconds",type=int,default=60)
    a=p.parse_args();require(not a.output.exists(),"Evidence exists")
    data=compare_audio_reference(a.ffmpeg,a.ffprobe,a.reference,a.candidate,a.max_seconds)
    with a.output.open("x",encoding="utf-8") as stream:json.dump(data,stream,indent=2,allow_nan=False)
    print(json.dumps({"complete":True,"report":str(a.output)}))

if __name__=="__main__":main()
