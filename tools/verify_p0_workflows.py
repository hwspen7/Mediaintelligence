"""Native mixed-library and explicitly approved archive qualification.

Only generated disposable fixtures may be mutated. Optional independently
labeled corpus is always read-only and has a separate acceptance outcome.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile

import torch
from verify_cpu_inference import load_model
from verify_native_onnx import Pooled
from verify_library_review import fixture_library
from scale_library_review import digest, require, run, FULL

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

def native_fixture(a,base,model,cli,review,iw,vw):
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
        shutil.copyfile(fixtures/src,library/dest)
    before={x.name:digest(x) for x in library.iterdir()}
    results={}
    for mode in ("reference","sparse"):
        ws=base/(mode+"-workspace")
        run(cli,["workspace-init",ws])
        out=base/(mode+".sqlite")
        command=[sys.executable,a.repo/"tools/scale_library_review.py","--cli",cli,"--review",review,
                 "--image-worker",iw,"--video-worker",vw,"--workspace",ws,"--library",library,
                 "--model",model,"--model-sha256",digest(model),"--output",out,"--block",2,"--mode",mode]
        data=json.loads(run(command[0],command[1:],3600))
        require(data["complete"] and data["files"]==len(selected),"Mixed library incomplete")
        with sqlite3.connect(out) as db:
            edges={(x,y):kind for x,y,kind in db.execute(
                "SELECT f.path,g.path,e.kind FROM edge e JOIN file f ON e.a=f.id JOIN file g ON e.b=g.id")}
            def kind(x,y):
                return edges.get((x,y),edges.get((y,x)))
            require(kind("e-copy.png","f-exact.png")=="exact","Cross-block exact duplicate absent")
            require(kind("a-original.bmp","e-copy.png")=="image_full_candidate","Cross-block image copy absent")
            require(kind("c-video.mp4","g-remux.mkv")=="video_full_candidate","Cross-block video copy absent")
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
    return results

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("build","repo","scratch","ffmpeg","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--dataset",type=Path)
    p.add_argument("--pairs",type=Path)
    p.add_argument("--provenance")
    a=p.parse_args()
    if os.name!="nt":p.error("Windows native qualification required")
    for field in ("build","repo","scratch","ffmpeg"):
        setattr(a,field,getattr(a,field).resolve(strict=True))
    a.output=a.output.resolve()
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
            "production_scale":{"status":"not_run"}}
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
        with tempfile.TemporaryDirectory(prefix="p0-native-",dir=a.scratch) as tmp:
            base=Path(tmp)
            report["archive"]=archive_gate(archive,cli,base)
            report["mixed_library"]=native_fixture(a,base,path,cli,review,iw,vw)
        report["fixture_passed"]=True
        if a.dataset:
            ws=evidence/"corpus-workspace"
            run(cli,["workspace-init",ws])
            database=evidence/"corpus.sqlite"
            command=[sys.executable,a.repo/"tools/scale_library_review.py","--cli",cli,"--review",review,
                     "--image-worker",iw,"--video-worker",vw,"--workspace",ws,"--library",a.dataset,
                     "--model",path,"--model-sha256",digest(path),"--output",database,"--mode","sparse"]
            report["corpus_scale"]=json.loads(run(command[0],command[1:],21600))
            corpus_report=evidence/"corpus-accuracy.json"
            result=subprocess.run([sys.executable,str(a.repo/"tools/verify_p0_corpus.py"),
                "--database",str(database),"--dataset",str(a.dataset),"--pairs",str(a.pairs),
                "--provenance",a.provenance,"--output",str(corpus_report)],timeout=3600)
            report["corpus"]=json.loads(corpus_report.read_text(encoding="utf-8")) if corpus_report.exists() else {"status":"failed"}
            require(result.returncode==0 and report["corpus"].get("passed"),"Independent P0 precision gates failed")
    finally:
        with a.output.open("x",encoding="utf-8") as stream:
            json.dump(report,stream,indent=2,allow_nan=False)
        print(json.dumps({"fixture_passed":report["fixture_passed"],"p0_release_passed":report["p0_release_passed"],
                          "corpus":report["corpus"],"report":str(a.output)}))

if __name__=="__main__":
    main()
