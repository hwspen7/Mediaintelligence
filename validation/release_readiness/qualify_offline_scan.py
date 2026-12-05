"""Run the four actual Scan engines from an isolated/relocated Windows payload.

Can also run inside Windows Sandbox with networking disabled. An ordinary
development host run is not evidence that Windows is clean or network-isolated.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import struct
import subprocess
import sys


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream,"sha256").hexdigest()


def run(program,args,cwd,timeout=600):
    env=dict(os.environ)
    for key in ("PYTHONHOME","PYTHONPATH","CONDA_PREFIX","VIRTUAL_ENV","QT_PLUGIN_PATH","QT_QPA_PLATFORM_PLUGIN_PATH"):
        env.pop(key,None)
    root=os.environ.get("SystemRoot",r"C:\Windows")
    env["PATH"]=os.pathsep.join((str(cwd),str(Path(root)/"System32"),root))
    env["HF_HUB_OFFLINE"]="1";env["TRANSFORMERS_OFFLINE"]="1";env["PYTHONNOUSERSITE"]="1"
    env["QT_QPA_PLATFORM"]="offscreen"
    result=subprocess.run([str(program),*map(str,args)],cwd=cwd,env=env,capture_output=True,timeout=timeout)
    require(result.returncode==0,str(program)+": "+result.stderr.decode(errors="replace")[-4000:])
    return result.stdout


def fixture(path):
    width=height=128
    pixels=bytearray()
    for y in range(height):
        for x in range(width):
            pixels.extend(((x*2)%256,(y*2)%256,((x+y)*3)%256))
    header=struct.pack("<2sIHHI",b"BM",54+len(pixels),0,0,54)
    header+=struct.pack("<IiiHHIIiiII",40,width,height,1,24,0,len(pixels),2835,2835,0,0)
    path.write_bytes(header+pixels)


def qualify(payload,scratch):
    require(os.name=="nt" and not scratch.exists(),"New Windows qualification scratch required")
    payload=payload.resolve(strict=True);scratch.mkdir()
    library=scratch/"library";library.mkdir()
    workspace=scratch/"workspace"
    fixture(library/"a.bmp");shutil.copy2(library/"a.bmp",library/"b.bmp")
    before={p.name:digest(p) for p in library.iterdir()}
    cli=payload/"media_cli.exe";python=payload/"runtime/python/python.exe"
    require(Path(sys.executable).resolve()==python.resolve(),"Use the packaged interpreter")
    run(payload/"media_desktop.exe",["--smoke"],payload,120)
    run(cli,["workspace-init",workspace],payload)
    run(cli,["workspace-settings",workspace],payload)
    inventory=run(cli,["review-inventory-jsonl",library],payload)
    rows=[json.loads(line) for line in inventory.splitlines()]
    require(len(rows)==3 and rows[-1]["complete"] is True and rows[-1]["files"]==2
            and {r["path"]:r["sha256"] for r in rows[:-1]}==before,"Media Inventory coverage")
    exact=run(cli,["duplicates-external",workspace,library],payload).decode()
    require("Verified groups: 1" in exact and "Members: 2" in exact,"Exact Duplicates evidence")
    similarity=payload/"models/similarity"
    model=json.loads((similarity/"manifest.json").read_text())
    output=scratch/"similar.sqlite"
    result=json.loads(run(python,["-B",payload/"intelligence/library_intelligence/scale_library_review.py",
        "--cli",cli,"--review",payload/"media_library_review.exe","--image-worker",payload/"media_bmp_worker.exe",
        "--video-worker",payload/"media_video_worker.exe","--workspace",workspace,"--library",library,
        "--model",similarity/model["model"],"--model-sha256",model["sha256"],"--dimensions",model["dimensions"],
        "--output",output],payload,600))
    require(result["complete"] is True and result["review_only"] is True and result["mutation_authorized"] is False,
            "Similar Media completion")
    with sqlite3.connect(output) as db:
        require(db.execute("SELECT count(*) FROM file").fetchone()[0]==2
                and db.execute("SELECT count(*) FROM edge WHERE kind='exact'").fetchone()[0]>=1,
                "Similar Media match coverage")
    semantic=payload/"models/semantic"
    receipt=(semantic/"manifest.sha256").read_text().strip()
    output=workspace/"semantic.sqlite"
    result=json.loads(run(python,["-B",payload/"intelligence/library_intelligence/semantic_classification.py",
        "scan","--library",library,"--workspace",workspace,"--manifest",semantic/"clip-vit-base-patch32/manifest.json",
        "--manifest-sha256",receipt,"--device","cpu","--cli",cli,"--image-worker",payload/"media_bmp_worker.exe",
        "--video-worker",payload/"media_video_worker.exe","--output",output],payload,600))
    require(result["complete"] is True and result["files"]==2 and not result["counts"].get("Failed")
            and not result["counts"].get("Unsupported"),"Semantic Classification real inference")
    with sqlite3.connect(output) as db:
        require(db.execute("SELECT count(*) FROM classification WHERE score IS NOT NULL").fetchone()[0]==2,
                "Semantic classification coverage")
    # Exercise the same native desktop executable and bundled Python used by the
    # Image workspace. Failure blocks the distribution, not just a UI smoke test.
    image=library/"a.bmp"
    for mode in ("image","precision","color"):
        report=json.loads(run(payload/"media_desktop.exe",["--library-analysis",image,mode,payload],payload,180))
        require(report.get("complete") is True and report.get("review_only") is True and
                report.get("mutation_authorized") is False and report.get("source_sha256")==before["a.bmp"] and
                report.get("width")==128 and report.get("height")==128,"Native Image evidence: "+mode)
        if mode=="precision":
            native=report.get("native_precision",{})
            require(native.get("complete") is True and native.get("pages"),"Native precision evidence unavailable")
        if mode=="color":
            require(report.get("visual_projection_complete") is True and report.get("sample_domain"),"Color evidence unavailable")
    maps=scratch/"image-evidence"
    receipt=json.loads(run(python,["-B",payload/"intelligence/image_forensics/image_evidence_maps.py",
        "--source",image,"--output",maps,"--desktop-native","--native-cli",cli,
        "--native-worker",payload/"media_bmp_worker.exe","--native-workspace",workspace],payload,300))
    report=json.loads((maps/"evidence.json").read_text(encoding="utf-8"))
    require(receipt["complete"] is True and receipt["source_sha256"]==before["a.bmp"] and
            report["complete"] is True and report["decode_policy"]=="native_appcontainer_rgb8" and
            report["source_sha256"]==before["a.bmp"] and report["quality"],"Image spatial evidence unavailable")
    for item in report["quality"].values():
        require(digest(maps/item["overlay"])==item["overlay_sha256"],"Heatmap overlay identity")
    require({p.name:digest(p) for p in library.iterdir()}==before,"Original media changed")
    return {"passed":True,"desktop_smoke":True,"exact_duplicates":True,"similar_media":True,
            "media_inventory":True,"semantic_classification":True,"image_quality":True,"image_precision":True,"image_color":True,"image_heatmaps":True,"source_preserved":True,
            "classification_accuracy_qualified":False,"environment_isolation_independently_verified":False}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--payload",type=Path,required=True);p.add_argument("--scratch",type=Path,required=True)
    p.add_argument("--report",type=Path)
    args=p.parse_args()
    result=qualify(args.payload,args.scratch.absolute())
    if args.report:
        with args.report.open("x",encoding="utf-8") as out:json.dump(result,out,indent=2)
    print(json.dumps(result))


if __name__=="__main__":
    main()
