"""Measured display color verification (ITU-R BT.2124-0 delta E ITP).

A measured RGB drive grid maps normalized input code values to absolute CIE
1931 XYZ. Fit and verification patches are disjoint. A static LUT describes
only the measured picture mode, window/APL, transfer and environment. Dynamic
tone mapping, adaptation and actual display measurements are not simulated.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import math
from pathlib import Path
import numpy as np
from intelligence.perceptual_quality.quality_reference_review import probe,decoded,digest,require,summarize

XYZ_RGB=np.array([[1.716651187971268,-.355670783776392,-.253366281373660],
                  [-.666684351832489,1.616481236634939,.015768545813911],
                  [.017639857445311,-.042770613257809,.942103121235474]])
RGB_LMS=np.array([[1688,2146,262],[683,2951,462],[99,309,3688]],dtype=np.float64)/4096
LMS_ITP=np.array([[2048,2048,0],[3305,-6806.5,3501.5],[17933,-17390,-543]])/4096

def itp(xyz):
    xyz=np.asarray(xyz,dtype=np.float64)
    require(xyz.shape[-1]==3 and np.all(np.isfinite(xyz)) and np.min(xyz)>=0,"Invalid absolute XYZ")
    lms=xyz@(RGB_LMS@XYZ_RGB).T
    require(np.min(lms)>=-1e-7 and np.max(lms)<=10000.000001,"Measured LMS outside PQ domain")
    v=(np.clip(lms,0,10000)/10000)**(2610/16384)
    pq=((3424/4096+2413/128*v)/(1+2392/128*v))**(2523/32)
    return pq@LMS_ITP.T

def delta_itp(a,b):
    return 720*np.linalg.norm(itp(a)-itp(b),axis=-1)

def interpolate(rgb,axis,table):
    rgb=np.asarray(rgb,dtype=np.float64)
    require(rgb.shape[-1]==3 and np.all(np.isfinite(rgb)) and np.min(rgb)>=0 and np.max(rgb)<=1,"Invalid display drive")
    low=np.clip(np.searchsorted(axis,rgb,side="right")-1,0,len(axis)-2)
    fraction=(rgb-axis[low])/(axis[low+1]-axis[low])
    out=np.zeros_like(rgb,dtype=np.float64)
    for r in (0,1):
        for g in (0,1):
            for b in (0,1):
                bits=np.array([r,g,b])
                indices=low+bits
                w=np.prod(np.where(bits,fraction,1-fraction),axis=-1)
                out+=table[indices[...,0],indices[...,1],indices[...,2]]*w[...,None]
    return out

def qualify_profile(obj):
    require(obj["schema"]==1 and obj["transfer"] in ("smpte2084","arib-std-b67") and
        all(isinstance(obj[k],str) and obj[k].strip() for k in ("display_id","instrument","measured_at","picture_mode","measurement_protocol","provenance")),
        "Missing color measurement provenance")
    axis=np.asarray(obj["axis"],dtype=np.float64);table=np.asarray(obj["xyz_nits"],dtype=np.float64)
    require(axis.ndim==1 and 5<=len(axis)<=17 and axis[0]==0 and axis[-1]==1 and np.all(np.diff(axis)>0) and
        table.shape==(len(axis),len(axis),len(axis),3) and np.all(np.isfinite(table)) and np.min(table)>=0,
        "Invalid measured RGB grid")
    itp(table)
    checks=np.asarray(obj["validation_rgb"],dtype=np.float64);actual=np.asarray(obj["validation_xyz_nits"],dtype=np.float64)
    require(checks.ndim==2 and checks.shape==actual.shape and checks.shape[1]==3 and 48<=len(checks)<=4096 and
        len(np.unique(checks,axis=0))==len(checks) and not np.any(np.all(np.isin(checks,axis),axis=1)),
        "Independent off-grid color patches required")
    require(np.any(np.max(checks,axis=1)-np.min(checks,axis=1)>.25) and
        all(np.ptp(checks[:,j])>=.7 for j in range(3)),"Insufficient color gamut validation coverage")
    pred=interpolate(checks,axis,table)
    errors=delta_itp(pred,actual)
    # Declared project calibration gate, not an ITU mandated tolerance.
    metrics={"patches":len(errors),"mean_delta_e_itp":float(errors.mean()),
        "p95_delta_e_itp":float(np.quantile(errors,.95)),"max_delta_e_itp":float(errors.max())}
    require(metrics["mean_delta_e_itp"]<=2 and metrics["p95_delta_e_itp"]<=3 and metrics["max_delta_e_itp"]<=6,
        "Measured display model failed independent color patches: "+json.dumps(metrics))
    return axis,table,metrics

def compare_color(ffmpeg,ffprobe,reference,candidate,profile,max_frames=4096,timeout=600):
    axis,table,calibration=qualify_profile(profile)
    files=[Path(x).resolve(strict=True) for x in (ffmpeg,ffprobe,reference,candidate)]
    hashes=[digest(x) for x in files];ffmpeg,ffprobe,reference,candidate=files
    left,lt=probe(ffprobe,reference,max_frames,timeout);right,rt=probe(ffprobe,candidate,max_frames,timeout)
    require(all(x.get("color_transfer")==profile["transfer"] and x.get("color_primaries")=="bt2020" and
        x.get("color_space")=="bt2020nc" and x.get("color_range") in ("tv","pc") for x in (left,right)),"HDR color pipeline mismatch")
    require((left["width"],left["height"])==(right["width"],right["height"]) and
        len(lt)==len(rt) and np.max(np.abs(lt-rt))<=.002,"Color comparison requires registered frames")
    mean=[];p95=[];maxima=[]
    with decoded(ffmpeg,reference,left,len(lt),timeout) as a,decoded(ffmpeg,candidate,right,len(rt),timeout) as b:
        for x,y in zip(a,b,strict=True):
            # Tile intermediate arrays to avoid allocating a full-frame 3D grid.
            row_errors=[]
            for start in range(0,len(x),64):
                u=interpolate(x[start:start+64],axis,table);v=interpolate(y[start:start+64],axis,table)
                row_errors.append(delta_itp(u,v).reshape(-1))
            errors=np.concatenate(row_errors)
            mean.append(float(errors.mean()));p95.append(float(np.quantile(errors,.95)));maxima.append(float(errors.max()))
    require(len(mean)==len(lt) and [digest(x) for x in files]==hashes,"Incomplete or changed color evidence")
    return {"complete":True,"review_only":True,"mutation_authorized":False,"source_sha256":hashes[2],"candidate_sha256":hashes[3],
        "frames":len(mean),"transfer":profile["transfer"],"calibration":calibration,
        "mean_delta_e_itp":summarize(mean),"frame_p95_delta_e_itp":summarize(p95),"max_delta_e_itp":max(maxima),
        "scope":"measured_static_display_model_only_not_dynamic_tone_mapping_or_mos"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("ffmpeg","ffprobe","reference","candidate","profile","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--profile-sha256",required=True)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    a=p.parse_args();require(not a.output.exists() and digest(a.profile)==a.profile_sha256,"Profile or output identity")
    profile=json.loads(a.profile.read_text(encoding="utf-8"))
    result=compare_color(a.ffmpeg,a.ffprobe,a.reference,a.candidate,profile)
    require(digest(a.profile)==a.profile_sha256,"Display measurement changed")
    result.update(profile_sha256=a.profile_sha256,measurement_provenance=profile["provenance"])
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"complete":True,"report":str(a.output)}))

if __name__=="__main__":main()
