"""Independent NumPy reference for the documented P010 feature proxy.

Decode the encoded stream using FFmpeg's software decoder into planar
10-bit YUV. Compare native 8x8 RGB and 32x32 luma against analytic transfer
functions without the native PQ lookup table. Not a display-HDR metric.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import numpy as np

def require(ok,msg):
    if not ok:raise ValueError(msg)
def reference(y,u,v,transfer,side):
    h,w=y.shape
    kr,kb=(.2126,.0722) if transfer=="sdr" else (.2627,.0593)
    kg=1-kr-kb
    l=(y.astype(np.float64)-64)/876
    cb=(u.astype(np.float64).repeat(2,0).repeat(2,1)-512)/896
    cr=(v.astype(np.float64).repeat(2,0).repeat(2,1)-512)/896
    rgb=np.clip(np.stack((l+2*(1-kr)*cr,l-2*kb*(1-kb)/kg*cb-2*kr*(1-kr)/kg*cr,l+2*(1-kb)*cb),axis=-1),0,1)
    if transfer=="pq":
        p=rgb**(32/2523)
        rgb=10000*(np.maximum(p-3424/4096,0)/(2413/128-2392/128*p))**(16384/2610)
    elif transfer=="hlg":
        scene=np.where(rgb<=.5,rgb**2/3,(np.exp((rgb-.55991073)/.17883277)+.28466892)/12)
        rgb=1000*scene*(scene@np.array([.2627,.6780,.0593]))[...,None]**.2
    bins=np.empty((side,side,3))
    for i in range(side):
        for j in range(side):
            bins[i,j]=rgb[i*h//side:(i+1)*h//side,j*w//side:(j+1)*w//side].mean(axis=(0,1))
    if transfer!="sdr":
        matrix=np.array([[1.660491,-.587641,-.072850],[-.124550,1.132900,-.008349],[-.018151,-.100579,1.118730]])
        bins=np.maximum(bins@matrix.T,0)
        bins=np.clip(bins/(203+bins@np.array([.2126,.7152,.0722]))[...,None],0,1)
        bins=np.where(bins<=.0031308,12.92*bins,1.055*bins**(1/2.4)-.055)
    return np.floor(np.clip(bins,0,1)*255+.5).astype(np.int32)

def compare(ffmpeg,source,samples,transfer):
    require(0<len(samples)<=16,"Reference fixture sample budget")
    w,h=samples[0]["width"],samples[0]["height"]
    require(w%2==h%2==0 and 32<=w<=3840 and 32<=h<=2160,"Reference extent")
    # The fixture is encoded at one frame per second, constant geometry.
    proc=subprocess.run([str(ffmpeg),"-v","error","-nostdin","-threads","1","-i",str(source),
        "-map","0:v:0","-frames:v",str(len(samples)),"-pix_fmt","yuv420p10le","-f","rawvideo","-"],
        capture_output=True,timeout=180)
    require(proc.returncode==0,proc.stderr.decode("utf-8",errors="replace"))
    n=w*h
    raw=np.frombuffer(proc.stdout,dtype="<u2")
    require(raw.size==len(samples)*n*3//2,"Reference frame extent")
    frames=raw.reshape(len(samples),n*3//2)
    rgb_errors=[];luma_errors=[]
    for i,(frame,sample) in enumerate(zip(frames,samples)):
        require(sample["nominal_ms"]==1000*i and sample["width"]==w and sample["height"]==h,"Reference timing/geometry")
        y=frame[:n].reshape(h,w)
        u=frame[n:n+n//4].reshape(h//2,w//2)
        v=frame[n+n//4:].reshape(h//2,w//2)
        expected=reference(y,u,v,transfer,8).reshape(-1)
        detail=reference(y,u,v,transfer,32)
        luma=np.floor((detail@np.array([77,150,29]))/256+.5).astype(np.int32).reshape(-1)
        rgb_errors.extend(np.abs(np.array(sample["rgb"],dtype=np.int32)-expected).tolist())
        luma_errors.extend(np.abs(np.array(sample["luma32"],dtype=np.int32)-luma).tolist())
    result={"frames":len(samples),"rgb_mae":float(np.mean(rgb_errors)),"rgb_max":max(rgb_errors),
        "luma_mae":float(np.mean(luma_errors)),"luma_max":max(luma_errors)}
    result["passed"]=bool(result["rgb_mae"]<=1 and result["luma_mae"]<=1 and result["rgb_max"]<=3 and result["luma_max"]<=3)
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("ffmpeg","source","inspection","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--transfer",choices=("sdr","pq","hlg"),required=True)
    a=p.parse_args()
    result=compare(a.ffmpeg,a.source,json.loads(a.inspection.read_text(encoding="utf-8"))["samples"],a.transfer)
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps(result))
    if not result["passed"]:raise SystemExit("HDR feature reference gate failed")
if __name__=="__main__":
    main()
