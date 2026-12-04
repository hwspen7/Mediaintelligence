"""System-level engineering qualification on a dedicated Windows scratch root.

Uses actual native binaries, prior independent fixtures, hard process-tree
commit/child limits, immutable generations, and read-only source validation.
Real large media, separate physical disks, 72-hour soak and signed desktop
deployment are separate gates. Never mutates an operator's media library.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))
from infrastructure.repository_paths import TOOL_PATHS

import argparse
from contextlib import closing
import ctypes as C
from ctypes import wintypes as W
import json
import math
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
import traceback
import wave
from infrastructure.system_services.system_job import run_job
from infrastructure.system_services.release_package import REQUIRED,DESKTOP_REQUIRED,REQUIRED_LICENSES,install,activate,digest,require

def sparse_mp4(source,target,free_bytes):
    import msvcrt
    require(os.name=="nt" and free_bytes>=16*1024**3,"Large sparse fixture policy")
    data=source.read_bytes();require(len(data)<32*1024**2,"Small source fixture required")
    offset=0;moov=None;mdat=False
    while offset<len(data):
        require(len(data)-offset>=8,"Truncated MP4 header")
        length,kind=struct.unpack_from(">I4s",data,offset)
        if length==1:length=struct.unpack_from(">Q",data,offset+8)[0]
        elif length==0:length=len(data)-offset
        require(8<=length<=len(data)-offset,"Invalid MP4 box extent")
        if kind==b"mdat":mdat=True
        if kind==b"moov":
            require(mdat and offset+length==len(data),"Expected terminal moov")
            moov=offset
        offset+=length
    require(moov is not None,"Missing moov")
    kernel=C.WinDLL("kernel32",use_last_error=True)
    control=kernel.DeviceIoControl
    control.argtypes=[W.HANDLE,W.DWORD,C.c_void_p,W.DWORD,C.c_void_p,W.DWORD,C.POINTER(W.DWORD),C.c_void_p]
    control.restype=W.BOOL
    with target.open("xb") as stream:
        returned=W.DWORD()
        if not control(msvcrt.get_osfhandle(stream.fileno()),0x900C4,None,0,None,0,C.byref(returned),None):
            raise C.WinError(C.get_last_error())
        stream.write(data[:moov])
        stream.write(struct.pack(">I4sQ",1,b"free",free_bytes))
        stream.seek(moov+free_bytes);stream.write(data[moov:]);stream.flush();os.fsync(stream.fileno())
    size=kernel.GetCompressedFileSizeW;size.argtypes=[W.LPCWSTR,C.POINTER(W.DWORD)];size.restype=W.DWORD
    high=W.DWORD();C.set_last_error(0);low=size(str(target),C.byref(high))
    if low==0xffffffff and C.get_last_error():raise C.WinError(C.get_last_error())
    allocated=(high.value<<32)|low
    require(target.stat().st_size==len(data)+free_bytes and allocated<64*1024**2,"Sparse physical allocation policy")
    return {"logical_bytes":target.stat().st_size,"allocated_bytes":allocated,"moov_offset":moov+free_bytes}

def snapshot(db):
    with closing(sqlite3.connect(db.as_uri()+"?mode=ro",uri=True)) as conn:
        require(conn.execute("PRAGMA integrity_check").fetchone()==("ok",) and
            conn.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete index")
        files=conn.execute("SELECT path,sha FROM file ORDER BY path").fetchall()
        features=conn.execute("SELECT sha,frames,hex(payload) FROM feature ORDER BY sha").fetchall()
        edges={}
        for table in ("candidate","edge","edit_candidate","edit_edge"):
            value="e.votes" if table.endswith("candidate") else "e.evidence"
            edges[table]=conn.execute(f"SELECT a.path,b.path,{value} FROM {table} e JOIN file a ON a.id=e.a JOIN file b ON b.id=e.b ORDER BY a.path,b.path").fetchall()
        return files,features,edges

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("repo","build","scratch","ffmpeg","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--second-volume",type=Path)
    p.add_argument("--real-large-manifest",type=Path)
    p.add_argument("--scale-dataset",type=Path)
    p.add_argument("--soak-hours",type=float,default=0)
    p.add_argument("--job-memory-gib",type=int,default=8)
    p.add_argument("--job-process-limit",type=int,default=64)
    p.add_argument("--package-stage",type=Path)
    p.add_argument("--package-manifest",type=Path)
    p.add_argument("--package-manifest-sha256")
    p.add_argument("--package-signer-thumbprint")
    p.add_argument("--scratch-limit-gib",type=int,default=64)
    a=p.parse_args()
    require(os.name=="nt" and 0<=a.soak_hours<=168 and math.isfinite(a.soak_hours),"Windows native policy")
    for k in ("repo","build","scratch","ffmpeg"):setattr(a,k,getattr(a,k).resolve(strict=True))
    require(not a.output.exists(),"Evidence output exists")
    require(1<=a.scratch_limit_gib<=1024,"Invalid scratch policy")
    package=(a.package_stage,a.package_manifest,a.package_manifest_sha256,a.package_signer_thumbprint)
    require(not any(package) or all(package),"Signed package gate requires stage, manifest, digest and independently trusted signer")
    a.output=a.output.resolve()
    if a.scale_dataset:
        root=a.scale_dataset.resolve(strict=True)
        require(not a.scratch.is_relative_to(root) and not root.is_relative_to(a.scratch) and not a.output.is_relative_to(root),"Scale dataset overlap")
    base=Path(tempfile.mkdtemp(prefix="system-safety-",dir=a.scratch))
    exe=a.build/"Release";cli=exe/"media_cli.exe";iw=exe/"media_bmp_worker.exe";vw=exe/"media_video_worker.exe"
    report={"schema":1,"scope":"system_engineering_qualification","fixture_directory":str(base),"cases":{},
        "real_gates":{k:{"status":"not_supplied"} for k in ("large_media","mixed_scale","physical_cross_disk","72h_soak","signed_desktop_release")},
        "release_passed":False,"child_reports":{}}
    def save():
        tmp=a.output.with_suffix(".tmp")
        tmp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8");os.replace(tmp,a.output)
    def check(name,fn,real=False):
        print("Running:",name,flush=True);start=time.monotonic()
        try:result={"passed":True,"evidence":fn()}
        except Exception as exc:result={"passed":False,"error":str(exc),"traceback":traceback.format_exc()}
        result["seconds"]=time.monotonic()-start
        if real:result["status"]="passed" if result["passed"] else "failed";report["real_gates"][name]=result
        else:report["cases"][name]=result
        save();print(name,"PASS" if result["passed"] else "FAIL",flush=True)
    def retain_child(name,path):
        # Preserve the actual subtest errors even when the parent exits 1.
        try:
            data=json.loads(path.read_text(encoding="utf-8-sig"))
            failures={k:v.get("error","") for k,v in data.get("cases",{}).items() if v.get("passed") is False}
            report["child_reports"][name]={"path":str(path),"failures":failures,
                "failure":data.get("failure"),"passed":data.get("passed",data.get("fixture_passed"))}
            save()
            return data
        except (OSError,ValueError,TypeError) as exc:
            report["child_reports"][name]={"path":str(path),"read_error":str(exc)}
            save()
            return None
    def command(name,args,timeout=1800,success=True):
        log=base/(name+".log")
        result=run_job(args,log,timeout,a.job_memory_gib*1024**3,a.job_process_limit)
        require(not result["timed_out"] and result["orphaned_processes"]==0 and
            0<result["peak_job_commit_bytes"]<=result["memory_limit_bytes"],"Job resource/cleanup failure: "+json.dumps(result))
        require((result["returncode"]==0)==success,"Unexpected process outcome: "+json.dumps(result)+"\n"+log.read_bytes()[-5000:].decode(errors="replace"))
        return result
    def jsoncmd(name,args,timeout=1800):
        result=command(name,args,timeout)
        return json.loads(Path(result["log"]).read_text(encoding="utf-8-sig")),result
    def workflow(name,script,extra=(),timeout=7200,expected="passed"):
        scratch=base/(name+"-scratch");scratch.mkdir();out=base/(name+".json")
        try:
            job=command(name,[sys.executable,a.repo/TOOL_PATHS[script],"--repo",a.repo,"--build",a.build,
                "--scratch",scratch,"--ffmpeg",a.ffmpeg,"--output",out,*extra],timeout)
        finally:
            result=retain_child(name,out)
        require(result is not None and result.get(expected) is True,"Workflow gate failed: "+name)
        return result,job
    def setup():
        binaries=(cli,iw,vw,exe/"media_library_review.exe",exe/"media_archive_review.exe")
        require(all(x.is_file() for x in binaries),"Missing native binaries")
        report["commit"]=subprocess.check_output(["git","-C",str(a.repo),"rev-parse","HEAD"],text=True).strip()
        report["binary_sha256"]={x.name:digest(x) for x in binaries}
        # Import heavy reference libraries in a short-lived process so
        # PyTorch and its allocator do not persist in the test orchestrator.
        preflight=subprocess.run([sys.executable,str(a.repo/"validation/model_inference/qualification_dependencies.py")],
            capture_output=True,text=True,encoding="utf-8",errors="replace",timeout=180)
        report["dependencies"]=json.loads(preflight.stdout)
        if preflight.stderr:report["dependencies"]["stderr"]=preflight.stderr[-4000:]
        require(preflight.returncode==0 and report["dependencies"]["passed"],
            "Qualification dependency preflight failed: "+json.dumps(report["dependencies"]["errors"]))
        return report["binary_sha256"]
    check("setup",setup)
    if not report["cases"]["setup"]["passed"]:
        report.update(passed=False,seven_gap_passed=False)
        save()
        print(json.dumps({"passed":False,"seven_gap_passed":False,"release_passed":False,"report":str(a.output)}))
        raise SystemExit(1)
    ws=base/"workspace";command("workspace",[cli,"workspace-init",ws],120)
    worker_common=[ws,vw,vw.stat().st_size,digest(vw)]
    image_common=[ws,iw,iw.stat().st_size,digest(iw)]
    def large():
        small=base/"small.mp4"
        command("large-encode",[a.ffmpeg,"-v","error","-nostdin","-n","-f","lavfi","-i",
            "testsrc2=size=64x48:rate=1:duration=6","-an","-c:v","libx264","-g","1","-bf","0","-pix_fmt","yuv420p",small],120)
        expected,first_job=jsoncmd("large-small",[cli,"video-paged-summary-appcontainer",*worker_common,small],120)
        huge=base/"large-sparse.mp4";geometry=sparse_mp4(small,huge,16*1024**3+1024)
        actual,job=jsoncmd("large-decode",[cli,"video-paged-summary-appcontainer",*worker_common,huge,"600000"],720)
        require(actual==expected and actual["samples"]==6,"64-bit container decode parity")
        huge.unlink()
        return {"scope":"sparse_container_with_terminal_moov_above_16GiB_not_real_long_video",
            "geometry":geometry,"summary":actual,"resources":job,"baseline_resources":first_job}
    check("01_large_container",large)
    audio=None;p0=None
    def mixed():
        nonlocal audio,p0
        # One job covers the full image/video and audio processes in
        # concurrent pipelines, not merely individual worker budgets.
        d=base/"mixed-scratch";d.mkdir()
        ap=base/"mixed-audio.json";vp=base/"mixed-visual.json"
        aa=d/"audio";vv=d/"visual";aa.mkdir();vv.mkdir()
        common=["--repo",a.repo,"--build",a.build,"--ffmpeg",a.ffmpeg]
        commands=[[sys.executable,a.repo/"validation/audio_precision/verify_audio_intelligence_gaps.py",*common,"--scratch",aa,"--output",ap],
            [sys.executable,a.repo/"validation/library_integrity/verify_p0_workflows.py",*common,"--scratch",vv,"--output",vp,"--skip-baseline"]]
        helper="import subprocess,sys,json; from concurrent.futures import ThreadPoolExecutor; cmds=json.loads(sys.argv[1]); pool=ThreadPoolExecutor(2); codes=list(pool.map(subprocess.call,cmds)); pool.shutdown(); sys.exit(int(any(codes)))"
        try:
            job=command("mixed-process-tree",[sys.executable,"-I","-c",helper,json.dumps([[str(x) for x in c] for c in commands])],14400)
        finally:
            audio=retain_child("mixed-audio",ap)
            p0=retain_child("mixed-visual",vp)
        require(audio is not None and p0 is not None and audio["passed"] and p0["fixture_passed"],"Concurrent mixed pipeline evidence")
        return {"audio_report":str(ap),"visual_report":str(vp),"resources":job}
    check("02_mixed_process_tree",mixed)
    def incremental():
        require(audio is not None and audio.get("passed") is True,"Audio index prerequisite failed; inspect mixed-audio child report")
        directory=Path(audio["fixture_directory"]);root=directory/"audio-library";prior=directory/"audio.sqlite"
        before=digest(prior)
        (root/"tempo.wav").rename(root/"renamed.wav")
        (root/"negative.wav").unlink()
        # New byte identity with genuine reversed PCM, not just changed name.
        with wave.open(str(root/"source.wav"),"rb") as stream:
            params=stream.getparams();raw=stream.readframes(stream.getnframes())
        stride=params.nchannels*params.sampwidth
        with wave.open(str(root/"reverse-new.wav"),"wb") as stream:
            stream.setparams(params);stream.writeframes(b"".join(raw[i:i+stride] for i in range(len(raw)-stride,-1,-stride)))
        x=base/"incremental.sqlite";y=base/"cold.sqlite"
        common=[sys.executable,a.repo/"intelligence/audio_intelligence/scale_audio_review.py","--cli",cli,"--worker",vw,"--worker-sha256",digest(vw),
            "--workspace",ws,"--library",root,"--complex-edits"]
        reused,_=jsoncmd("incremental-index",[*common,"--output",x,"--reuse-from",prior,"--reuse-sha256",before])
        cold,_=jsoncmd("cold-index",[*common,"--output",y])
        require(digest(prior)==before and reused["reused_features"]==5 and reused["decoded_features"]==1 and
            cold["decoded_features"]==6 and snapshot(x)==snapshot(y),"Incremental/cold parity or immutable generation")
        return {"reused":reused,"cold":cold,"prior_sha256":before,"scope":"audio_incremental_features_full_retrieval_revalidation"}
    check("03_incremental_index",incremental)
    def channel_reverse():
        from intelligence.audio_intelligence.audio_channel_review import observe_channel,compare_channels
        require(audio is not None and audio.get("cases",{}).get("fixture_source",{}).get("passed") is True,"Audio fingerprint fixture prerequisite failed; inspect mixed-audio child report")
        directory=Path(audio["fixture_directory"])
        source=directory/"source.wav";negative=directory/"negative.wav"
        with wave.open(str(source),"rb") as stream:
            params=stream.getparams();raw=stream.readframes(stream.getnframes())
        with wave.open(str(negative),"rb") as stream:
            require(stream.getparams()==params,"Independent channel geometry")
            other=stream.readframes(stream.getnframes())
        require(params.nchannels==1 and params.sampwidth==2,"Expected mono PCM16")
        import numpy as np
        x=np.frombuffer(raw,dtype="<i2");y=np.frombuffer(other,dtype="<i2")
        target=base/"independent-reversed-stereo.wav"
        with wave.open(str(target),"wb") as stream:
            stream.setnchannels(2);stream.setsampwidth(2);stream.setframerate(params.framerate)
            stream.writeframes(np.column_stack([y,x[::-1]]).astype("<i2").tobytes())
        a0=observe_channel(cli,ws,vw,source,1)
        wrong=compare_channels(a0,observe_channel(cli,ws,vw,target,1))
        right=compare_channels(a0,observe_channel(cli,ws,vw,target,2))
        require(not wrong["forward"]["verified"] and not wrong["reverse"]["verified"] and
            right["reverse"]["verified"] and not right["orientation_ambiguous"] and
            right["reverse"]["target_interval_coverage"]>=.85,"Independent channel and reverse oracle")
        return {"unrelated_channel":wrong,"correct_reversed_channel":right}
    check("advanced_native_audio",channel_reverse)
    def archive():
        result,job=workflow("cross-local","verify_p1_workflows.py",expected="fixture_passed")
        require(result.get("copy_and_restore",{}).get("passed") is True,"Archive and restoration evidence missing")
        return {"copy":result["copy_and_restore"],"resources":job,"scope":"same_volume_fixture"}
    check("04_archive_recovery",archive)
    def faults():
        sources=[("image",b"BM"+b"\0"*100,"bmp","image-quality-appcontainer",image_common),
            ("video",b"\0\0\0\x18ftypisom"+b"\0"*100,"mp4","video-paged-summary-appcontainer",worker_common),
            ("audio",b"RIFF\0\0\0\0WAVE"+b"\0"*100,"wav","audio-fingerprint-appcontainer",worker_common)]
        result={}
        for name,data,ext,mode,common in sources:
            path=base/("corrupt."+ext);path.write_bytes(data);before=digest(path)
            result[name]=command("fault-"+name,[cli,mode,*common,path],180,False)
            require(digest(path)==before,"Corrupt media mutated")
        result["native_faults"]=command("native-faults",["ctest","--test-dir",a.build,"-C","Release","--output-on-failure",
            "--no-tests=error","-R","^(transaction|transfer|recovery_catalog|database_crash|allocation_fault|decoder_isolation|sqlite_allocation)$"],900)
        return result
    check("05_fault_injection",faults)
    def soak():
        # Short system repetition: complete video, visual quality and audio
        # workflows, not a substitute for a 72-hour persistent soak.
        begin=time.monotonic();cycles=0;measurements=[]
        required=max(0,a.soak_hours*3600)
        while cycles<2 or time.monotonic()-begin<required:
            used=sum(x.stat().st_size for x in base.rglob("*") if x.is_file())
            require(used<a.scratch_limit_gib*1024**3 and shutil.disk_usage(base).free>=2*1024**3,
                "Soak scratch quota or free space gate")
            for name,script in (("video","verify_complex_video_gaps.py"),("quality","verify_perceptual_quality_gaps.py"),
                    ("audio","verify_audio_intelligence_gaps.py")):
                _,job=workflow(f"soak-{cycles}-{name}",script)
                measurements.append(job)
            cycles+=1
        elapsed=time.monotonic()-begin
        evidence={"cycles":cycles,"elapsed_seconds":elapsed,"measurements":measurements,
            "scope":"repeated_complete_process_tree_workflows_not_resident_desktop"}
        if a.soak_hours>=72:
            report["real_gates"]["72h_soak"]={"status":"passed" if elapsed>=72*3600 else "failed",
                "passed":elapsed>=72*3600,"evidence":{"cycles":cycles,"elapsed_seconds":elapsed,"scope":evidence["scope"]}}
        return evidence
    check("06_system_repeated_soak",soak)
    def packaging():
        staged=base/"portable-stage";staged.mkdir()
        for name in REQUIRED:shutil.copyfile(exe/name,staged/name)
        for name in REQUIRED_LICENSES:
            target=staged/name;target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(a.build/name,target)
        for dll in exe.glob("*.dll"):shutil.copyfile(dll,staged/dll.name)
        root=base/"portable-install";records=[]
        for version in ("qualification-a","qualification-b"):
            m=base/(version+".json")
            m.write_text(json.dumps({"schema":1,"version":version,"files":[{"path":x.relative_to(staged).as_posix(),"bytes":x.stat().st_size,
                "sha256":digest(x)} for x in sorted(staged.rglob("*")) if x.is_file()]}),encoding="utf-8")
            records.append((version,digest(m)));install(root,staged,m,records[-1][1])
        activate(root,*records[0])
        installed=root/"versions"/records[0][0]/"media_cli.exe"
        smoke=command("installed-native-smoke",[installed,"workspace-init",base/"installed-workspace"],120)
        require(json.loads((root/"active.json").read_text())["version"]==records[0][0],"Rollback pointer mismatch")
        return {"versions":records,"rollback":True,"native_smoke":smoke,
            "scope":"portable_runtime_digest_bound_not_signed_desktop_installer"}
    check("07_install_upgrade_rollback",packaging)
    if a.second_volume:
        def physical():
            second=a.second_volume.resolve(strict=True)
            require(second.is_dir() and not second.is_relative_to(base),"Invalid second volume")
            l,_=jsoncmd("storage-left",[cli,"storage-probe",base]);r,_=jsoncmd("storage-right",[cli,"storage-probe",second])
            left={d["disk_number"] for d in l["disks"]};right={d["disk_number"] for d in r["disks"]}
            require(l["topology_complete"] and r["topology_complete"] and left and right and not left&right and l["volume"]!=r["volume"],
                "Independent physical disks not verified")
            data,job=workflow("physical-cross","verify_p1_workflows.py",["--second-volume",second],expected="fixture_passed")
            require(data["cross_volume"]["passed"] and data["cross_volume"]["different_volumes"] and
                data["cross_volume_faults"]["passed"] and data["cross_volume_faults"]["process_death_checkpoints"]==4,
                "Physical cross-disk recovery oracle")
            return {"left":l,"right":r,"cross_volume":data["cross_volume"],"faults":data["cross_volume_faults"],"resources":job}
        check("physical_cross_disk",physical,True)
    if a.real_large_manifest:
        def real_large():
            rows=json.loads(a.real_large_manifest.read_text(encoding="utf-8"))
            require(isinstance(rows,list) and len(rows)>=2,"Two independently annotated large videos required")
            results=[]
            for i,row in enumerate(rows):
                path=Path(row["path"]).resolve(strict=True)
                require(path.stat().st_size>=16*1024**3 and digest(path)==row["sha256"],"Real large video identity")
                result,job=jsoncmd(f"real-large-{i}",[cli,"video-paged-summary-appcontainer",*worker_common,path,"600000"],720)
                require(result["samples"]==row["expected_samples"] and digest(path)==row["sha256"],"Real large video timeline")
                results.append({"path":str(path),"result":result,"resources":job})
            return results
        check("large_media",real_large,True)
    if a.scale_dataset:
        check("mixed_scale",lambda:workflow("real-mixed-scale","verify_p0_workflows.py",
            ["--skip-baseline","--scale-dataset",a.scale_dataset,"--scale-min-files",100000],172800,"fixture_passed")[0]["production_scale"],True)
        if not report["real_gates"]["mixed_scale"].get("evidence",{}).get("passed"):
            report["real_gates"]["mixed_scale"]["passed"]=False;report["real_gates"]["mixed_scale"]["status"]="failed"
    if all(package):
        def signed_desktop():
            import re
            thumb=a.package_signer_thumbprint.upper()
            require(re.fullmatch("[0-9A-F]{40}",thumb),"Invalid trusted signer thumbprint")
            stage=a.package_stage.resolve(strict=True)
            from infrastructure.system_services.release_package import load_manifest,verify_tree
            manifest=a.package_manifest.resolve(strict=True)
            m=load_manifest(manifest,a.package_manifest_sha256)
            verify_tree(stage,m)
            require((stage/"media_desktop.exe").is_file(),"Desktop executable missing")
            signatures={}
            for name in sorted(REQUIRED|DESKTOP_REQUIRED):
                env=os.environ.copy();env["MEDIA_SIGNATURE_PATH"]=str(stage/name)
                script="$s=Get-AuthenticodeSignature -LiteralPath $env:MEDIA_SIGNATURE_PATH; if($s.Status -ne 'Valid' -or $null -eq $s.SignerCertificate){exit 1}; $s.SignerCertificate.Thumbprint"
                proc=subprocess.run(["powershell.exe","-NoProfile","-NonInteractive","-Command",script],
                    env=env,capture_output=True,timeout=120,text=True)
                require(proc.returncode==0 and proc.stdout.strip().upper()==thumb,"Invalid runtime signer: "+name)
                signatures[name]=thumb
            root=base/"signed-install"
            install(root,stage,manifest,a.package_manifest_sha256)
            desktop=root/"versions"/m["version"]/"media_desktop.exe"
            helper="import os,sys,subprocess; os.environ['QT_QPA_PLATFORM']='offscreen'; sys.exit(subprocess.call(sys.argv[1:]))"
            jobs=[command("signed-desktop-"+mode,[sys.executable,"-I","-c",helper,desktop,"--"+mode],120)
                for mode in ("smoke","self-test")]
            return {"scope":"signed_portable_desktop_not_msi_or_live_user_migration","version":m["version"],
                "signatures":signatures,"resources":jobs}
        check("signed_desktop_release",signed_desktop,True)
    report["seven_gap_passed"]=sum(k[:2].isdigit() for k in report["cases"])==7 and all(v["passed"] for k,v in report["cases"].items() if k[:2].isdigit())
    report["passed"]=report["seven_gap_passed"] and all(v["passed"] for v in report["cases"].values()) and not any(v.get("status")=="failed" for v in report["real_gates"].values())
    save();print(json.dumps({"passed":report["passed"],"seven_gap_passed":report["seven_gap_passed"],
        "release_passed":False,"report":str(a.output)}))
    if not report["passed"]:raise SystemExit(1)
if __name__=="__main__":main()
