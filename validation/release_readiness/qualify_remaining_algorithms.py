"""Single Windows regression entry point for the remaining algorithm gates.

Fixtures, real publisher weight inference, and independently labeled corpus
metrics have separate statuses. Missing labels never become a release pass.
"""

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
import urllib.request

from torchvision import models
from validation.library_integrity.verify_library_review import digest, require


PUBLISHER_MODELS = {
    "squeezenet1_1": (models.SqueezeNet1_1_Weights.IMAGENET1K_V1,
                     "https://download.pytorch.org/models/squeezenet1_1-b8a52dc0.pth", "b8a52dc0", 512),
    "convnext_tiny": (models.ConvNeXt_Tiny_Weights.IMAGENET1K_V1,
                     "https://download.pytorch.org/models/convnext_tiny-983f1562.pth", "983f1562", 768),
}


def checkpoint(name, destination):
    weight, url, prefix, _ = PUBLISHER_MODELS[name]
    require(weight.url == url, "Pinned TorchVision release URL changed")
    # TorchVision publisher embeds an eight-hex SHA-256 prefix in the URL.
    # Record full digest of the fetched object; never imply an independent
    # publisher full SHA-256 or a signed release was checked.
    with urllib.request.urlopen(url, timeout=90) as response:
        require(response.geturl() == url, "Unexpected publisher redirect")
        data = response.read(128*1024*1024+1)
    sha = hashlib.sha256(data).hexdigest()
    require(0 < len(data) <= 128*1024*1024 and sha.startswith(prefix), "Publisher weight hash prefix mismatch")
    with destination.open("xb") as stream:
        stream.write(data)
    return {"url":url,"bytes":len(data),"sha256":sha,"publisher_sha256_prefix":prefix,
            "verification":"official HTTPS URL + publisher hash prefix; full digest recorded"}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("build","repo","scratch","ffmpeg","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--dataset",type=Path)
    p.add_argument("--pairs",type=Path)
    p.add_argument("--provenance")
    p.add_argument("--require-corpus",action="store_true")
    a=p.parse_args()
    a.output=a.output.resolve()
    if os.name!="nt":
        p.error("Native Windows qualification required")
    if any((a.dataset,a.pairs,a.provenance)) and not all((a.dataset,a.pairs,a.provenance)):
        p.error("All independent corpus options are required together")
    if a.require_corpus and not a.dataset:
        p.error("--require-corpus requires a labeled dataset")
    require(not a.output.exists(),"Refusing to overwrite qualification evidence")
    for field in ("build","repo","scratch","ffmpeg"):
        setattr(a,field,getattr(a,field).resolve(strict=True))
    if a.dataset:
        a.dataset=a.dataset.resolve(strict=True)
        a.pairs=a.pairs.resolve(strict=True)
        require(not a.scratch.is_relative_to(a.dataset) and not a.output.resolve().is_relative_to(a.dataset),
                "Qualification output must remain outside corpus")
    exe=a.build/"Release"
    cli=exe/"media_cli.exe"
    review=exe/"media_library_review.exe"
    image=exe/"media_bmp_worker.exe"
    video=exe/"media_video_worker.exe"
    probe=exe/"media_onnx_probe.exe"
    report={"fixture_passed":False,"release_passed":False,"checks":[],
            "corpus":{"status":"not_run"},"models":{}}
    report["commit"]=subprocess.check_output(["git","rev-parse","HEAD"],cwd=a.repo,text=True).strip()
    require(not subprocess.check_output(["git","status","--porcelain","--untracked-files=no"],cwd=a.repo,text=True).strip(),
            "Tracked source changes exist")
    artifacts=[(x,digest(x)) for x in (cli,review,image,video,probe,a.ffmpeg)]
    report["artifacts"]={x.name:sha for x,sha in artifacts}
    evidence=a.output.with_suffix(".evidence")
    evidence.mkdir()
    def save():
        temp=a.output.with_suffix(".tmp")
        temp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        os.replace(temp,a.output)
    def step(name,command,timeout=1800):
        start=time.monotonic()
        item={"name":name,"status":"running"}
        report["checks"].append(item);save()
        log=evidence/(name+".log")
        print("Running",name,flush=True)
        try:
            with log.open("xb") as stream:
                r=subprocess.run([str(x) for x in command],cwd=a.repo,stdout=stream,stderr=subprocess.STDOUT,timeout=timeout)
            require(r.returncode==0,f"{name} failed; inspect {log}")
            item["status"]="passed"
            return log
        except BaseException:
            item["status"]="failed";raise
        finally:
            item["seconds"]=time.monotonic()-start;save()
    def read(path):
        return json.loads(path.read_text(encoding="utf-8"))
    common=[sys.executable,a.repo/"validation/library_integrity/verify_library_review.py","--cli",cli,"--review",review,
            "--image-worker",image,"--video-worker",video,"--ffmpeg",a.ffmpeg,
            "--repo",a.repo,"--scratch",a.scratch]
    try:
        step("ctest",["ctest","--test-dir",a.build,"-C","Release","--output-on-failure"],3600)
        library_json=evidence/"library.json"
        step("library-fixtures",[*common,"--output",library_json])
        require(read(library_json)["fixture_passed"],"Library fixture gate failed")
        for mode in ("restricted","appcontainer"):
            out=evidence/("advanced-"+mode+".json")
            step("advanced-"+mode,[sys.executable,a.repo/"validation/video_precision/verify_advanced_media.py","--cli",cli,"--worker",video,
                "--ffmpeg",a.ffmpeg,"--scratch",a.scratch,"--output",out,"--isolation",mode,"--require-codecs"])
            r=read(out)
            require(r["passed"] and r["all_codecs_passed"],"Advanced codec gate failed")
        with tempfile.TemporaryDirectory(prefix="long-video-",dir=a.scratch) as temp:
            root=Path(temp)
            source=root/"long.mp4"
            step("encode-long-fixture",[a.ffmpeg,"-hide_banner","-loglevel","error","-nostdin","-n",
                 "-f","lavfi","-i","testsrc2=size=64x48:rate=1:duration=2052",
                 "-an","-c:v","libx264","-preset","ultrafast","-g","30","-pix_fmt","yuv420p",source])
            source_hash=digest(source)
            report["long_video"]={}
            for mode,suffix in (("restricted",""),("appcontainer","-appcontainer")):
                ws=root/("ws-"+mode)
                step("workspace-"+mode,[cli,"workspace-init",ws])
                common_video=[ws,video,video.stat().st_size,digest(video),source]
                log=step("paged-"+mode,[cli,"video-paged-summary"+suffix,*common_video],600)
                data=read(log)
                require(data=={"samples":2052,"first_ms":0,"last_ms":2051000,"pages":[0,2048000]},
                        "Long native video paging oracle failed")
                report["long_video"][mode]=data
                log=step("long-review-"+mode,[cli,"video-review"+suffix,*common_video,source],600)
                data=read(log)
                require(data["left_samples"]==2052 and data["right_samples"]==2052 and
                        len(data["segments"])==1 and data["segments"][0]["matched"]==2052 and
                        data["left_coverage"]==1 and data["right_coverage"]==1,"Long native alignment oracle failed")
                report["long_video"][mode]["self_review"]=data
            require(digest(source)==source_hash,"Long source changed")
        for name,(_,_,_,dim) in PUBLISHER_MODELS.items():
            path=evidence/(name+".pth")
            provenance=checkpoint(name,path)
            model=evidence/(name+".onnx")
            model_report=evidence/(name+".json")
            step("model-"+name,[sys.executable,a.repo/"infrastructure/dependencies/export_extra_embedding.py","--architecture",name,
                "--checkpoint",path,"--sha256",provenance["sha256"],"--repo",a.repo,"--probe",probe,
                "--output",model,"--report",model_report])
            qualified=read(model_report)
            require(qualified["passed"] and qualified["dimensions"]==dim,"Alternative model parity failed")
            report["models"][name]={"provenance":provenance,"parity":qualified}
            save()
        require(all(digest(path)==sha for path,sha in artifacts),"Executable artifact changed")
        report["fixture_passed"]=True
        if a.dataset:
            corpus_json=evidence/"corpus.json"
            extra=evidence/"convnext_tiny.onnx"
            # Baseline plus dual MobileNet and alternative secondary.
            report["corpus"]={"status":"running"}
            save()
            try:
                step("independent-corpus",[*common,"--output",corpus_json,"--dataset",a.dataset,"--pairs",a.pairs,
                    "--provenance",a.provenance,"--ablation","--extra-model",extra,"--extra-sha256",digest(extra),
                    "--extra-dimensions","768"],21600)
            except BaseException:
                report["corpus"]=read(corpus_json)["corpus"] if corpus_json.exists() else {"status":"failed"}
                raise
            report["corpus"]=read(corpus_json)["corpus"]
            report["ablation"]=read(corpus_json)["ablation"]
            require(report["corpus"]["passed"],"Independent corpus gate failed")
        report["release_passed"]=bool(report["fixture_passed"] and report["corpus"].get("passed") is True)
    finally:
        save()
        print(json.dumps({"fixture_passed":report["fixture_passed"],"release_passed":report["release_passed"],
                          "corpus":report["corpus"],"report":str(a.output)}),flush=True)


if __name__=="__main__":
    main()
