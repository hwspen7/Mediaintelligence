"""Independent production evidence for the five perceptual quality gates.

Every input is an explicit path + SHA256, with operator-attested provenance.
Do not use engineering fixtures or synthetic measurements as production data.
This process executes real measurements; it does not trust a PASS checkbox.
No file mutation is authorized. The operator must supply licensed real data,
physical display measurements and an instrumented player's event traces.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from collections import defaultdict
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import time
import traceback
import numpy as np
from intelligence.perceptual_quality.quality_reference_review import compare_media,display_profile,digest,require
from intelligence.perceptual_quality.hdr_display_color import qualify_profile,compare_color
from intelligence.perceptual_quality.quality_playback_trace import analyze
from intelligence.perceptual_quality.quality_mos_calibration import DOMAINS,load_model
from validation.quality_calibration.verify_quality_corpus import evaluate as preference_metrics,grouped_intervals

def checked(item):
    path=Path(item["path"]).resolve(strict=True)
    require(path.is_file() and digest(path)==item["sha256"],"Evidence identity mismatch: "+str(path))
    return path

def read(item):
    path=checked(item);data=json.loads(path.read_text(encoding="utf-8"))
    require(digest(path)==item["sha256"],"Evidence changed")
    return data

def run(args,timeout=86400):
    proc=subprocess.run(list(map(str,args)),capture_output=True,timeout=timeout)
    require(proc.returncode==0,f"Exit {proc.returncode}: {proc.stderr.decode(errors='replace')[-5000:]}\n"+proc.stdout.decode(errors="replace")[-1000:])
    return proc.stdout

def provenance(item):
    require(isinstance(item["provenance"],str) and item["provenance"].strip() and
        item["real_independent_evidence_attested"] is True,"Independent real evidence provenance required")

def media(root,item):
    path=checked(item);require(path.is_relative_to(root),"Source outside licensed corpus");return path

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("repo","build","scratch","ffmpeg","manifest","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--ffprobe",type=Path)
    p.add_argument("--trusted-corpus",action="store_true",required=True)
    a=p.parse_args()
    a.ffprobe=(a.ffprobe or a.ffmpeg.with_name("ffprobe"+a.ffmpeg.suffix)).resolve(strict=True)
    a.ffmpeg=a.ffmpeg.resolve(strict=True);a.repo=a.repo.resolve(strict=True);a.scratch=a.scratch.resolve(strict=True)
    a.output=a.output.resolve();require(not a.output.exists(),"Production report exists")
    manifest_sha=digest(a.manifest);manifest=json.loads(a.manifest.read_text(encoding="utf-8"))
    require(manifest["schema"]==1 and manifest["provenance"].strip(),"Production manifest provenance")
    cli=a.build/"Release/media_cli.exe";iw=a.build/"Release/media_bmp_worker.exe";vw=a.build/"Release/media_video_worker.exe"
    tools=[cli,iw,vw,a.ffmpeg,a.ffprobe];tool_hashes=[digest(x) for x in tools]
    report={"schema":1,"scope":"operator_attested_independent_real_corpus_measurement",
        "manifest_sha256":manifest_sha,"provenance":manifest["provenance"],
        "stages":{k:{"status":"not_supplied"} for k in ("mos","hdr","codecs","playback","joint")},
        "production_quality_passed":False,"release_passed":False,"review_only":True,"mutation_authorized":False}
    model=None;model_path=None;model_sha=None;mos_groups=set();mos_shas=set()
    def save():
        tmp=a.output.with_suffix(".tmp")
        tmp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        os.replace(tmp,a.output)
    def stage(name,fn):
        if not manifest.get(name):save();return
        print("Running:",name,flush=True);start=time.monotonic()
        try:
            cfg=manifest[name];provenance(cfg)
            result=fn(cfg)
            report["stages"][name]={"status":"passed" if result["passed"] else "failed","evidence":result}
        except Exception as exc:
            report["stages"][name]={"status":"failed","error":str(exc),"traceback":traceback.format_exc()}
        report["stages"][name]["seconds"]=time.monotonic()-start;save()
        print(name,report["stages"][name]["status"],flush=True)
    def mos(cfg):
        nonlocal model,model_path,model_sha,mos_groups,mos_shas
        root=Path(cfg["dataset"]).resolve(strict=True);labels=checked(cfg["labels"])
        ws=a.scratch/"mos-workspace";run([cli,"workspace-init",ws])
        measurements=a.scratch/"real-mos-measurements.json";model_path=a.scratch/"real-mos-model.json"
        run([sys.executable,a.repo/"intelligence/perceptual_quality/quality_mos_calibration.py","measure","--dataset",root,
            "--labels",labels,"--workspace",ws,"--cli",cli,"--image-worker",iw,"--video-worker",vw,
            "--provenance",cfg["provenance"],"--rating-protocol",cfg["rating_protocol"],"--output",measurements])
        run([sys.executable,a.repo/"intelligence/perceptual_quality/quality_mos_calibration.py","fit","--measurements",measurements,"--output",model_path])
        model_sha=digest(model_path);model=load_model(model_path,model_sha)
        data=json.loads(measurements.read_text(encoding="utf-8"))
        mos_groups={x["content_id"] for x in data["rows"]};mos_shas={x["sha256"] for x in data["rows"]}
        require(digest(labels)==cfg["labels"]["sha256"],"MOS labels changed")
        return {"passed":set(model["domains"])==set(DOMAINS),"model":str(model_path),"model_sha256":model_sha,
            "measurements_sha256":digest(measurements),"domains":{k:{x:v[x] for x in ("heldout_metrics","content_bootstrap_ci","strata","counts")}
            for k,v in model["domains"].items()}}
    stage("mos",mos)
    def hdr(cfg):
        root=Path(cfg["dataset"]).resolve(strict=True);rows=read(cfg["pairs"])
        require(isinstance(rows,list) and 20<=len(rows)<=10000,"HDR real pair count")
        profiles={}
        for key in ("smpte2084","arib-std-b67"):
            data=read(cfg["profiles"][key]["color"]);neutral=read(cfg["profiles"][key]["luminance"])
            require(data["transfer"]==key and data["display_id"]==neutral["display_id"] and data["instrument"]==neutral["instrument"],
                "HDR measurement context mismatch")
            _,_,metric=qualify_profile(data);luminance=display_profile(neutral)
            profiles[key]=(data,luminance,metric)
        stats=defaultdict(list);seen=set()
        for row in rows:
            ref=media(root,row["reference"]);target=media(root,row["candidate"])
            key=row["transfer"];data,luminance,_=profiles[key]
            require(ref!=target and (ref,target) not in seen and row["content_id"].strip(),"Invalid HDR pair");seen.add((ref,target))
            color=compare_color(a.ffmpeg,a.ffprobe,ref,target,data)
            lum=compare_media(a.ffmpeg,a.ffprobe,ref,target,profile=luminance)
            require(color["complete"] and lum["hdr_luminance_profile_used"] and lum["reference_coverage"]==lum["candidate_coverage"]==1,
                "Incomplete real HDR evaluation")
            stats[key].append({"content_id":row["content_id"],"color":color,"luminance":lum})
        result={key:{"calibration":profiles[key][2],"pairs":len(stats[key]),
            "content_groups":len({x["content_id"] for x in stats[key]}),"results":stats[key]} for key in profiles}
        return {"passed":all(x["pairs"]>=10 and x["content_groups"]>=10 for x in result.values()),"transfers":result,
            "scope":"independently_measured_static_display_color_and_luminance_not_universal_hdr_mos"}
    stage("hdr",hdr)
    def codecs(cfg):
        root=Path(cfg["dataset"]).resolve(strict=True);rows=read(cfg["pairs"])
        require(isinstance(rows,list) and 120<=len(rows)<=20000,"Real codec corpus size")
        buckets=defaultdict(list);seen=set()
        for row in rows:
            files=[media(root,row[k]) for k in ("reference","higher","lower")]
            hashes=[row[k]["sha256"] for k in ("reference","higher","lower")]
            codec=row["codec"];group=row["content_id"]
            require(codec in ("h264","hevc","vp9","av1") and group.strip() and len(set(hashes))==3 and
                (hashes[0],*sorted(hashes[1:])) not in seen,"Duplicate or invalid real codec pair")
            seen.add((hashes[0],*sorted(hashes[1:])))
            hi=compare_media(a.ffmpeg,a.ffprobe,files[0],files[1]);lo=compare_media(a.ffmpeg,a.ffprobe,files[0],files[2])
            require(hi["candidate_codec"]==lo["candidate_codec"]==codec and
                hi["reference_coverage"]==hi["candidate_coverage"]==lo["reference_coverage"]==lo["candidate_coverage"]==1,
                "Codec label or registration mismatch")
            correct=(hi["metrics"]["ssim"]["mean"]>lo["metrics"]["ssim"]["mean"] and
                hi["metrics"]["mse"]["mean"]<lo["metrics"]["mse"]["mean"])
            buckets[codec].append({"content_id":group,"correct":correct,"higher":hi,"lower":lo})
        stats={}
        for codec in ("h264","hevc","vp9","av1"):
            values=buckets[codec];groups=defaultdict(list)
            for x in values:groups[x["content_id"]].append(x["correct"])
            rates=[sum(x)/len(x) for x in groups.values()]
            accuracy=float(np.mean(rates)) if rates else 0.
            rng=np.random.default_rng(1937)
            ci=float(np.quantile(np.mean(rng.choice(rates,(400,len(rates)),replace=True),axis=1),.025)) if rates else 0.
            stats[codec]={"pairs":len(values),"content_groups":len(groups),"group_balanced_accuracy":accuracy,
                "bootstrap_lower":ci,"passed":len(values)>=30 and len(groups)>=30 and accuracy>=.95 and ci>=.85,"results":values}
        return {"passed":all(x["passed"] for x in stats.values()),"codecs":stats}
    stage("codecs",codecs)
    def playback(cfg):
        rows=read(cfg["sessions"]);root=Path(cfg["dataset"]).resolve(strict=True)
        require(isinstance(rows,list) and 20<=len(rows)<=10000,"Real player session count")
        results=[];seen=set();sources=set()
        for row in rows:
            source=media(root,row["source"]);trace=checked(row["trace"])
            require(row["capture_method"].strip() and row["independent_ground_truth_method"].strip() and
                trace.stat().st_size<=256*1024*1024,"Missing independent playback instrumentation")
            with trace.open(encoding="utf-8") as stream:result=analyze([json.loads(line) for line in stream if line.strip()])
            require(result["source_sha256"]==row["source"]["sha256"] and result["session_id"] not in seen and
                digest(trace)==row["trace"]["sha256"] and digest(source)==row["source"]["sha256"],"Playback source identity")
            seen.add(result["session_id"]);sources.add(result["source_sha256"])
            truth=row["ground_truth"]
            correct=all(result[k]==truth[k] for k in ("presented_frames","dropped_frames","stall_count")) and \
                abs(result["stall_seconds"]-truth["stall_seconds"])<=.05
            results.append({"correct":correct,"ground_truth":truth,"observed":result})
        return {"passed":len(sources)>=10 and all(x["correct"] for x in results) and
            sum(x["ground_truth"]["stall_count"]>0 for x in results)>=5 and
            sum(x["ground_truth"]["dropped_frames"]>0 for x in results)>=5,
            "sessions":len(results),"sources":len(sources),"results":results}
    stage("playback",playback)
    def joint(cfg):
        require(model is not None and report["stages"]["mos"]["status"]=="passed","Qualified real MOS domains required")
        db=checked(cfg["database"]);labels=read(cfg["labels"])
        require(isinstance(labels,list) and 200<=len(labels)<=100000,"Independent joint preference labels")
        ws=a.scratch/"joint-workspace";run([cli,"workspace-init",ws])
        meta=a.scratch/"real-joint-metadata.json";out=a.scratch/"real-joint-review.json"
        run([sys.executable,a.repo/"intelligence/perceptual_quality/quality_joint_recommendation.py","--database",db,"--ffprobe",a.ffprobe,
            "--trusted-corpus","--provenance",cfg["provenance"],"--output",meta])
        args=[sys.executable,a.repo/"intelligence/perceptual_quality/quality_keeper_review.py","--database",db,"--workspace",ws,"--cli",cli,
            "--image-worker",iw,"--video-worker",vw,"--mos-model",model_path,"--mos-model-sha256",model_sha,
            "--joint-metadata",meta,"--joint-metadata-sha256",digest(meta),"--output",out]
        if cfg.get("reference_evidence"):
            ref=checked(cfg["reference_evidence"]);args+=["--reference-evidence",ref,"--reference-evidence-sha256",digest(ref)]
        run(args)
        review=json.loads(out.read_text(encoding="utf-8"))
        require(review["complete"] and review["review_only"] and not review["mutation_authorized"],"Unsafe joint output")
        groups={frozenset(x["sha256"] for x in g["members"]):g for g in review["groups"] if
            g["recommendation_scope"]=="calibrated_visual_audio_metadata_conservative" and len(g["members"])==2}
        rows=[];by_group=defaultdict(list);seen=set()
        for row in labels:
            left,right=row["left_sha256"],row["right_sha256"];key=frozenset((left,right));group=row["content_id"]
            require(len(key)==2 and key not in seen and key in groups and group.strip() and group not in mos_groups and
                not (key&mos_shas),"Joint preference duplicates or MOS content leakage")
            seen.add(key);g=groups[key];winner=g["suggested_keeper"]
            sha=next((x["sha256"] for x in g["members"] if x["id"]==winner),None)
            pred="left" if sha==left else "right" if sha==right else None
            pair=(row["preferred"],pred);rows.append(pair);by_group[group].append(pair)
        metrics=preference_metrics(rows);ci=grouped_intervals(by_group)
        return {"passed":len(by_group)>=50 and metrics["decisive"]>=150 and metrics["ties"]>=50 and
            metrics["precision"]>=.95 and metrics["coverage"]>=.80 and metrics["tie_false_preference"]<=.05 and
            ci["precision"]["lower"]>=.90 and ci["coverage"]["lower"]>=.70,
            "metrics":metrics,"content_groups":len(by_group),"confidence_intervals":ci,"review_sha256":digest(out)}
    stage("joint",joint)
    require(digest(a.manifest)==manifest_sha and [digest(x) for x in tools]==tool_hashes,"Production dependencies changed")
    report["production_quality_passed"]=all(x["status"]=="passed" for x in report["stages"].values())
    save();print(json.dumps({"stages":{k:v["status"] for k,v in report["stages"].items()},
        "production_quality_passed":report["production_quality_passed"],"release_passed":False,"report":str(a.output)}))
    if not report["production_quality_passed"]:raise SystemExit(1)
if __name__=="__main__":main()
