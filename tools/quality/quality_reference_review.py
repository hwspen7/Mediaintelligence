"""Independent CPU full-reference quality, only for explicitly trusted media.

External FFmpeg is not the AppContainer decoder. Never use this tool on
untrusted library contents. Compare registered scenes on content-relative
PTS, without invented frames. No VMAF, MOS or display fidelity claim.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import contextmanager
import hashlib
import json
import math
from pathlib import Path
import subprocess
import tempfile
import threading

import numpy as np

MAX_PIXELS=3840*2160
MAX_FRAMES=65536

def require(ok,message):
    if not ok:raise ValueError(message)

def digest(path):
    with Path(path).open("rb") as stream:return hashlib.file_digest(stream,"sha256").hexdigest()

def checked_plane(a):
    a=np.asarray(a,dtype=np.float32)
    require(a.ndim==2 and min(a.shape)>=11 and a.size<=MAX_PIXELS and
            np.all(np.isfinite(a)) and np.min(a)>=0 and np.max(a)<=1,"Invalid registered luminance plane")
    return a

def resize_axis(a,n,axis):
    a=np.moveaxis(a,axis,0)
    old=a.shape[0]
    if old==n:return np.moveaxis(a,0,axis)
    if n<old:
        # Integrate fractional pixel footprints exactly, not a nearest pixel.
        edges=np.linspace(0,old,n+1)
        i=np.minimum(edges.astype(np.int64),old-1)
        prefix=np.concatenate([np.zeros_like(a[:1]),np.cumsum(a,axis=0,dtype=np.float64)],axis=0)
        frac=(edges-i).reshape((-1,)+(1,)*(a.ndim-1))
        integral=prefix[i]+frac*a[i]
        out=np.diff(integral,axis=0)/(old/n)
    else:
        x=np.clip((np.arange(n)+.5)*old/n-.5,0,old-1)
        i=x.astype(np.int64)
        t=(x-i).reshape((-1,)+(1,)*(a.ndim-1))
        out=(1-t)*a[i]+t*a[np.minimum(i+1,old-1)]
    return np.moveaxis(out.astype(np.float32),0,axis)

def resize(a,shape):
    require(len(shape)==2 and min(shape)>=1 and math.prod(shape)<=MAX_PIXELS,"Invalid resize extent")
    return resize_axis(resize_axis(a,shape[0],0),shape[1],1)

def gaussian(a):
    k=np.exp(-np.arange(-5,6,dtype=np.float64)**2/4.5);k/=k.sum()
    h,w=a.shape
    require(min(h,w)>=11,"SSIM valid window unavailable")
    x=np.zeros((h,w-10),dtype=np.float64)
    for i,weight in enumerate(k):x+=a[:,i:i+w-10]*weight
    out=np.zeros((h-10,w-10),dtype=np.float64)
    for i,weight in enumerate(k):out+=x[i:i+h-10]*weight
    return out

def ssim_scale(a,b):
    x,y=gaussian(a),gaussian(b)
    vx=np.maximum(0,gaussian(a*a)-x*x)
    vy=np.maximum(0,gaussian(b*b)-y*y)
    cov=gaussian(a*b)-x*y
    cs=np.clip((2*cov+.0009)/(vx+vy+.0009),-1,1)
    ssim=((2*x*y+.0001)/(x*x+y*y+.0001))*cs
    return float(np.mean(ssim)),float(np.mean(cs))

def half(a):
    # Same area geometry for both signals; replicate odd boundary samples.
    h,w=a.shape
    if h%2 or w%2:a=np.pad(a,((0,h%2),(0,w%2)),mode="edge")
    return (a[::2,::2]+a[1::2,::2]+a[::2,1::2]+a[1::2,1::2])*.25

def spatial(a,b):
    a,b=checked_plane(a),checked_plane(b)
    require(a.shape==b.shape,"Unregistered spatial reference")
    mse=float(np.mean((a.astype(np.float64)-b)**2))
    score,cs=ssim_scale(a,b)
    ms=None
    if min(a.shape)>=161:
        factors=[max(0,cs)]
        x,y=a,b
        for level in range(1,5):
            x,y=half(x),half(y)
            value,contrast=ssim_scale(x,y)
            factors.append(max(0,value if level==4 else contrast))
        ms=float(np.prod(np.asarray(factors)**np.array([.0448,.2856,.3001,.2363,.1333])))
    x,y=half(a),half(b)
    def gradient(z):
        dx=(z[:-2,2:]-z[:-2,:-2]+z[1:-1,2:]-z[1:-1,:-2]+z[2:,2:]-z[2:,:-2])/3
        dy=(z[2:,:-2]-z[:-2,:-2]+z[2:,1:-1]-z[:-2,1:-1]+z[2:,2:]-z[:-2,2:])/3
        return np.hypot(dx,dy)
    u,v=gradient(x),gradient(y);g=(2*u*v+170/65025)/(u*u+v*v+170/65025)
    return {"mse":mse,"psnr_db":None if mse==0 else -10*math.log10(mse),
            "ssim":score,"ms_ssim":ms,"gmsd":float(np.std(g,dtype=np.float64))}

def detail_evidence(a,b):
    # High-frequency agreement at the known reference extent. A small
    # interpolation residual alone is not evidence of synthetic origin.
    x=resize(b,a.shape)
    base=resize(half(a),a.shape);ybase=resize(half(x),a.shape)
    ha=a-base;hb=x-ybase
    ea=float(np.mean(ha*ha,dtype=np.float64));eb=float(np.mean(hb*hb,dtype=np.float64))
    cross=float(np.mean(ha*hb,dtype=np.float64))
    return {"reference_highband_energy":ea,"candidate_highband_energy":eb,
            "highband_correlation":max(-1.,min(1.,cross/math.sqrt(ea*eb))) if min(ea,eb)>1e-9 else None,
            "highband_energy_ratio":eb/ea if ea>1e-9 else None,
            "native_origin_proven":False}

def pq_nits(x):
    x=np.clip(x,0,1).astype(np.float64)
    p=x**(32/2523)
    return 10000*(np.maximum(p-3424/4096,0)/(2413/128-2392/128*p))**(16384/2610)

def hdr_luminance(rgb,transfer,peak=1000.):
    require(rgb.ndim==3 and rgb.shape[2]==3 and np.all(np.isfinite(rgb)) and
            np.min(rgb)>=0 and np.max(rgb)<=1,"Invalid HDR signal")
    require(transfer in ("smpte2084","arib-std-b67"),"Unsupported HDR transfer")
    weights=np.array([.2627,.6780,.0593])
    if transfer=="smpte2084":return pq_nits(rgb)@weights
    require(400<=peak<=4000,"Unsupported HLG reference peak")
    scene=np.where(rgb<=.5,rgb**2/3,(np.exp((rgb-.55991073)/.17883277)+.28466892)/12)
    y=scene@weights;gamma=1.2+.42*math.log10(peak/1000)
    return peak*y**gamma

def display_profile(data):
    require(data.get("schema")==1 and all(isinstance(data.get(k),str) and data[k].strip()
            for k in ("display_id","instrument","measured_at","provenance")),"Missing display provenance")
    peak=float(data["peak_nits"]);black=float(data["black_nits"])
    drive=np.asarray(data["drive_nits"],dtype=np.float64);observed=np.asarray(data["measured_nits"],dtype=np.float64)
    require(math.isfinite(peak) and math.isfinite(black) and 0<=black<peak<=10000 and
            drive.ndim==observed.ndim==1 and len(drive)==len(observed) and 6<=len(drive)<=1024 and
            np.all(np.isfinite(drive)) and np.all(np.isfinite(observed)) and
            drive[0]==0 and drive[-1]>=10000 and np.all(np.diff(drive)>0) and
            np.all(np.diff(observed)>=0) and abs(observed[0]-black)<=.01 and
            abs(observed[-1]-peak)<=max(.5,peak*.01),"Invalid measured display curve")
    checks=np.asarray(data["validation"],dtype=np.float64)
    require(checks.ndim==2 and checks.shape[1]==2 and 3<=len(checks)<=1024 and np.all(np.isfinite(checks)) and
            np.all((checks[:,0]>0)&(checks[:,0]<drive[-1])) and
            len(np.unique(checks[:,0]))==len(checks) and not np.any(np.isin(checks[:,0],drive)) and
            np.all((checks[:,1]>=black)&(checks[:,1]<=peak)),"Independent display patches required")
    err=np.abs(np.interp(checks[:,0],drive,observed)-checks[:,1])
    require(np.all(err<=np.maximum(.5,.03*checks[:,1])),"Display curve failed independent patch validation")
    return {"drive":drive,"observed":observed,"peak":peak,"black":black,
            "validation_mae_nits":float(np.mean(err))}

def display_luma(nits,profile):
    require(np.all(np.isfinite(nits)) and np.min(nits)>=0 and np.max(nits)<=10000.01,"Invalid luminance")
    mapped=np.interp(nits,profile["drive"],profile["observed"])
    # Declared log luminance normalization, not PU21 or an HDR MOS model.
    return np.log1p(mapped/.005)/math.log1p(profile["peak"]/.005)

def bounded_json(command,timeout,cap=32*1024*1024):
    with tempfile.TemporaryFile() as err:
        proc=subprocess.Popen(command,stdout=subprocess.PIPE,stderr=err)
        timer=threading.Timer(timeout,proc.kill);timer.daemon=True;timer.start()
        try:
            payload=proc.stdout.read(cap+1)
            require(len(payload)<=cap,"Probe output budget exceeded")
            code=proc.wait(timeout=5)
            if code!=0:
                err.seek(0,2)
                err.seek(max(0,err.tell()-8192))
                detail=err.read(8192).decode("utf-8",errors="replace").strip()
                raise ValueError(f"FFprobe exit {code}: {detail or 'no stderr'}")
            return json.loads(payload)
        finally:
            timer.cancel()
            if proc.poll() is None:proc.kill();proc.wait()
            proc.stdout.close()

def probe(ffprobe,path,max_frames,timeout):
    base=[str(ffprobe),"-v","error","-protocol_whitelist","file,pipe","-select_streams","v:0"]
    meta=bounded_json(base+["-show_streams","-of","json",str(path)],timeout)["streams"]
    require(len(meta)==1,"Expected one selected video stream")
    s=meta[0];w,h=int(s["width"]),int(s["height"])
    require(min(w,h)>=11 and w*h<=MAX_PIXELS,"Reference geometry budget")
    frames=bounded_json(base+["-show_frames","-show_entries",
        "frame=best_effort_timestamp_time,width,height","-of","json",str(path)],timeout)["frames"]
    require(0<len(frames)<=max_frames and all((int(x["width"]),int(x["height"]))==(w,h) for x in frames),
            "Frame count or changing geometry exceeds policy")
    pts=np.asarray([float(x["best_effort_timestamp_time"]) for x in frames],dtype=np.float64)
    require(np.all(np.isfinite(pts)) and np.all(np.diff(pts)>0),"Invalid reference PTS")
    pts-=pts[0]
    return s,pts

@contextmanager
def decoded(ffmpeg,path,meta,count,timeout):
    w,h=int(meta["width"]),int(meta["height"]);size=6*w*h
    with tempfile.TemporaryFile() as err:
        proc=subprocess.Popen([str(ffmpeg),"-v","error","-nostdin","-xerror","-err_detect","explode",
            "-threads","1","-filter_threads","1","-protocol_whitelist","file,pipe","-noautorotate",
            "-i",str(path),"-map","0:v:0","-an","-sn","-dn","-fps_mode","passthrough","-frames:v",str(count+1),
            "-pix_fmt","rgb48le","-threads:v","1","-f","rawvideo","-"],stdout=subprocess.PIPE,stderr=err)
        timer=threading.Timer(timeout,proc.kill);timer.daemon=True;timer.start()
        try:
            def decoder_error(message):
                # The worker may have failed before writing a single byte.
                # Preserve its real exit code and diagnostic instead of masking
                # an invalid FFmpeg argument as a truncated frame.
                try:
                    code=proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    code=proc.wait()
                err.seek(0,2)
                err.seek(max(0,err.tell()-8192))
                detail=err.read(8192).decode("utf-8",errors="replace").strip()
                return ValueError(f"{message}; FFmpeg exit {code}; {detail or 'no stderr'}")
            def frames():
                for index in range(count):
                    payload=proc.stdout.read(size)
                    if len(payload)!=size:
                        raise decoder_error(f"Truncated independent decoded frame {index+1}/{count}: {len(payload)}/{size} bytes")
                    yield np.frombuffer(payload,dtype="<u2").reshape(h,w,3).astype(np.float32)/65535.
                require(not proc.stdout.read(1),"Decoder returned extra frames")
                if proc.wait(timeout=5)!=0:
                    raise decoder_error("Independent decoder failed")
            yield frames()
        finally:
            timer.cancel()
            if proc.poll() is None:proc.kill();proc.wait()
            proc.stdout.close()

def summarize(values):
    if not values:return None
    a=np.asarray(values,dtype=np.float64)
    return {"mean":float(a.mean()),"p05":float(np.quantile(a,.05)),"p95":float(np.quantile(a,.95)),
            "min":float(a.min()),"max":float(a.max())}

def compare_media(ffmpeg,ffprobe,reference,candidate,max_frames=4096,timeout=600,pts_tolerance=.002,profile=None):
    require(1<=max_frames<=MAX_FRAMES and 1<=timeout<=7200 and 0<=pts_tolerance<=.01,"Invalid reference policy")
    files=[Path(x).resolve(strict=True) for x in (reference,candidate,ffmpeg,ffprobe)]
    require(all(x.is_file() for x in files),"Missing reference artifact")
    reference,candidate,ffmpeg,ffprobe=files;hashes=[digest(x) for x in files]
    left,lt=probe(ffprobe,reference,max_frames,timeout);right,rt=probe(ffprobe,candidate,max_frames,timeout)
    aw,ah=int(left["width"]),int(left["height"]);bw,bh=int(right["width"]),int(right["height"])
    require(abs(aw*bh/(ah*bw)-1)<=.01,"Incompatible display aspect")
    transfer=left.get("color_transfer")
    hdr=transfer in ("smpte2084","arib-std-b67")
    require(transfer==right.get("color_transfer"),"Reference transfer mismatch")
    if hdr:
        require(profile is not None and all(x.get("color_primaries")=="bt2020" and
                x.get("color_space")=="bt2020nc" and x.get("color_range") in ("tv","pc") for x in (left,right)),
                "HDR requires declared BT.2020 and measured luminance profile")
    else:
        require(profile is None,"Display HDR profile supplied to SDR reference")
        require(all(left.get(k)==right.get(k) for k in ("color_primaries","color_space","color_range")),
                "Reference color pipeline mismatch")
    def luma(rgb):
        if hdr:return display_luma(hdr_luminance(rgb,transfer,profile["peak"]),profile).astype(np.float32)
        return (rgb@np.array([.2126,.7152,.0722],dtype=np.float32)).astype(np.float32)
    result={k:[] for k in ("mse","ssim","ms_ssim","gmsd","motion_mse","highband_correlation","highband_energy_ratio","rgb_mse")}
    i=j=matched=missing=extra=0;previous=None
    with decoded(ffmpeg,reference,left,len(lt),timeout) as ls,decoded(ffmpeg,candidate,right,len(rt),timeout) as rs:
        x=next(ls,None);y=next(rs,None)
        while x is not None or y is not None:
            if y is None or (x is not None and lt[i]<rt[j]-pts_tolerance):
                i+=1;missing+=1;x=next(ls,None);previous=None;continue
            if x is None or rt[j]<lt[i]-pts_tolerance:
                j+=1;extra+=1;y=next(rs,None);previous=None;continue
            a,b=luma(x),luma(y);b_at_ref=resize(b,a.shape)
            q=spatial(a,b_at_ref)
            for k in ("mse","ssim","ms_ssim","gmsd"):
                if q[k] is not None:result[k].append(q[k])
            detail=detail_evidence(a,b)
            for k in ("highband_correlation","highband_energy_ratio"):
                if detail[k] is not None:result[k].append(detail[k])
            if not hdr:
                error=0.
                for channel in range(3):
                    error+=float(np.mean((x[:,:,channel]-resize(y[:,:,channel],a.shape))**2,dtype=np.float64))/3
                result["rgb_mse"].append(error)
            if previous is not None:
                pa,pb=previous
                result["motion_mse"].append(float(np.mean(((a-pa)-(b_at_ref-pb))**2,dtype=np.float64)))
            previous=(a,b_at_ref);matched+=1
            i+=1;j+=1;x=next(ls,None);y=next(rs,None)
    require(matched>0 and i==len(lt) and j==len(rt),"No complete temporal reference")
    require([digest(x) for x in files]==hashes,"Reference or tool changed during evaluation")
    metrics={k:summarize(v) for k,v in result.items()}
    mean=metrics["mse"]["mean"]
    return {"complete":True,"review_only":True,"mutation_authorized":False,
        "scope":"registered_full_reference_decoded_frames","source_sha256":hashes[0],"candidate_sha256":hashes[1],
        "decoder_sha256":hashes[2],"probe_sha256":hashes[3],
        "reference_codec":left.get("codec_name"),"candidate_codec":right.get("codec_name"),
        "reference_size":[aw,ah],"candidate_size":[bw,bh],"matched_frames":matched,
        "reference_frames":len(lt),"candidate_frames":len(rt),"missing_reference_frames":missing,
        "extra_candidate_frames":extra,"reference_coverage":matched/len(lt),"candidate_coverage":matched/len(rt),
        "pts_tolerance_seconds":pts_tolerance,"temporal_pairs":len(result["motion_mse"]),
        "metrics":metrics,"global_psnr_db":None if mean==0 else -10*math.log10(mean),
        "native_origin_proven":False,"hdr_luminance_profile_used":hdr,
        "display_color_fidelity_qualified":False,"perceptual_mos_qualified":False}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("ffmpeg","ffprobe","reference","candidate","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    p.add_argument("--max-frames",type=int,default=4096)
    p.add_argument("--timeout",type=int,default=600)
    p.add_argument("--display-profile",type=Path)
    p.add_argument("--display-profile-sha256")
    a=p.parse_args()
    require(bool(a.display_profile)==bool(a.display_profile_sha256),"Display profile and digest required together")
    profile=None
    if a.display_profile:
        require(digest(a.display_profile)==a.display_profile_sha256,"Display profile digest mismatch")
        profile=display_profile(json.loads(a.display_profile.read_text(encoding="utf-8")))
    require(not a.output.exists(),"Evidence output exists")
    result=compare_media(a.ffmpeg,a.ffprobe,a.reference,a.candidate,a.max_frames,a.timeout,profile=profile)
    if profile is not None:
        require(digest(a.display_profile)==a.display_profile_sha256,"Display profile changed")
        result.update(display_profile_sha256=a.display_profile_sha256,display_patch_mae_nits=profile["validation_mae_nits"])
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"complete":True,"report":str(a.output)}))

if __name__=="__main__":
    main()
