"""Seven independent audio engineering checks; not real-corpus validation."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import traceback
import wave
import numpy as np
from intelligence.audio_intelligence.audio_edit_review import observe,review,digest,require
from intelligence.audio_intelligence.audio_reference_quality import compare_audio_reference
from intelligence.audio_intelligence.audio_visual_fusion import compare as compare_av

def invoke(exe,args,timeout=600,stdin=None):
    proc=subprocess.run([str(exe),*map(str,args)],input=stdin,capture_output=True,timeout=timeout)
    require(proc.returncode==0,f"Exit {proc.returncode}: {proc.stderr.decode(errors='replace')[-6000:]}")
    return proc.stdout

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("repo","build","scratch","ffmpeg","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--ffprobe",type=Path)
    a=p.parse_args()
    for key in ("repo","build","scratch","ffmpeg"):setattr(a,key,getattr(a,key).resolve(strict=True))
    a.ffprobe=(a.ffprobe or a.ffmpeg.with_name("ffprobe"+a.ffmpeg.suffix)).resolve(strict=True)
    a.output=a.output.resolve();require(not a.output.exists(),"Evidence already exists")
    base=Path(tempfile.mkdtemp(prefix="audio-intelligence-",dir=a.scratch));ws=base/"workspace"
    cli=a.build/"Release/media_cli.exe";worker=a.build/"Release/media_video_worker.exe"
    report={"scope":"synthetic_engineering_qualification_not_real_audio_corpus","fixture_directory":str(base),
        "cases":{},"raw_evidence":{},"passed":False,"release_passed":False}
    def save():
        tmp=a.output.with_suffix(".tmp")
        tmp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8");os.replace(tmp,a.output)
    def check(name,fn):
        print("Running:",name,flush=True);start=time.monotonic()
        try:report["cases"][name]={"passed":True,"evidence":fn()}
        except Exception as e:report["cases"][name]={"passed":False,"error":str(e),"traceback":traceback.format_exc()}
        report["cases"][name]["seconds"]=time.monotonic()-start;save()
        print(name,"PASS" if report["cases"][name]["passed"] else "FAIL",flush=True)
    def setup():
        for path in (cli,worker,a.build/"Release/media_p1_algorithms_tests.exe",a.build/"Release/media_video_intelligence_tests.exe"):
            require(path.is_file(),f"Missing build artifact {path}")
        report["commit"]=invoke("git",["-C",a.repo,"rev-parse","HEAD"]).decode().strip()
        report["binary_sha256"]={x.name:digest(x) for x in (cli,worker,a.ffmpeg,a.ffprobe)}
        invoke(cli,["workspace-init",ws]);return {"workspace":str(ws)}
    check("setup",setup)
    rng=np.random.default_rng(17)
    notes=[42]
    for _ in range(31):
        notes.append(int(rng.choice([x for x in range(40,350,17) if abs(x-notes[-1])>=24])))
    rate=48000
    note_samples=24576 # exactly 32 native fingerprint hops
    def tone_sequence(seq):
        time=np.arange(note_samples)/rate;segments=[]
        for peak in seq:
            f=peak*8000/1024
            # Independent carrier phase and tapered boundaries. The fundamental
            # dominates a weaker harmonic, avoiding trivial pure-tone equality.
            signal=.45*np.sin(2*np.pi*f*time)+.06*np.sin(4*np.pi*f*time+.4)
            fade=384;signal[:fade]*=np.linspace(0,1,fade);signal[-fade:]*=np.linspace(1,0,fade)
            segments.append(signal)
        return np.concatenate(segments)
    source_data=tone_sequence(notes)
    negative_data=tone_sequence(list(np.random.default_rng(99).permutation(notes)))
    def write(name,values):
        path=base/(name+".wav")
        array=np.asarray(values,dtype=np.float64)
        if array.ndim==1:array=array[:,None]
        with wave.open(str(path),"wb") as out:
            out.setnchannels(array.shape[1]);out.setsampwidth(2);out.setframerate(rate)
            out.writeframes(np.rint(np.clip(array,-1,32767/32768)*32768).astype("<i2").tobytes())
        return path
    def convert(name,path,filters):
        target=base/(name+".wav")
        invoke(a.ffmpeg,["-v","error","-nostdin","-n","-threads","1","-i",path,"-af",filters,
            "-ar",rate,"-c:a","pcm_s16le",target]);return target
    source=negative=None
    obs={}
    def fingerprint(path):
        if path not in obs:obs[path]=observe(cli,ws,worker,path)
        return obs[path]
    def match(left,right):
        result=review(fingerprint(left),fingerprint(right))
        report["raw_evidence"][left.stem+"--"+right.stem]=result;save()
        return result
    def quality(path):
        data=json.loads(invoke(cli,["audio-quality-appcontainer",ws,worker,worker.stat().st_size,digest(worker),path]))
        report["raw_evidence"]["quality--"+path.stem]=data;save();return data
    def fixture():
        nonlocal source,negative
        source=write("source",source_data);negative=write("negative",negative_data)
        require(len(fingerprint(source)["frames"])>=900,"Native audio timeline extent")
        return {"source_sha256":digest(source),"negative_sha256":digest(negative),"seconds":len(source_data)/rate}
    check("fixture_source",fixture)
    def transforms():
        outputs={}
        cases=(("tempo", "atempo=1.25",1.25,1.),
               ("pitch","asetrate=53856,aresample=48000,atempo=0.891265597",1.,1.122),
               ("linked","asetrate=57600,aresample=48000",1.2,1.2))
        for name,filters,speed,pitch in cases:
            path=convert(name,source,filters);result=match(source,path)
            require(result["verified"] and result["target_interval_coverage"]>=.80,name+" verified target coverage")
            best=max(result["segments"],key=lambda x:x["matched_points"])
            require(abs(best["rate"]-speed)<=.06 and abs(best["pitch"]-pitch)<=.04,name+" transform estimation")
            outputs[name]=result
        return outputs
    check("01_pitch_and_tempo",transforms)
    def reorder():
        target=write("reordered",np.concatenate([source_data[16*note_samples:24*note_samples],
            source_data[:8*note_samples],source_data[24*note_samples:]]))
        result=match(source,target)
        require(result["verified"] and result["target_interval_coverage"]>=.85 and len(result["segments"])==3,"Three disjoint audio excerpts")
        expected=[16*32,0,24*32]
        require(all(abs(s["source_first"]-x)<=20 for s,x in zip(result["segments"],expected)),"Reordered source localization")
        return result
    check("02_reordered_excerpts",reorder)
    def mix():
        time=np.arange(len(source_data))/rate
        target=write("noisy_mix",source_data+.035*np.random.default_rng(437).normal(size=len(time))+.05*np.sin(2*np.pi*310*time))
        r=match(source,target);n=match(source,negative)
        require(r["verified"] and r["target_interval_coverage"]>=.85 and not n["verified"],"Noisy mix or unrelated false acceptance")
        return {"mixed":r,"unrelated":n,"noise_rms":.035,"interfering_tone_amplitude":.05}
    check("03_noise_and_mix",mix)
    def multichannel():
        left=source_data[:rate*3];right=-left
        path=write("antiphase",np.column_stack([left,right]))
        data=quality(path)["channel_quality"]
        require(data["frames"]==len(left) and len(data["channels"])==2 and
            data["correlation"][0][1]<-.9999 and data["cancellation_ratio"]<1e-5 and
            min(c["rms"] for c in data["channels"])>.2,"Downmix cancellation must not erase channel quality")
        clip=write("clipped_channel",np.column_stack([left,np.sign(left)*1.1]))
        c=quality(clip)["channel_quality"]["channels"]
        require(c[0]["clipped_fraction"]==0 and c[1]["clipped_fraction"]>.99,"Channel-local clipping")
        return {"antiphase":data,"clipping":c}
    check("04_multichannel_quality",multichannel)
    def reference():
        clean=write("reference_audio",source_data[:rate*4])
        degraded=write("degraded_audio",np.clip(source_data[:rate*4]*3,-1,1))
        exact=compare_audio_reference(a.ffmpeg,a.ffprobe,clean,clean)
        bad=compare_audio_reference(a.ffmpeg,a.ffprobe,clean,degraded)
        report["raw_evidence"]["audio_reference"]={"exact":exact,"degraded":bad}
        require(exact["channel_metrics"][0]["mse"]==0 and bad["channel_metrics"][0]["mse"]>0 and
            bad["channel_metrics"][0]["candidate_clip_fraction"]>.1 and
            all(x["weighted_log_spectral_distance_db"]>0 for x in bad["channel_metrics"][0]["spectral"]) and
            exact["reference_loudness"]["integrated_lufs"] is not None,"Independent perceptual proxy and loudness evidence")
        return {"identity":exact,"degraded":bad}
    check("05_audio_reference_quality",reference)
    def audiovisual():
        # Real encoded video with identical visual frames and either matching
        # or independently reordered soundtrack. No synthetic fusion inputs.
        frame_rng=np.random.default_rng(719)
        pixels=frame_rng.integers(0,256,(16,96,96,3),dtype=np.uint8)
        movies=[]
        for name,track in (("av_source",source),("av_copy",source),("av_replaced",negative)):
            movie=base/(name+".mp4")
            invoke(a.ffmpeg,["-v","error","-nostdin","-n","-threads","1","-filter_threads","1","-f","rawvideo","-pix_fmt","rgb24",
                "-s","96x96","-r","1","-i","-","-i",track,"-c:v","libx264","-pix_fmt","yuv420p",
                "-g","1","-bf","0","-preset","ultrafast","-c:a","aac","-b:a","192k","-shortest",movie],stdin=pixels.tobytes())
            movies.append(movie)
        x=compare_av(cli,worker,ws,movies[0],movies[1]);y=compare_av(cli,worker,ws,movies[0],movies[2])
        report["raw_evidence"]["audiovisual"]={"same":x,"replaced":y};save()
        require(x["fusion"]["status"]=="corroborated_excerpt" and y["fusion"]["status"]!="corroborated_excerpt",
            "Cross-modal corroboration versus replaced audio")
        return {"same":x,"replaced":y}
    check("06_audio_visual_fusion",audiovisual)
    def library():
        import shutil,sqlite3
        root=base/"audio-library";root.mkdir()
        for path in (source,negative,base/"tempo.wav",base/"pitch.wav",base/"reordered.wav",base/"noisy_mix.wav"):
            shutil.copyfile(path,root/path.name)
        db=base/"audio.sqlite"
        summary=json.loads(invoke(sys.executable,[a.repo/"intelligence/audio_intelligence/scale_audio_review.py","--cli",cli,"--worker",worker,
            "--worker-sha256",digest(worker),"--workspace",ws,"--library",root,"--output",db,"--complex-edits"]))
        report["raw_evidence"]["library_summary"]=summary;save()
        require(summary["complete"] and summary["complex_edits"] is not None,"Disk audio edit index not exercised")
        with sqlite3.connect(db.as_uri()+"?mode=ro",uri=True) as conn:
            pairs={}
            for l,r,e in conn.execute("SELECT l.path,r.path,e.evidence FROM edit_edge e JOIN file l ON e.a=l.id JOIN file r ON e.b=r.id"):
                value=json.loads(e)
                if value["forward"]["verified"] or value["backward"]["verified"]:pairs[frozenset((l,r))]=value
            for name in ("tempo.wav","pitch.wav","reordered.wav","noisy_mix.wav"):
                require(frozenset(("source.wav",name)) in pairs,"Missing transformed library pair "+name)
            require(not any("negative.wav" in x for x in pairs),"Unrelated library match")
        return summary
    check("07_disk_audio_search",library)
    check("native_algorithms",lambda:invoke(a.build/"Release/media_p1_algorithms_tests.exe",[]).decode(errors="replace"))
    check("native_wire_protocol",lambda:invoke(a.build/"Release/media_video_intelligence_tests.exe",[]).decode(errors="replace"))
    check("independent_audio_math",lambda:invoke(sys.executable,[a.repo/"tests/audio_processing/test_audio_intelligence.py"]).decode(errors="replace"))
    report["seven_gap_passed"]=sum(k[:2].isdigit() for k in report["cases"])==7 and all(v["passed"] for k,v in report["cases"].items() if k[:2].isdigit())
    report["passed"]=report["seven_gap_passed"] and all(v["passed"] for v in report["cases"].values())
    save();print(json.dumps({"passed":report["passed"],"seven_gap_passed":report["seven_gap_passed"],
        "release_passed":False,"report":str(a.output)}),flush=True)
    if not report["passed"]:raise SystemExit(1)
if __name__=="__main__":main()
