"""Engineering qualification of the independent audio expansion.

Synthetic DSP and contract checks do not establish real-corpus audio
identification accuracy, MOS, ASR, classification or stem quality.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))
from infrastructure.repository_paths import TOOL_PATHS

import argparse
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time
import traceback
import wave
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import enhance,write_pcm24,read_pcm,digest,require,normalize_loudness
from intelligence.audio_intelligence.audio_polyphonic_review import RATE
from contextlib import closing

def run(args,timeout=300,env=None):
    p=subprocess.run(list(map(str,args)),capture_output=True,timeout=timeout,env=env)
    require(p.returncode==0,f"Exit {p.returncode}: "+p.stdout[-4000:].decode(errors="replace")+"\n"+p.stderr[-6000:].decode(errors="replace"))
    return p.stdout.decode("utf-8",errors="replace")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("repo","build","scratch","ffmpeg","output"):p.add_argument("--"+k,type=Path,required=True)
    a=p.parse_args()
    for k in ("repo","build","scratch","ffmpeg"):setattr(a,k,getattr(a,k).resolve(strict=True))
    require(not a.output.exists(),"Report exists")
    base=Path(tempfile.mkdtemp(prefix="audio-expansion-",dir=a.scratch))
    exe=a.build/"Release";cli=exe/"media_cli.exe";worker=exe/"media_video_worker.exe"
    report={"scope":"audio_expansion_engineering","fixture_directory":str(base),"cases":{},
        "commit":run(["git","-C",a.repo,"rev-parse","HEAD"]).strip(),
        "real_gates":{k:"not_supplied" for k in ("polyphonic_corpus","subjective_mos","semantic_classification",
            "speech_recognition","learned_source_separation","restoration_subjective_quality","large_audio_library")},
        "release_passed":False}
    def save():
        tmp=a.output.with_suffix(".tmp")
        tmp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        os.replace(tmp,a.output)
    def check(name,fn):
        print("Running:",name,flush=True);start=time.monotonic()
        try:row={"passed":True,"evidence":fn()}
        except Exception as exc:row={"passed":False,"error":str(exc),"traceback":traceback.format_exc()}
        row["seconds"]=time.monotonic()-start
        report["cases"][name]=row;save();print(name,"PASS" if row["passed"] else "FAIL",flush=True)
    def tests(name):
        return run([sys.executable,a.repo/TOOL_PATHS[name],"-v"],300)
    check("01_restoration_math_and_pcm24",lambda:tests("test_audio_enhancement.py"))
    check("02_polyphonic_recognition_and_index",lambda:tests("test_audio_polyphonic_review.py"))
    check("03_harmonic_percussive_separation",lambda:tests("test_audio_separation.py"))
    check("04_offline_semantic_contracts",lambda:tests("test_audio_semantics.py"))
    def restoration():
        rate=16000;t=np.arange(rate*4)/rate
        clean=np.where(t>=.5,.23*np.sin(2*np.pi*437*t)+.13*np.sin(2*np.pi*893*t),0)
        clean=np.column_stack([clean,.7*clean]);rng=np.random.default_rng(921)
        noisy=clean+.035*rng.normal(size=clean.shape)+.08*np.sin(2*np.pi*60*t)[:,None]+.025
        source=base/"noisy.wav";output=base/"restored.wav";evidence=base/"restoration.json"
        write_pcm24(source,noisy,rate);sha=digest(source)
        run([sys.executable,a.repo/"intelligence/audio_intelligence/audio_enhancement.py","--source",source,"--source-sha256",sha,
            "--trusted-pcm","--dc","--hum",60,"--noise-interval",0,.45,"--output",output,"--report",evidence])
        y,r=read_pcm(output)
        before=float(np.mean((noisy[rate:]-clean[rate:])**2));after=float(np.mean((y[rate:]-clean[rate:])**2))
        require(r==rate and y.shape==noisy.shape and digest(source)==sha and after<before/3,"Restoration reference gate")
        return {"before_mse":before,"after_mse":after,"improvement_db":float(10*np.log10(before/after)),
            "source_sha256":sha,"output_sha256":digest(output)}
    check("05_restoration_encoded_roundtrip",restoration)
    def loudness_gate():
        rate=16000;t=np.arange(5*rate)/rate;x=(.05*np.sin(2*np.pi*437*t))[:,None]
        y,e=normalize_loudness(x,rate,a.ffmpeg,-24.,-1.)
        require(e["target_reached"] and e["measurement_after"]["true_peak_dbtp"]<=-.98 and
            np.corrcoef(x[:,0],y[:,0])[0,1]>.999999,"Loudness and phase preservation")
        return e
    check("06_measured_loudness",loudness_gate)
    def native_library():
        from tests.audio_processing.test_audio_polyphonic_review import music
        require(cli.is_file() and worker.is_file(),"Native Windows binaries required")
        root=base/"library";root.mkdir();ws=base/"workspace";db=base/"audio.sqlite"
        x,y=music(4),music(19)
        for name,signal in (("a.wav",x),("b.wav",x+.8*y),("c.wav",y)):
            with wave.open(str(root/name),"wb") as stream:
                stream.setnchannels(1);stream.setsampwidth(2);stream.setframerate(RATE)
                stream.writeframes(np.rint(signal[:,0]*32767).astype("<i2").tobytes())
        hashes={v.name:digest(v) for v in root.iterdir()}
        run([cli,"workspace-init",ws])
        summary=json.loads(run([sys.executable,a.repo/"intelligence/audio_intelligence/scale_audio_review.py","--cli",cli,
            "--worker",worker,"--worker-sha256",digest(worker),"--workspace",ws,"--library",root,
            "--output",db,"--complex-edits","--trusted-polyphonic-pcm"],600))
        require(summary["complete"] and summary["polyphonic"]["trusted_pcm_files"]==3,"Polyphonic catalog incomplete")
        with closing(sqlite3.connect(db.as_uri()+"?mode=ro",uri=True)) as conn:
            pairs={(a,b) for a,b in conn.execute("SELECT f.path,g.path FROM poly_edge e JOIN file f ON e.a=f.id JOIN file g ON e.b=g.id")}
            require(any(set(x)=={"a.wav","b.wav"} for x in pairs) and not any(set(x)=={"a.wav","c.wav"} for x in pairs),
                "Native integrated polyphonic positive/negative gate")
        require(hashes=={v.name:digest(v) for v in root.iterdir()},"Library mutated")
        return summary
    check("07_native_library_integration",native_library)
    check("08_long_stream_restoration",lambda:tests("test_audio_stream_restore.py"))
    check("09_long_neural_blocks_and_onnx",lambda:tests("test_audio_neural_processing.py"))
    check("10_clipping_and_reverberation",lambda:tests("test_audio_quality_recovery.py"))
    check("11_independent_production_metrics",lambda:tests("test_audio_production.py"))
    check("12_waveform_spectrogram_preview",lambda:tests("test_audio_preview.py"))
    def compressed_long():
        from intelligence.audio_intelligence.audio_stream_restore import restore_file
        rate=8000;t=np.arange(rate*135)/rate
        clean=.15*np.sin(2*np.pi*437*t)
        x=clean+.07*np.sin(2*np.pi*60*t)+.03
        source=base/"stream-input.wav";compressed=base/"stream-input.flac";out=base/"stream-output.wav"
        with wave.open(str(source),"wb") as f:
            f.setnchannels(1);f.setsampwidth(2);f.setframerate(rate)
            f.writeframes(np.rint(x*32767).astype("<i2").tobytes())
        run([a.ffmpeg,"-v","error","-nostdin","-i",source,"-c:a","flac",compressed])
        ffprobe=a.ffmpeg.with_name("ffprobe.exe")
        sha=digest(compressed)
        result=restore_file(compressed,out,a.ffmpeg,ffprobe,base,sha,max_seconds=150,dc=True,hum=60)
        require(result["frames"]==len(x) and digest(compressed)==sha,"Compressed long audio identity")
        with wave.open(str(out),"rb") as f:
            raw=f.readframes(f.getnframes())
            b=np.frombuffer(raw,dtype=np.uint8).reshape(-1,3).astype(np.int32)
            y=(b[:,0]|b[:,1]<<8|b[:,2]<<16);y=((y^0x800000)-0x800000)/8388608
        require(np.mean((y-clean)**2)<1e-7,"Long compressed restoration reference error")
        result["reference_mse"]=float(np.mean((y-clean)**2));return result
    check("13_long_compressed_audio_roundtrip",compressed_long)
    desktop=exe/"media_desktop.exe"
    if desktop.is_file():
        def qt():
            env=os.environ.copy();env["QT_QPA_PLATFORM"]="offscreen"
            run([desktop,"--self-test"],120,env)
            return {"scope":"Qt database and pagination self-test"}
        check("14_desktop_audio_review",qt)
    else:report["desktop_status"]="not_built"
    report["passed"]=len(report["cases"])>=13 and all(x["passed"] for x in report["cases"].values())
    save();print(json.dumps({"passed":report["passed"],"desktop_status":report.get("desktop_status","tested"),
        "release_passed":False,"report":str(a.output)}))
    if not report["passed"]:raise SystemExit(1)
if __name__=="__main__":main()
