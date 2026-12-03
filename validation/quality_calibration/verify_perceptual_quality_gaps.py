"""Nine-gap engineering qualification for perceptual quality.

Synthetic encodes and labels test mechanisms. Independent human MOS, measured
display profiles, real cross-codec corpora and player telemetry remain separate
release evidence. Native and independent trusted-corpus decoder paths are distinct.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import traceback

import numpy as np
from PIL import Image, ImageFilter
from intelligence.perceptual_quality.quality_reference_review import compare_media,display_profile,digest,probe,require
from intelligence.perceptual_quality.quality_mos_calibration import load_model
from intelligence.perceptual_quality.quality_joint_recommendation import collect_metadata
from intelligence.perceptual_quality.quality_playback_trace import analyze

def invoke(executable,args,timeout=600,stdin=None):
    proc=subprocess.run([str(executable),*map(str,args)],input=stdin,capture_output=True,timeout=timeout)
    require(proc.returncode==0,f"Exit {proc.returncode}: {proc.stderr.decode(errors='replace')[-5000:]}")
    return proc.stdout

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("repo","build","scratch","ffmpeg","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--ffprobe",type=Path)
    p.add_argument("--mos-model",type=Path);p.add_argument("--mos-model-sha256")
    p.add_argument("--display-profile",type=Path);p.add_argument("--display-profile-sha256")
    a=p.parse_args()
    for k in ("repo","build","scratch","ffmpeg"):
        setattr(a,k,getattr(a,k).resolve(strict=True))
    a.ffprobe=(a.ffprobe or a.ffmpeg.with_name("ffprobe"+a.ffmpeg.suffix)).resolve(strict=True)
    a.output=a.output.resolve();require(not a.output.exists(),"Report exists")
    require(bool(a.mos_model)==bool(a.mos_model_sha256) and bool(a.display_profile)==bool(a.display_profile_sha256),
            "Model and profile require exact digests")
    base=Path(tempfile.mkdtemp(prefix="perceptual-quality-",dir=a.scratch))
    exe=a.build/"Release"
    cli,iw,vw=(exe/(k+".exe") for k in ("media_cli","media_bmp_worker","media_video_worker"))
    ws=base/"workspace"
    report={"scope":"synthetic_engineering_qualification_not_real_subjective_accuracy",
        "fixture_directory":str(base),"cases":{},"raw_evidence":{},"passed":False,
        "release_passed":False,"production_evidence":{"subjective_mos":"not_supplied","measured_display":"not_supplied",
            "independent_real_codec_corpus":"not_run","real_player_telemetry":"not_run"}}
    def save():
        tmp=a.output.with_suffix(".tmp")
        tmp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        os.replace(tmp,a.output)
    def check(name,fn):
        print("Running:",name,flush=True);start=time.monotonic()
        try:
            evidence=fn()
            report["cases"][name]={"passed":True,"evidence":evidence}
        except Exception as exc:
            report["cases"][name]={"passed":False,"error":str(exc),"traceback":traceback.format_exc()}
        report["cases"][name]["seconds"]=time.monotonic()-start;save()
        print(name,"PASS" if report["cases"][name]["passed"] else "FAIL",flush=True)
    def setup():
        for x in (cli,iw,vw,exe/"media_p1_algorithms_tests.exe",exe/"media_video_intelligence_tests.exe"):
            require(x.is_file(),f"Missing native build artifact {x}")
        report["commit"]=subprocess.check_output(["git","-C",str(a.repo),"rev-parse","HEAD"],text=True).strip()
        report["binary_sha256"]={x.name:digest(x) for x in (cli,iw,vw,a.ffmpeg,a.ffprobe)}
        invoke(cli,["workspace-init",ws])
        return {"workspace":str(ws)}
    check("setup",setup)
    def native(command,path,worker=vw):
        data=json.loads(invoke(cli,[command,ws,worker,worker.stat().st_size,digest(worker),path]))
        report["raw_evidence"][command+"--"+path.stem]=data
        return data
    def native_image(path):return native("image-quality-appcontainer",path,iw)
    def native_video(path):return native("video-quality-all-frames-appcontainer",path)
    tags=["-colorspace","bt709","-color_primaries","bt709","-color_trc","bt709","-color_range","tv"]
    common=["-v","error","-nostdin","-n","-threads","1","-filter_threads","1"]
    def with_filter(options,chain):
        options=list(options)
        if "-vf" in options:
            i=options.index("-vf")+1;options[i]=options[i]+","+chain
        else:options.extend(["-vf",chain])
        return options
    def encode(name,frames,options=(),codec="libx264",rate=25,size=192,suffix=".mp4",color=None):
        path=base/(name+suffix)
        raw=np.asarray(frames,dtype=np.uint8)
        require(raw.ndim==4 and raw.shape[1:]==(size,size,3),"Invalid encoded fixture")
        if color is None:
            chain="scale=out_color_matrix=bt709,format=yuv420p,setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709"
        else:
            transfer=color[color.index("-color_trc")+1]
            chain="scale=out_color_matrix=bt2020,format=yuv420p10le,setparams=range=limited:color_primaries=bt2020:color_trc="+transfer+":colorspace=bt2020nc"
        invoke(a.ffmpeg,[*common,"-f","rawvideo","-pix_fmt","rgb24","-s",f"{size}x{size}","-r",rate,"-i","-",
            "-c:v",codec,*with_filter(options,chain),*(tags if color is None else color),path],timeout=300,stdin=raw.tobytes())
        return path
    def transcode(name,source,options,codec="ffv1",suffix=".mkv"):
        target=base/(name+suffix)
        chain="format=yuv420p,setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709"
        invoke(a.ffmpeg,[*common,"-i",source,"-c:v",codec,*with_filter(options,chain),*tags,target],timeout=300)
        return target
    def comparison(ref,target,profile=None):
        result=compare_media(a.ffmpeg,a.ffprobe,ref,target,128,600,profile=profile)
        report["raw_evidence"][ref.stem+"--"+target.stem]=result
        return result
    rng=np.random.default_rng(1937)
    yy,xx=np.indices((192,192))
    frames=[]
    for i in range(40):
        pattern=.5+.17*np.sin((xx+11*i)*.12)+.13*np.cos((yy-7*i)*.16)
        texture=.18*rng.standard_normal((192,192))
        plane=np.clip(pattern+texture,0,1)
        frames.append(np.repeat(np.uint8(plane*255)[...,None],3,axis=2))
    h264=None;ref=None
    def fixture():
        nonlocal h264,ref
        h264=encode("native",frames,["-pix_fmt","yuv420p","-crf","12","-preset","ultrafast","-g","1","-bf","0"])
        ref=encode("reference",frames[:12],["-pix_fmt","yuv420p"],codec="ffv1",suffix=".mkv")
        _,pts=probe(a.ffprobe,h264,128,120);require(len(pts)==40,"Fixture frame count")
        return {"native_frames":len(pts),"reference_sha256":digest(ref)}
    check("fixture_source",fixture)
    def run_tests(classname):
        return invoke(sys.executable,[a.repo/"tests/perceptual_quality/test_quality_perception.py",classname],timeout=300).decode(errors="replace")
    def mos_case():
        run_tests("MosTests")
        if a.mos_model:
            model=load_model(a.mos_model,a.mos_model_sha256)
            report["production_evidence"]["subjective_mos"]={"qualified_domains":list(model["domains"]),
                "model_sha256":a.mos_model_sha256,"provenance":model["provenance"]}
        return {"mechanism":"content-disjoint fit, held-out gate, uncertainty and abstention",
                "real_subjective_model":report["production_evidence"]["subjective_mos"]}
    check("01_no_reference_mos",mos_case)
    def multiscale():
        clean=base/"odd-clean.png";blur=base/"odd-blur.png"
        im=Image.fromarray(frames[0]).resize((193,177))
        im.save(clean);im.filter(ImageFilter.GaussianBlur(2)).save(blur)
        x,y=native_image(clean),native_image(blur)
        for z in (x,y):
            require([(v["factor"],v["width"],v["height"]) for v in z["quality_pyramid"]]==[(2,97,89),(4,49,45)],
                    "Native scale geometry")
        require(x["quality"]["edge_energy"]>y["quality"]["edge_energy"] and
                all(a["edge"]>b["edge"] for a,b in zip(x["quality_pyramid"],y["quality_pyramid"])),"Multiscale degradation oracle")
        return {"clean":x,"blur":y}
    check("02_native_multiscale",multiscale)
    def full_frames():
        x=native_video(h264)
        require(x["quality_scope"]=="all_decoded_visible_frames" and x["sample_count"]==40 and
                x["sampled_pixels"]==40*192*192 and x["frame_cadence"]["intervals"]==39,"Native all-frame coverage")
        raw=invoke(cli,["video-quality-all-frames-stream-appcontainer",ws,vw,vw.stat().st_size,digest(vw),h264])
        stream=[json.loads(line) for line in raw.splitlines()]
        require(len(stream)==42 and stream[0]["kind"]=="header" and stream[-1]["kind"]=="footer" and
                stream[-1]["complete"] and stream[-1]["source_sha256"]==digest(h264),"Per-frame stream footer")
        require(all(row["kind"]=="frame" and row["index"]==i and row["actual_ms"]==40*i and
                    row["quality"]["sampled_pixels"]==192*192 and len(row["quality_pyramid"])==2
                    for i,row in enumerate(stream[1:-1])),"Per-frame quality and time oracle")
        (base/"per-frame-quality.jsonl").write_bytes(raw)
        return {"frames":40,"summary":x,"stream":str(base/"per-frame-quality.jsonl")}
    check("03_all_frame_native_quality",full_frames)
    def cadence():
        held=list(frames)
        for i in range(10,14):held[i]=held[9]
        path=encode("cadence",held,["-vf","select=not(between(n\\,22\\,23))","-fps_mode","passthrough","-pix_fmt","yuv420p",
            "-crf","12","-preset","ultrafast","-g","1","-bf","0"])
        x=native_video(path)["frame_cadence"]
        _,pts=probe(a.ffprobe,path,128,120)
        require(len(pts)==38 and x["frames"]==38 and x["regular_cadence_supported"] and
                x["missing_nominal_slots"]==2 and x["long_gap_candidates"]==1 and x["bracketed_hold_runs"]>=1,
                "Encoded gap and repeated-content oracle")
        static=encode("static",[frames[0]]*16,["-pix_fmt","yuv420p","-crf","12","-g","1","-bf","0"])
        y=native_video(static)["frame_cadence"]
        require(y["bracketed_hold_runs"]==0 and y["missing_nominal_slots"]==0,"Static content false freeze")
        run_tests("PlaybackTests")
        return {"cadence":x,"static":y,"actual_player_telemetry":"not_run"}
    check("04_cadence_freeze_drop",cadence)
    def hdr_case():
        synthetic={"schema":1,"display_id":"fixture-only","instrument":"synthetic","measured_at":"fixture",
            "provenance":"synthetic mechanism not measurement","peak_nits":1000,"black_nits":0,
            "drive_nits":[0,10,100,500,1000,10000],"measured_nits":[0,10,100,500,1000,1000],
            "validation":[[5,5],[50,50],[750,750]]}
        if a.display_profile:
            require(digest(a.display_profile)==a.display_profile_sha256,"Display profile changed")
            synthetic=json.loads(a.display_profile.read_text(encoding="utf-8"))
        profile=display_profile(synthetic)
        evidence={}
        for transfer,expected in (("smpte2084",2),("arib-std-b67",3)):
            path=encode(transfer,frames[:8],["-pix_fmt","yuv420p10le","-preset","ultrafast","-crf","18",
                "-tag:v","hvc1","-x265-params","pools=1:frame-threads=1:log-level=error:colorprim=bt2020:transfer="+transfer+":colormatrix=bt2020nc"],
                codec="libx265",rate=8,color=["-colorspace","bt2020nc","-color_primaries","bt2020","-color_trc",transfer,"-color_range","tv"])
            x=native_video(path);require(x["color_profile"]==expected and x["sample_count"]==8,"Native HDR transfer/coverage")
            y=comparison(path,path,profile)
            require(y["hdr_luminance_profile_used"] and y["metrics"]["mse"]["mean"]==0 and y["matched_frames"]==8,
                    "HDR luminance identity")
            evidence[transfer]={"native":x,"reference":y}
        if a.display_profile:
            require(digest(a.display_profile)==a.display_profile_sha256,"Display profile changed")
            report["production_evidence"]["measured_display"]={"sha256":a.display_profile_sha256,"validation_mae_nits":profile["validation_mae_nits"]}
        return {"profiles":evidence,"synthetic_profile":a.display_profile is None,
                "display_color_fidelity_qualified":False}
    check("05_hdr_luminance",hdr_case)
    def codecs():
        evidence={}
        profiles=[
            ("h264","libx264",["-preset","ultrafast"],["-crf","12"],["-crf","42"],".mp4"),
            ("hevc","libx265",["-preset","ultrafast","-x265-params","pools=1:frame-threads=1:log-level=error"],["-crf","12"],["-crf","42"],".mp4"),
            ("vp9","libvpx-vp9",["-b:v","0","-deadline","good","-cpu-used","5"],["-crf","12"],["-crf","55"],".webm"),
            ("av1","libaom-av1",["-b:v","0","-cpu-used","8"],["-crf","12"],["-crf","55"],".mkv")]
        for name,encoder,options,high,low,ext in profiles:
            results=[]
            for label,setting in (("high",high),("low",low)):
                target=transcode(name+"-"+label,ref,["-pix_fmt","yuv420p",*options,*setting],encoder,ext)
                results.append(comparison(ref,target))
            x,y=results
            require(x["candidate_codec"]==name and y["candidate_codec"]==name and
                x["reference_coverage"]==y["reference_coverage"]==1 and
                x["metrics"]["ssim"]["mean"]>y["metrics"]["ssim"]["mean"] and
                x["metrics"]["mse"]["mean"]<y["metrics"]["mse"]["mean"],"Independent within-codec quality order "+name)
            evidence[name]={"high":x,"low":y}
        return evidence
    check("06_cross_codec_reference",codecs)
    def resolution():
        small=transcode("small",ref,["-vf","scale=96:96:flags=area","-pix_fmt","yuv420p"])
        up=transcode("upsampled",small,["-vf","scale=192:192:flags=bilinear","-pix_fmt","yuv420p"])
        exact=comparison(ref,ref);low=comparison(ref,small);large=comparison(ref,up)
        require(exact["metrics"]["ssim"]["mean"]>large["metrics"]["ssim"]["mean"] and
                low["candidate_size"]==[96,96] and large["candidate_size"]==[192,192] and
                large["metrics"]["highband_energy_ratio"]["mean"]<.7 and
                large["metrics"]["highband_correlation"]["mean"]<.95 and not large["native_origin_proven"],
                "Known native-detail versus interpolation oracle")
        return {"native":exact,"lower_resolution":low,"upsampled":large}
    check("07_cross_resolution_detail",resolution)
    def full_reference():
        missing=transcode("missing",ref,["-vf","select=not(between(n\\,5\\,6))","-fps_mode","passthrough","-pix_fmt","yuv420p"])
        exact=comparison(ref,ref);loss=comparison(ref,missing)
        require(exact["matched_frames"]==12 and exact["temporal_pairs"]==11 and
                exact["metrics"]["motion_mse"]["mean"]==0 and exact["metrics"]["ms_ssim"]["mean"]>.99999 and
                loss["missing_reference_frames"]==2 and loss["matched_frames"]==10 and loss["metrics"]["mse"]["mean"]==0,
                "Registered full-reference temporal coverage oracle")
        return {"identity":exact,"missing":loss}
    check("08_full_reference_video",full_reference)
    def joint():
        run_tests("JointTests")
        metadata=collect_metadata(a.ffprobe,h264)
        require(len(metadata["streams"])==1 and metadata["streams"][0]["type"]=="video","Metadata inventory")
        return {"joint_policy":"tested with synthetic MOS and verified/invalid audio evidence","actual_metadata":metadata,
                "real_calibrated_joint_group":"not_run"}
    check("09_joint_keeper_recommendation",joint)
    check("native_algorithms",lambda:invoke(exe/"media_p1_algorithms_tests.exe",[]).decode(errors="replace"))
    check("native_wire_protocol",lambda:invoke(exe/"media_video_intelligence_tests.exe",[]).decode(errors="replace"))
    report["nine_gap_passed"]=all(v["passed"] for k,v in report["cases"].items() if k[:2].isdigit()) and \
        sum(k[:2].isdigit() for k in report["cases"])==9
    report["passed"]=report["nine_gap_passed"] and all(v["passed"] for v in report["cases"].values())
    save();print(json.dumps({"passed":report["passed"],"nine_gap_passed":report["nine_gap_passed"],
        "release_passed":False,"report":str(a.output)}),flush=True)
    if not report["passed"]:raise SystemExit(1)

if __name__=="__main__":main()
