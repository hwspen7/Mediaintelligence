"""Run independent release evidence gates without skipping later stages on failure.

All external libraries are read-only. Mutation tests use generated fixtures
under dedicated scratch directories. Missing inputs remain not_run. This
does not certify the unimplemented full playback/UX or arbitrary edit recall.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))
from infrastructure.repository_paths import TOOL_PATHS

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import time

def digest(p):
    with p.open("rb") as stream:return hashlib.file_digest(stream,"sha256").hexdigest()
def require(ok,message):
    if not ok:raise ValueError(message)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("build","repo","scratch","ffmpeg","output"):
        p.add_argument("--"+name,type=Path,required=True)
    for name in ("dataset","pairs","scale-dataset","audio-dataset","audio-pairs","quality-dataset","quality-pairs","edit-dataset","edit-manifest","second-volume"):
        p.add_argument("--"+name,type=Path)
    for name in ("provenance","audio-provenance","quality-provenance","edit-provenance"):
        p.add_argument("--"+name)
    p.add_argument("--production-quality-manifest",type=Path)
    for k in ("complex-audio-dataset","complex-audio-manifest","audio-mos-dataset","audio-mos-labels",
              "real-large-manifest","package-stage","package-manifest"):
        p.add_argument("--"+k,type=Path)
    for k in ("complex-audio-provenance","audio-mos-provenance","audio-mos-rating-protocol",
              "package-manifest-sha256","package-signer-thumbprint"):
        p.add_argument("--"+k)
    p.add_argument("--system-gates",action="store_true")
    p.add_argument("--system-soak-hours",type=float,default=0)
    p.add_argument("--quality-calibration",type=Path)
    p.add_argument("--quality-calibration-sha256")
    p.add_argument("--scale-min-files",type=int,default=100000)
    p.add_argument("--scale-min-rate",type=float)
    p.add_argument("--soak-hours",type=float,default=0)
    a=p.parse_args()
    require(os.name=="nt","Windows native evidence required")
    for name in ("build","repo","scratch","ffmpeg"):
        setattr(a,name,getattr(a,name).resolve(strict=True))
    for trio in ((a.dataset,a.pairs,a.provenance),(a.audio_dataset,a.audio_pairs,a.audio_provenance),
                 (a.quality_dataset,a.quality_pairs,a.quality_provenance),(a.edit_dataset,a.edit_manifest,a.edit_provenance)):
        require(not any(trio) or all(trio),"Each independent dataset requires its labels and provenance")
    for bundle in ((a.complex_audio_dataset,a.complex_audio_manifest,a.complex_audio_provenance),
                   (a.audio_mos_dataset,a.audio_mos_labels,a.audio_mos_provenance,a.audio_mos_rating_protocol),
                   (a.package_stage,a.package_manifest,a.package_manifest_sha256,a.package_signer_thumbprint)):
        require(not any(bundle) or all(bundle),"Each real acceptance stage requires all inputs")
    require(0<=a.system_soak_hours<=168 and math.isfinite(a.system_soak_hours) and
        (a.system_gates or not any((a.system_soak_hours,a.real_large_manifest,a.package_stage))),"Invalid system acceptance options")
    require(bool(a.quality_calibration)==bool(a.quality_calibration_sha256),"Quality calibration needs artifact and digest")
    require(not a.quality_calibration or a.quality_dataset,"Calibration needs independent quality acceptance data")
    require(10000<=a.scale_min_files<=1000000 and 0<=a.soak_hours<=168 and math.isfinite(a.soak_hours),"Invalid gate limits")
    out=a.output.resolve()
    require(not out.exists(),"Evidence already exists")
    for root in (a.dataset,a.audio_dataset,a.quality_dataset,a.edit_dataset,a.scale_dataset,a.complex_audio_dataset,a.audio_mos_dataset):
        if root:
            root=root.resolve(strict=True)
            require(not out.is_relative_to(root) and not a.scratch.is_relative_to(root) and not root.is_relative_to(a.scratch),"Scratch/output overlaps source library")
    evidence=out.with_suffix(".evidence")
    evidence.mkdir()
    exe=a.build/"Release"
    cli,iw,vw=(exe/x for x in ("media_cli.exe","media_bmp_worker.exe","media_video_worker.exe"))
    names=("p0_baseline","p1_native","image_video_accuracy","mixed_scale","audio_accuracy","quality_preferences","complex_edit_accuracy","resident_soak","production_quality","complex_audio_accuracy","audio_subjective_mos","system_safety")
    report={"schema":1,"stages":{n:{"status":"not_run"} for n in names},"release_passed":False,
            "remaining_design_limits":["full isolated continuous playback","complete Qt interaction and recovery UX",
                "arbitrary multi-edit and extreme-rate recall beyond bounded segment model",
                "complete mixed-media long-running soak and independent display HDR calibration"]}
    report["commit"]=subprocess.check_output(["git","-C",str(a.repo),"rev-parse","HEAD"],text=True).strip()
    report["artifacts"]={x.name:digest(x) for x in (cli,iw,vw,exe/"media_library_review.exe",exe/"media_archive_review.exe")}
    def save():
        temp=out.with_suffix(".tmp")
        temp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        os.replace(temp,out)
    def stage(name,cmd,result_file,judge,timeout):
        print("Running",name,flush=True)
        start=time.monotonic()
        try:
            with (evidence/(name+".log")).open("xb") as log:
                result=subprocess.run(list(map(str,cmd)),stdout=log,stderr=subprocess.STDOUT,timeout=timeout)
            data=json.loads(result_file.read_text(encoding="utf-8-sig")) if result_file.is_file() else {}
            passed=result.returncode==0 and bool(judge(data))
            report["stages"][name]={"status":"passed" if passed else "failed","returncode":result.returncode,
                "seconds":time.monotonic()-start,"report":str(result_file),"evidence":data}
        except Exception as error:
            report["stages"][name]={"status":"failed","seconds":time.monotonic()-start,"error":str(error)}
        save()
    common=["--build",a.build,"--repo",a.repo,"--scratch",a.scratch,"--ffmpeg",a.ffmpeg]
    def workflow(name,script,extra,judge,timeout=86400):
        result=evidence/(name+".json")
        stage(name,[sys.executable,a.repo/TOOL_PATHS[script],*common,"--output",result,*extra],result,judge,timeout)
    save()
    workflow("p0_baseline","verify_p0_workflows.py",[],lambda r:r.get("fixture_passed") and r.get("baseline",{}).get("fixture_passed"))
    extra=["--hdr-hd"]
    if a.second_volume:extra+=["--second-volume",a.second_volume]
    workflow("p1_native","verify_p1_workflows.py",extra,
        lambda r:r.get("fixture_passed") and all(r.get("hdr_hd",{}).get(x,{}).get("passed") for x in ("pq","hlg")))
    if a.dataset:
        workflow("image_video_accuracy","verify_p0_workflows.py",
            ["--skip-baseline","--dataset",a.dataset,"--pairs",a.pairs,"--provenance",a.provenance],
            lambda r:r.get("corpus",{}).get("passed"))
    if a.scale_dataset:
        extra=["--skip-baseline","--scale-dataset",a.scale_dataset,"--scale-min-files",a.scale_min_files]
        if a.scale_min_rate is not None:extra+=["--scale-min-rate",a.scale_min_rate]
        workflow("mixed_scale","verify_p0_workflows.py",extra,lambda r:r.get("production_scale",{}).get("passed"),172800)
    def init_workspace(name):
        ws=evidence/name
        subprocess.run([str(cli),"workspace-init",str(ws)],check=True,timeout=120)
        return ws
    if a.audio_dataset:
        try:
            ws=init_workspace("audio-workspace");db=evidence/"audio.sqlite"
            with (evidence/"audio-build.log").open("xb") as log:
                subprocess.run(list(map(str,[sys.executable,a.repo/"intelligence/audio_intelligence/scale_audio_review.py","--cli",cli,"--worker",vw,
                    "--worker-sha256",digest(vw),"--workspace",ws,"--library",a.audio_dataset,"--output",db])),
                    stdout=log,stderr=subprocess.STDOUT,check=True,timeout=86400)
            result=evidence/"audio_accuracy.json"
            stage("audio_accuracy",[sys.executable,a.repo/"validation/audio_precision/verify_audio_corpus.py","--database",db,
                "--dataset",a.audio_dataset,"--pairs",a.audio_pairs,"--provenance",a.audio_provenance,"--output",result],
                result,lambda r:r.get("passed"),3600)
        except Exception as error:
            report["stages"]["audio_accuracy"]={"status":"failed","error":str(error)};save()
    if a.quality_dataset:
        try:
            ws=init_workspace("quality-workspace");result=evidence/"quality_preferences.json"
            stage("quality_preferences",[sys.executable,a.repo/"validation/quality_calibration/verify_quality_corpus.py","--cli",cli,
                "--workspace",ws,"--image-worker",iw,"--video-worker",vw,"--dataset",a.quality_dataset,
                "--pairs",a.quality_pairs,"--provenance",a.quality_provenance,"--output",result]+(["--calibration",a.quality_calibration,"--calibration-sha256",a.quality_calibration_sha256] if a.quality_calibration else []),result,lambda r:r.get("passed") and r.get("calibration_sha256") is not None,86400)
        except Exception as error:
            report["stages"]["quality_preferences"]={"status":"failed","error":str(error)};save()
    if a.edit_dataset:
        try:
            ws=init_workspace("edit-workspace");result=evidence/"complex_edit_accuracy.json"
            stage("complex_edit_accuracy",[sys.executable,a.repo/"validation/video_precision/verify_edit_corpus.py","--cli",cli,
                "--worker",vw,"--workspace",ws,"--dataset",a.edit_dataset,"--manifest",a.edit_manifest,
                "--provenance",a.edit_provenance,"--output",result],result,lambda r:r.get("passed"),172800)
        except Exception as error:
            report["stages"]["complex_edit_accuracy"]={"status":"failed","error":str(error)};save()
    if a.production_quality_manifest:
        scratch=evidence/"production-quality-scratch";scratch.mkdir()
        result=evidence/"production-quality.json"
        stage("production_quality",[sys.executable,a.repo/"validation/quality_calibration/verify_production_quality.py","--repo",a.repo,
            "--build",a.build,"--scratch",scratch,"--ffmpeg",a.ffmpeg,"--manifest",a.production_quality_manifest,
            "--trusted-corpus","--output",result],result,lambda r:r.get("production_quality_passed") is True,604800)
    if a.complex_audio_dataset:
        try:
            ws=init_workspace("complex-audio-workspace");db=evidence/"complex-audio.sqlite"
            with (evidence/"complex-audio-build.log").open("xb") as log:
                subprocess.run(list(map(str,[sys.executable,a.repo/"intelligence/audio_intelligence/scale_audio_review.py","--cli",cli,
                    "--worker",vw,"--worker-sha256",digest(vw),"--workspace",ws,"--library",a.complex_audio_dataset,
                    "--output",db,"--complex-edits"])),stdout=log,stderr=subprocess.STDOUT,check=True,timeout=172800)
            result=evidence/"complex-audio-accuracy.json"
            stage("complex_audio_accuracy",[sys.executable,a.repo/"validation/audio_precision/verify_audio_edit_corpus.py","--database",db,
                "--dataset",a.complex_audio_dataset,"--manifest",a.complex_audio_manifest,"--provenance",a.complex_audio_provenance,
                "--output",result],result,lambda r:r.get("passed") is True,86400)
        except Exception as error:
            report["stages"]["complex_audio_accuracy"]={"status":"failed","error":str(error)};save()
    if a.audio_mos_dataset:
        try:
            ws=init_workspace("audio-mos-workspace");result=evidence/"audio-mos-model.json"
            stage("audio_subjective_mos",[sys.executable,a.repo/"intelligence/audio_intelligence/audio_mos_calibration.py","train",
                "--dataset",a.audio_mos_dataset,"--labels",a.audio_mos_labels,"--cli",cli,"--worker",vw,
                "--workspace",ws,"--provenance",a.audio_mos_provenance,"--rating-protocol",a.audio_mos_rating_protocol,
                "--output",result],result,lambda r:r.get("qualified") is True and
                set(r.get("domains",{}))=={"audio_speech","audio_music","audio_general"},604800)
        except Exception as error:
            report["stages"]["audio_subjective_mos"]={"status":"failed","error":str(error)};save()
    if a.system_gates:
        extra=["--soak-hours",a.system_soak_hours]
        for key in ("second_volume","real_large_manifest","scale_dataset","package_stage","package_manifest",
                    "package_manifest_sha256","package_signer_thumbprint"):
            value=getattr(a,key)
            if value:extra.extend(["--"+key.replace("_","-"),value])
        workflow("system_safety","verify_system_safety.py",extra,lambda r:r.get("passed") is True and
            all(x.get("status")=="passed" for x in r.get("real_gates",{}).values()) and len(r.get("real_gates",{}))==5,604800)
    if a.soak_hours:
        # This existing core resident soak exercises streaming inventory,
        # scheduler, exact grouping and SQLite; not the entire desktop.
        seconds=math.ceil(a.soak_hours*3600)
        logpath=evidence/"resident-soak.jsonl"
        try:
            with logpath.open("xb") as log:
                subprocess.run([str(exe/"media_resident_soak.exe"),"10000",str(seconds),"4"],
                    stdout=log,stderr=subprocess.STDOUT,check=True,timeout=seconds+7200)
            last=None;iterations=0;previous=-1.;peak=0
            with logpath.open(encoding="utf-8-sig") as stream:
                for line in stream:
                    row=json.loads(line)
                    require(last is None,"Extra soak data after completion")
                    if row.get("completed") is True:last=row;continue
                    iterations+=1
                    rss=row["rss_bytes"];elapsed=row["elapsed_seconds"];peak=max(peak,rss)
                    require(row["iteration"]==row["generation"]==iterations and row["files"]==row["members"]==10000 and row["groups"]==5000
                            and 0<rss<=256*1024**2 and 0<=row["queue_input_peak"]<=2*1024**2
                            and 0<=row["queue_result_peak"]<=2*1024**2 and math.isfinite(elapsed) and elapsed>=previous,"Invalid soak oracle")
                    previous=elapsed
            require(last and iterations>=2 and last["iterations"]==iterations and last["actual_seconds"]==previous and previous>=seconds,"Incomplete soak")
            report["stages"]["resident_soak"]={"status":"passed" if a.soak_hours>=72 else "smoke_passed",
                "hours":a.soak_hours,"iterations":iterations,"peak_rss_bytes":peak,"scope":"resident_exact_inventory","log":str(logpath)}
        except Exception as error:
            report["stages"]["resident_soak"]={"status":"failed","error":str(error),"log":str(logpath)}
        save()
    native=report["stages"]["p1_native"].get("evidence",{})
    report["qt"]=native.get("qt",{"status":"not_run"})
    report["cross_volume"]=native.get("cross_volume",{"status":"not_run"})
    report["cross_volume_faults"]=native.get("cross_volume_faults",{"status":"not_run"})
    report["all_configured_gates_passed"]=all(x["status"] in ("passed","not_run","smoke_passed") for x in report["stages"].values())
    report["all_listed_evidence_gates_passed"]=all(x["status"]=="passed" for x in report["stages"].values()) and all(
        report[k].get("passed") is True for k in ("qt","cross_volume","cross_volume_faults"))
    # Outstanding design limitations must not be silently converted to a
    # release pass merely because the configured fixture gates succeed.
    save()
    print(json.dumps({"stages":{k:v["status"] for k,v in report["stages"].items()},"release_passed":False,"report":str(out)}))
    if not report["all_configured_gates_passed"]:raise SystemExit("One or more configured release gates failed")
if __name__=="__main__":
    main()
