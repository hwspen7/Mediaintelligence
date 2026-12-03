"""Independent encoded-video engineering qualification for all nine edit gaps.

All inputs are generated in a new disposable directory. Every case runs even
after another fails. Synthetic engineering fixtures are not real-corpus proof.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
import traceback

import numpy as np

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def require(ok, message):
    if not ok:
        raise ValueError(message)

def invoke(exe, args, timeout=600):
    proc = subprocess.run([str(exe), *map(str, args)], capture_output=True, timeout=timeout)
    if proc.returncode:
        raise RuntimeError(f"exit {proc.returncode}: {proc.stderr.decode(errors='replace')[-5000:]}\n"
                           f"{proc.stdout.decode(errors='replace')[-3000:]}")
    return proc.stdout.decode("utf-8", errors="replace")

def frame(seed, side=128):
    # Smooth, spatially distinctive, independently seeded textured pictures.
    # A separate implementation from the native descriptor and matcher.
    rng = np.random.default_rng(seed)
    y, x = np.mgrid[:side, :side].astype(float) / side
    out = np.zeros((side, side, 3), float) + 110
    for _ in range(18):
        cx, cy = rng.uniform(.06, .94, 2)
        sx, sy = rng.uniform(.035, .19, 2)
        theta = rng.uniform(-math.pi, math.pi)
        u = (x-cx)*math.cos(theta)+(y-cy)*math.sin(theta)
        v = -(x-cx)*math.sin(theta)+(y-cy)*math.cos(theta)
        blob = np.exp(-.5*((u/sx)**2+(v/sy)**2))
        out += blob[..., None]*rng.uniform(-90, 90, 3)
    # Additional asymmetric fine texture to support local descriptors.
    for _ in range(12):
        fx, fy = rng.integers(2, 12, 2)
        out += np.sin(2*math.pi*(fx*x+fy*y)+rng.uniform(0, 6.28))[..., None]*rng.uniform(-9, 9, 3)
    return np.clip(np.rint(out), 16, 239).astype(np.uint8)

def warp(image, transform):
    # Independent inverse-mapping bilinear resampling on normalized coordinates.
    height, width = image.shape[:2]
    y, x = np.mgrid[:height, :width]
    pts = np.stack(((x+.5)/width, (y+.5)/height, np.ones_like(x)), axis=-1)
    p = pts @ np.linalg.inv(np.asarray(transform, float)).T
    u = p[...,0]/p[...,2]*width-.5
    v = p[...,1]/p[...,2]*height-.5
    valid = (u>=0)&(u<=width-1)&(v>=0)&(v<=height-1)
    u = np.clip(u,0,width-1); v = np.clip(v,0,height-1)
    a = u.astype(int); b = v.astype(int)
    c = np.minimum(a+1,width-1); d = np.minimum(b+1,height-1)
    q = (u-a)[...,None]; t = (v-b)[...,None]
    result = (1-t)*((1-q)*image[b,a]+q*image[b,c])+t*((1-q)*image[d,a]+q*image[d,c])
    result[~valid] = 24
    return np.clip(np.rint(result),0,255).astype(np.uint8)

def center(matrix):
    t=np.array([[1,0,.5],[0,1,.5],[0,0,1.]])
    return t @ np.asarray(matrix,float) @ np.linalg.inv(t)

def iou(a,b,c,d):
    return max(0,min(b,d)-max(a,c)+1)/max(1,max(b,d)-min(a,c)+1)

def verify_segments(result, labels, min_coverage=.90):
    require(result["review_only"] is True and result["mutation_authorized"] is False,"Unsafe review result")
    require(not result["search_incomplete"],"Search incomplete")
    require(result["source_native_geometry_samples"]==result["source_samples"] and
            result["target_native_geometry_samples"]==result["target_samples"],"Missing native geometry evidence")
    require(result["target_verified_coverage"]>=min_coverage,"Insufficient verified target coverage")
    observed=result["segments"]
    require(len(observed)==len(labels),f"Expected {len(labels)} segments, got {len(observed)}")
    for expected, actual in zip(labels, observed):
        a,b,c,d,reverse,modes=expected
        require(iou(a,b,actual["source_first"],actual["source_last"])>=.8 and
                iou(c,d,actual["target_first"],actual["target_last"])>=.8,"Incorrect source/target localization")
        require(actual["reverse"]==reverse and actual["spatial_mode"] in modes,
                f"Incorrect direction or spatial model: {actual}")
        require(actual["matched"]>=4,"Insufficient independent matched anchors")
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("repo","build","scratch","ffmpeg","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--model",type=Path,help="Existing compatible MobileNetV3 pooled 576-dimensional ONNX; otherwise export using repository tooling")
    a=p.parse_args()
    if os.name!="nt":
        p.error("Windows native qualification required")
    for name in ("repo","build","scratch","ffmpeg"):
        setattr(a,name,getattr(a,name).resolve(strict=True))
    a.output=a.output.resolve()
    require(not a.output.exists(),"Report already exists")
    exe=a.build/"Release"
    cli,worker,review,iw=(exe/x for x in ("media_cli.exe","media_video_worker.exe",
                                          "media_library_review.exe","media_bmp_worker.exe"))
    base=Path(tempfile.mkdtemp(prefix="complex-video-",dir=a.scratch))
    report={"scope":"synthetic_engineering_qualification_not_real_corpus",
            "fixture_directory":str(base),"commit":invoke("git",["-C",a.repo,"rev-parse","HEAD"]).strip(),
            "binary_sha256":{x.name:digest(x) for x in (cli,worker,review,iw) if x.is_file()},
            "cases":{},"passed":False}
    def save():
        tmp=a.output.with_suffix(".tmp")
        tmp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        os.replace(tmp,a.output)
    def check(name, fn):
        print("Running:",name,flush=True)
        start=time.monotonic()
        try:
            evidence=fn()
            report["cases"][name]={"passed":True,"evidence":evidence}
        except Exception as exc:
            report["cases"][name]={"passed":False,"error":str(exc),"traceback":traceback.format_exc()}
        report["cases"][name]["seconds"]=time.monotonic()-start
        save()
        print(name, "PASS" if report["cases"][name]["passed"] else "FAIL",flush=True)
    def encode(name, frames, rate=1):
        path=base/(name+".mp4")
        raw=base/(name+".rgb")
        with raw.open("wb") as f:
            count=0
            for image in frames:
                image=np.ascontiguousarray(image,dtype=np.uint8)
                require(image.shape==(128,128,3),"Fixture shape")
                f.write(image.tobytes());count+=1
        require(count>=4,"Fixture too short")
        invoke(a.ffmpeg,["-hide_banner","-loglevel","error","-nostdin","-n","-f","rawvideo",
             "-pixel_format","rgb24","-video_size","128x128","-framerate",rate,"-i",raw,
             "-an","-c:v","libx264","-preset","ultrafast","-crf","12","-g","1","-pix_fmt","yuv420p",path])
        return path
    ws=base/"workspace"
    def setup():
        for x in (cli,worker,review,iw,exe/"media_p1_algorithms_tests.exe",exe/"media_video_intelligence_tests.exe"):
            require(x.is_file(),f"Missing rebuilt executable: {x}")
        invoke(cli,["workspace-init",ws])
        return {"workspace":str(ws)}
    save()
    check("setup",setup)
    common=[ws,worker,worker.stat().st_size,digest(worker)] if worker.is_file() else []
    images=[frame(17000+i) for i in range(64)]
    source=None
    def base_video():
        nonlocal source
        source=encode("source",images)
        return {"frames":len(images),"sha256":digest(source)}
    check("fixture_source",base_video)
    def compare(left,right,sp=1000,tp=1000):
        require(left is not None and right is not None,"Missing fixture")
        old=(digest(left),digest(right))
        result=json.loads(invoke(cli,["video-edit-review-appcontainer",*common,left,right,sp,tp],timeout=900))
        # Save raw results before assertions, including incorrect positive matches.
        dest=base/(left.stem+"--"+right.stem+".json")
        dest.write_text(json.dumps(result,indent=2,allow_nan=False),encoding="utf-8")
        report.setdefault("raw_edit_results",{})[left.stem+"--"+right.stem]=result
        require(old==(digest(left),digest(right)),"Source media modified")
        return result
    targets={}
    def transform_case(name,transform,modes):
        target=encode(name,(transform(images[i],k) for k,i in enumerate(range(8,16))))
        targets[name]=target
        return verify_segments(compare(source,target),[(8,15,0,7,False,modes)])
    def crop_case():
        # Off-center crop at x=8, y=24, side=88. Resample independently.
        mat=np.array([[128/88,0,-8/88],[0,128/88,-24/88],[0,0,1.]])
        return transform_case("offcenter_crop",lambda im,k:warp(im,mat),{7,8,9,10})
    check("01_offcenter_crop",crop_case)
    theta=math.radians(23)
    rotation=center([[math.cos(theta),-math.sin(theta),0],[math.sin(theta),math.cos(theta),0],[0,0,1]])
    check("02_arbitrary_rotation",lambda:transform_case("rotation",lambda im,k:warp(im,rotation),{8,9,10}))
    def affine_projective():
        aff=center([[1.08,.12,0],[.04,.92,0],[0,0,1]])
        pro=center([[1.04,.04,0],[.02,.96,0],[.22,-.15,1]])
        results={}
        errors={}
        for name,mat,modes in (("affine",aff,{9,10}),("projective",pro,{10})):
            try:
                results[name]=transform_case(name,lambda im,k:warp(im,mat),modes)
            except Exception as exc:
                errors[name]=str(exc)
        require(not errors,json.dumps(errors))
        return results
    check("03_affine_and_projective",affine_projective)
    def overlay(im,k):
        out=im.copy()
        x=4+(k*11)%64;y=6+(k*7)%64
        out[y:y+40,x:x+52]=[230,25,190]
        return out
    check("04_dynamic_overlay",lambda:transform_case("overlay",overlay,{6,11}))
    def mixed():
        ids=[5,10,21,34, 48,45,42,39, 5,10,21,34]
        target=encode("mixed_rate_reverse_reuse",(images[i] for i in ids),4)
        targets["mixed"]=target
        result=verify_segments(compare(source,target,1000,250),
             [(5,34,0,3,False,{0}),(39,48,4,7,True,{0}),(5,34,8,11,False,{0})])
        require(result["segments"][0]["speed_ratio"]>30,"Extreme-rate evidence missing")
        return result
    check("05_extreme_rate_mixed_edit",mixed)
    def long_case():
        # 2052 sampled frames crosses the original one-page 2048 limit.
        long=encode("long_source",(frame(900000+i) if i<2040 else images[i-2040] for i in range(2052)))
        late=encode("late_excerpt",images[2:10])
        result=verify_segments(compare(long,late),[(2042,2049,0,7,False,{0})])
        require(result["source_samples"]==2052 and result["approximate_retrieval"],"Long sparse timeline not exercised")
        return result
    check("06_long_timeline",long_case)
    def global_case():
        starts=[56,40,24,8,48,32,16,0]
        target=encode("eight_edits",(images[i] for s in starts for i in range(s,s+4)))
        targets["eight_edits"]=target
        labels=[(s,s+3,k*4,k*4+3,False,{0}) for k,s in enumerate(starts)]
        result=verify_segments(compare(source,target),labels,1.)
        require(result["target_verified_coverage"]==1.,"Known attainable maximum not achieved")
        return result
    check("07_global_known_optimum",global_case)
    def ambiguity():
        repeated=encode("repeated_source",[*images[:8],*images[20:36],*images[:8]])
        clip=encode("ambiguous_excerpt",images[:8])
        result=compare(repeated,clip)
        require(not result["search_incomplete"] and result["target_verified_coverage"]>=.95,
                "Repeated scene was not matched")
        require(result["source_ambiguous"] and result["alternative_coverage_ratio"]>=.8,
                "Equally valid source location was not marked ambiguous")
        return result
    check("08_repeated_scene_ambiguity",ambiguity)
    def library_case():
        library=base/"library";library.mkdir()
        # Force a different-file, cross-block comparison with non-full edits.
        require(source is not None,"Missing source")
        chosen={"a-source.mp4":source}
        for key in ("offcenter_crop","overlay","mixed","eight_edits"):
            require(key in targets,f"Missing encoded library fixture {key}")
            chosen["z-"+key+".mp4"]=targets[key]
        chosen["m-unrelated.mp4"]=encode("unrelated",(frame(75000+i) for i in range(12)))
        for name,path in chosen.items():shutil.copyfile(path,library/name)
        model=a.model
        if model is None:
            import torch
            from validation.model_inference.verify_cpu_inference import load_model
            from validation.model_inference.verify_native_onnx import Pooled
            torch.manual_seed(0);torch.set_num_threads(1);torch.use_deterministic_algorithms(True)
            loaded,_=load_model(a.repo,"mobilenet_v3_small")
            model=base/"primary.onnx"
            torch.onnx.export(Pooled(loaded).eval(),torch.zeros(1,3,224,224),str(model),
                dynamo=False,opset_version=17,input_names=["image"],output_names=["embedding"])
        model=model.resolve(strict=True)
        db=base/"library.sqlite"
        libws=base/"library-workspace"
        invoke(cli,["workspace-init",libws])
        summary=json.loads(invoke(sys.executable,[a.repo/"intelligence/library_intelligence/scale_library_review.py","--cli",cli,
            "--review",review,"--image-worker",iw,"--video-worker",worker,"--workspace",libws,
            "--library",library,"--model",model,"--model-sha256",digest(model),
            "--output",db,"--block",2,"--mode","sparse"],timeout=7200))
        require(summary["complete"] and summary["review_only"] and not summary["mutation_authorized"],"Unsafe library result")
        report["library_summary"]=summary
        require(summary["edit_retrieval"]["videos"]==len(chosen),"Edit index not exercised")
        require(summary["adaptive_cadence_unavailable"]>0,"Low-FPS optional dense rejection was not exercised")
        require(summary["adaptive_cross_rate_count"]>0,"Cross-rate refinement was not exercised")
        with sqlite3.connect(db.as_uri()+"?mode=ro",uri=True) as conn:
            edges={(x,y):(kind,json.loads(ev)) for x,y,kind,ev in conn.execute(
                "SELECT f.path,g.path,e.kind,e.evidence FROM edge e JOIN file f ON e.a=f.id JOIN file g ON e.b=g.id")}
            for name in chosen:
                if not name.startswith("z-"):continue
                pair=edges.get(("a-source.mp4",name),edges.get((name,"a-source.mp4")))
                require(pair is not None and pair[0]=="video_complex_edit_candidate",f"Missing complex edit edge {name}")
                require(any(pair[1].get(k,{}).get("segments") and not pair[1][k]["search_incomplete"]
                        for k in ("complex_edit_forward","complex_edit_backward")),f"No verified edit mapping {name}")
            require(not any("m-unrelated.mp4" in pair and row[0] in ("video_full_candidate","video_complex_edit_candidate","exact")
                       for pair,row in edges.items()),"Unrelated media matched")
        require(all(digest(library/name)==digest(path) for name,path in chosen.items()),"Library was modified")
        return summary
    check("09_full_library_complex_search",library_case)
    def negative():
        target=encode("negative",(frame(76000+i) for i in range(8)))
        result=compare(source,target)
        require(not result["search_incomplete"] and not result["segments"],"Negative pair not conclusively rejected")
        return result
    check("negative_control",negative)
    check("native_algorithms",lambda:invoke(exe/"media_p1_algorithms_tests.exe",[]))
    check("native_wire_protocol",lambda:invoke(exe/"media_video_intelligence_tests.exe",[]))
    check("sqlite_oracle",lambda:invoke(sys.executable,[a.repo/"tests/similarity_search/test_edit_library_index.py"]))
    check("edit_label_oracle",lambda:invoke(sys.executable,[a.repo/"tests/similarity_search/test_edit_corpus.py"]))
    report["passed"]=all(x["passed"] for x in report["cases"].values())
    report["nine_gap_passed"]=all(report["cases"].get(f"{i:02d}_{suffix}",{}).get("passed",False)
        for i,suffix in enumerate(("offcenter_crop","arbitrary_rotation","affine_and_projective","dynamic_overlay",
            "extreme_rate_mixed_edit","long_timeline","global_known_optimum","repeated_scene_ambiguity",
            "full_library_complex_search"),1))
    save()
    print(json.dumps({"passed":report["passed"],"nine_gap_passed":report["nine_gap_passed"],
                      "report":str(a.output),"fixture_directory":str(base)}),flush=True)
    return 0 if report["passed"] else 1

if __name__=="__main__":
    raise SystemExit(main())
