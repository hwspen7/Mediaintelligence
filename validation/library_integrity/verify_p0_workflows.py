"""Native mixed-library and explicitly approved archive validation.

Only generated disposable fixtures may be mutated. Optional independently
labeled corpus is always read-only and has a separate acceptance outcome.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
import traceback

import torch
from validation.model_inference.verify_cpu_inference import load_model
from validation.model_inference.verify_native_onnx import Pooled
from validation.library_integrity.verify_library_review import fixture_library
from intelligence.library_intelligence.scale_library_review import digest, require, run, FULL
from validation.system_reliability.qualification_cleanup import cleanup_fixture

def invoke(exe,args,expected=True):
    result=subprocess.run([str(exe),*map(str,args)],capture_output=True,timeout=180)
    require((result.returncode==0)==expected,
            f"Unexpected native result: {result.stderr.decode('utf-8',errors='replace')[-4000:]}")
    return json.loads(result.stdout) if expected and result.stdout.strip().startswith(b"{") else None

def archive_gate(archive,cli,base):
    ws=base/"archive-workspace"
    target=base/"quarantine"
    run(cli,["workspace-init",ws])
    invoke(archive,["init",target])
    source=base/"archive-source.jpg"
    keeper=base/"archive-keeper.jpg"
    source.write_bytes(b"verified duplicate fixture")
    shutil.copyfile(source,keeper)
    sha=digest(source)
    rid="a"*32
    args=[ws,source,keeper,target,rid,"exact"]
    preview=invoke(archive,["preview",*args])
    require(preview["exact"] and preview["source_sha256"]==sha and not preview["mutation_authorized"],
            "Read-only archive preview")
    invoke(archive,["apply",*args,"f"*64,0,"0"*64],False)
    require(source.is_file() and keeper.is_file() and not list(target.iterdir()),"Invalid approval mutated files")
    # Stale keeper contents must fail even with the earlier approval.
    keeper.write_bytes(b"different")
    invoke(archive,["apply",*args,preview["approval_sha256"],0,"0"*64],False)
    require(source.is_file() and not list(target.iterdir()),"Stale review mutated files")
    shutil.copyfile(source,keeper)
    preview=invoke(archive,["preview",*args])
    result=invoke(archive,["apply",*args,preview["approval_sha256"],0,"0"*64])
    relocated=target/(rid+".jpg")
    require(result["enrolled"] and result["anchor_count"]==1 and not source.exists() and
            digest(relocated)==sha and digest(keeper)==sha,"Archive publication or evidence failed")
    invoke(archive,["apply",*args,preview["approval_sha256"],0,"0"*64],False)
    undo_id="b"*32
    undo=invoke(archive,["undo-preview",ws,rid,undo_id])
    invoke(archive,["undo",ws,rid,undo_id,"f"*64,1,result["anchor_tip"]],False)
    require(not source.exists() and relocated.exists(),"Invalid undo mutated files")
    undone=invoke(archive,["undo",ws,rid,undo_id,undo["journal_sha256"],1,result["anchor_tip"]])
    require(undone["enrolled"] and undone["anchor_count"]==2 and not relocated.exists() and
            digest(source)==sha and digest(keeper)==sha,"Undo or history failed")
    invoke(archive,["undo",ws,rid,undo_id,undo["journal_sha256"],1,result["anchor_tip"]],False)
    return {"passed":True,"operations":2,"stale_and_replay_rejected":True,"source_restored":True}

def native_fixture(a,base,model,cli,review,iw,vw,archive):
    fixtures=base/"fixtures"
    fixture_library(fixtures,a.repo,a.ffmpeg)
    library=base/"mixed"
    library.mkdir()
    # Order deliberately separates duplicates in different catalog blocks.
    selected={"a-original.bmp":"photo0.bmp","b-negative.bmp":"photo1.bmp",
              "c-video.mp4":"video.mp4","d-negative.mp4":"negative.mp4",
              "e-copy.png":"photo0.png","f-exact.png":"photo0-copy.png",
              "g-remux.mkv":"video.mkv","h-short.mp4":"short.mp4"}
    for dest,src in selected.items():
        shutil.copyfile(datasets/src,library/dest)
    before={x.name:digest(x) for x in library.iterdir()}
    results={}
    for mode in ("reference","sparse"):
        print("Running mixed-library mode:",mode,flush=True)
        ws=base/(mode+"-workspace")
        run(cli,["workspace-init",ws])
        out=base/(mode+".sqlite")
        command=[sys.executable,a.repo/"intelligence/library_intelligence/scale_library_review.py","--cli",cli,"--review",review,
                 "--image-worker",iw,"--video-worker",vw,"--workspace",ws,"--library",library,
                 "--model",model,"--model-sha256",digest(model),"--output",out,"--block",2,"--mode",mode]
        data=json.loads(run(command[0],command[1:],3600))
        require(data["complete"] and data["files"]==len(selected),"Mixed library incomplete")
        (base/(mode+"-summary.json")).write_text(json.dumps(data,indent=2,allow_nan=False),encoding="utf-8")
        print("Checking mixed-library evidence:",out,flush=True)
        with closing(sqlite3.connect(out.as_uri()+"?mode=ro",uri=True)) as db:
            edges={(x,y):kind for x,y,kind in db.execute(
                "SELECT f.path,g.path,e.kind FROM edge e JOIN file f ON e.a=f.id JOIN file g ON e.b=g.id")}
            def kind(x,y):
                return edges.get((x,y),edges.get((y,x)))
            require(kind("e-copy.png","f-exact.png")=="exact",f"Cross-block exact duplicate: observed {kind('e-copy.png','f-exact.png')!r}")
            require(kind("a-original.bmp","e-copy.png")=="image_full_candidate",f"Cross-block image copy: observed {kind('a-original.bmp','e-copy.png')!r}")
            require(kind("c-video.mp4","g-remux.mkv")=="video_full_candidate",f"Cross-block video copy: observed {kind('c-video.mp4','g-remux.mkv')!r}")
            require(kind("c-video.mp4","h-short.mp4") not in FULL,"Partial video promoted to full duplicate")
            require(all(k not in FULL and k!="exact" for pair,k in edges.items()
                        if "b-negative.bmp" in pair or "d-negative.mp4" in pair),"Unrelated media grouped")
            if mode=="sparse":
                require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]>0,"Sparse candidates missing")
            for category,rep in db.execute("SELECT DISTINCT category,representative FROM grouped"):
                members=[x[0] for x in db.execute("SELECT member FROM grouped WHERE category=? AND representative=?",(category,rep))]
                for i,x in enumerate(members):
                    for y in members[i+1:]:
                        kind_row=db.execute("SELECT kind FROM edge WHERE a=? AND b=?",(min(x,y),max(x,y))).fetchone()
                        require(kind_row and (kind_row[0]=="exact" if category=="exact" else kind_row[0] in FULL),"Transitive false merge")
        results[mode]=data
    require(before=={x.name:digest(x) for x in library.iterdir()},"Mixed fixture source changed")
    target=base/"planned-quarantine"
    invoke(archive,["init",target])
    proposal=base/"proposals.json"
    plan_command=[a.repo/"intelligence/library_intelligence/archive_review_plan.py","--archive",archive]
    plan=json.loads(run(sys.executable,[*plan_command,"preview","--database",base/"sparse.sqlite",
        "--workspace",base/"sparse-workspace","--quarantine",target,"--output",proposal]))
    entries=json.loads(proposal.read_text(encoding="utf-8"))["entries"]
    require(plan["proposals"]==1 and len(entries)==1,"Expected exact archive proposal")
    entry=entries[0]
    applied=json.loads(run(sys.executable,[*plan_command,"apply","--plan",proposal,"--approve-plan-sha256",plan["plan_sha256"],
        "--approve-id",entry["id"],"--anchor-count",0,"--anchor-tip","0"*64,"--progress",base/"progress.jsonl"]))
    source=Path(entry["source"]);keeper=Path(entry["keeper"])
    require(applied["complete"] and applied["operations"]==1 and not source.exists() and keeper.exists(),"Grouped archive plan did not apply")
    undo_id="c"*32
    undo=invoke(archive,["undo-preview",base/"sparse-workspace",entry["id"],undo_id])
    restored=invoke(archive,["undo",base/"sparse-workspace",entry["id"],undo_id,undo["journal_sha256"],
                             applied["anchor_count"],applied["anchor_tip"]])
    require(restored["enrolled"] and before=={x.name:digest(x) for x in library.iterdir()},"Grouped archive undo failed")
    results["group_archive"]={"passed":True,"source_restored":True}
    return results

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("build","repo","scratch","ffmpeg","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--dataset",type=Path)
    p.add_argument("--pairs",type=Path)
    p.add_argument("--provenance")
    p.add_argument("--scale-dataset",type=Path,help="Separate authorized mixed-media scale library")
    p.add_argument("--scale-min-files",type=int,default=10000)
    p.add_argument("--scale-min-rate",type=float,help="Explicit minimum files per second for the selected hardware")
    p.add_argument("--require-release",action="store_true")
    p.add_argument("--skip-baseline",action="store_true",help="Run P0 fixture only; cannot produce release pass")
    a=p.parse_args()
    if os.name!="nt":p.error("Windows native qualification required")
    for field in ("build","repo","scratch","ffmpeg"):
        setattr(a,field,getattr(a,field).resolve(strict=True))
    a.output=a.output.resolve()
    require(10000<=a.scale_min_files<=1000000,"Invalid production scale gate")
    if a.scale_min_rate is not None:
        require(0<a.scale_min_rate<float("inf"),"Invalid minimum throughput")
    if a.require_release and (not a.dataset or not a.scale_dataset or a.skip_baseline):
        p.error("Release gate requires independent corpus, scale dataset and baseline regression")
    if a.scale_dataset:
        a.scale_dataset=a.scale_dataset.resolve(strict=True)
        require(not a.output.is_relative_to(a.scale_dataset) and not a.scratch.is_relative_to(a.scale_dataset),
                "Scale evidence must remain outside library")
    require(not a.output.exists(),"Evidence already exists")
    require(not any((a.dataset,a.pairs,a.provenance)) or all((a.dataset,a.pairs,a.provenance)),"All corpus arguments required")
    if a.dataset:
        a.dataset=a.dataset.resolve(strict=True)
        a.pairs=a.pairs.resolve(strict=True)
        require(not a.output.is_relative_to(a.dataset) and not a.scratch.is_relative_to(a.dataset),
                "Evidence must remain outside corpus")
    exe=a.build/"Release"
    cli,review,iw,vw,archive=(exe/x for x in ("media_cli.exe","media_library_review.exe","media_bmp_worker.exe",
                                               "media_video_worker.exe","media_archive_review.exe"))
    report={"fixture_passed":False,"p0_release_passed":False,"corpus":{"status":"not_run"},
            "production_scale":{"status":"not_run"},"baseline":{"status":"not_run"}}
    evidence=a.output.with_suffix(".evidence")
    evidence.mkdir()
    try:
        torch.manual_seed(0)
        torch.set_num_threads(1)
        torch.use_deterministic_algorithms(True)
        model,source_digest=load_model(a.repo,"mobilenet_v3_small")
        path=evidence/"primary.onnx"
        torch.onnx.export(Pooled(model).eval(),torch.zeros(1,3,224,224),str(path),dynamo=False,
                          opset_version=17,input_names=["image"],output_names=["embedding"])
        report["model_source_sha256"]=source_digest
        report["model_sha256"]=digest(path)
        # Keep failed fixture evidence intact; never let cleanup mask the
        # actual exception (especially a Windows sharing violation).
        base=Path(tempfile.mkdtemp(prefix="p0-native-",dir=a.scratch))
        report["fixture_directory"]=str(base)
        print("P0 fixture directory:",base,flush=True)
        print("Running archive gate",flush=True)
        report["archive"]=archive_gate(archive,cli,base)
        print("Running mixed-library gate",flush=True)
        report["mixed_library"]=native_fixture(a,base,path,cli,review,iw,vw,archive)
        try:
            cleanup_fixture(base,a.scratch)
            report["fixture_cleanup"]="complete"
        except OSError as cleanup_error:
            report["fixture_cleanup"]="retained"
            report["fixture_cleanup_error"]=str(cleanup_error)
            print("Fixture cleanup failed; evidence retained:",base,file=sys.stderr,flush=True)
            raise
        report["fixture_passed"]=True
        if not a.skip_baseline:
            baseline=evidence/"baseline.json"
            subprocess.run([sys.executable,str(a.repo/"validation/release_readiness/qualify_remaining_algorithms.py"),
                "--build",str(a.build),"--repo",str(a.repo),"--scratch",str(a.scratch),
                "--ffmpeg",str(a.ffmpeg),"--output",str(baseline)],check=True,timeout=21600)
            report["baseline"]=json.loads(baseline.read_text(encoding="utf-8"))
            require(report["baseline"]["fixture_passed"],"Baseline regression gate failed")
        if a.dataset:
            ws=evidence/"corpus-workspace"
            run(cli,["workspace-init",ws])
            database=evidence/"corpus.sqlite"
            command=[sys.executable,a.repo/"intelligence/library_intelligence/scale_library_review.py","--cli",cli,"--review",review,
                     "--image-worker",iw,"--video-worker",vw,"--workspace",ws,"--library",a.dataset,
                     "--model",path,"--model-sha256",digest(path),"--output",database,"--mode","sparse"]
            report["corpus_scale"]=json.loads(run(command[0],command[1:],21600))
            corpus_report=evidence/"corpus-accuracy.json"
            result=subprocess.run([sys.executable,str(a.repo/"validation/library_integrity/verify_p0_corpus.py"),
                "--database",str(database),"--dataset",str(a.dataset),"--pairs",str(a.pairs),
                "--provenance",a.provenance,"--output",str(corpus_report)],timeout=3600)
            report["corpus"]=json.loads(corpus_report.read_text(encoding="utf-8")) if corpus_report.exists() else {"status":"failed"}
            require(result.returncode==0 and report["corpus"].get("passed"),"Independent P0 precision gates failed")
        if a.scale_dataset:
            ws=evidence/"scale-workspace"
            run(cli,["workspace-init",ws])
            database=evidence/"scale.sqlite"
            command=[sys.executable,a.repo/"intelligence/library_intelligence/scale_library_review.py","--cli",cli,"--review",review,
                     "--image-worker",iw,"--video-worker",vw,"--workspace",ws,"--library",a.scale_dataset,
                     "--model",path,"--model-sha256",digest(path),"--output",database,"--mode","sparse"]
            start=time.monotonic()
            summary=json.loads(run(command[0],command[1:],86400))
            elapsed=time.monotonic()-start
            with closing(sqlite3.connect(database.as_uri()+"?mode=ro",uri=True)) as db:
                counts=dict(db.execute("SELECT media,count(*) FROM file GROUP BY media"))
            # Provisional 10k mixed-media acceptance gate, not a million-file
            # or minimum-throughput claim. Actual time is always reported.
            rate=summary["files"]/max(elapsed,1e-6)
            minimum_each=max(1000,a.scale_min_files//10)
            ok=summary["complete"] and summary["files"]>=a.scale_min_files and all(counts.get(k,0)>=minimum_each for k in ("image","video"))
            rate_ok=a.scale_min_rate is None or rate>=a.scale_min_rate
            report["production_scale"]={"passed":ok and rate_ok,"counts":counts,"seconds":elapsed,
                "files_per_second":rate,"minimum_files":a.scale_min_files,"minimum_each_media":minimum_each,
                "throughput_target":a.scale_min_rate,"throughput_status":"not_specified" if a.scale_min_rate is None else "passed" if rate_ok else "failed",
                "database_bytes":database.stat().st_size,"summary":summary}
            ok=ok and rate_ok
            require(ok,"Mixed production scale gate failed")
        report["p0_release_passed"]=bool(report["fixture_passed"] and report["baseline"].get("fixture_passed") is True and
            report["corpus"].get("passed") is True and report["production_scale"].get("passed") is True)
        if a.require_release:require(report["p0_release_passed"],"P0 release gates incomplete")
    except BaseException as error:
        report["failure"]={"type":type(error).__name__,"message":str(error),"traceback":traceback.format_exc()}
        print("P0 qualification failed:",str(error),file=sys.stderr,flush=True)
        raise
    finally:
        with a.output.open("x",encoding="utf-8") as stream:
            json.dump(report,stream,indent=2,allow_nan=False)
        print(json.dumps({"fixture_passed":report["fixture_passed"],"p0_release_passed":report["p0_release_passed"],
                          "corpus":report["corpus"],"report":str(a.output)}))

if __name__=="__main__":
    main()
