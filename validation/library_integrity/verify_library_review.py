"""Run the unified native CNN/ANN/media workflow on pinned photo and video fixtures.

The generated oracle is not a measurement of real-world duplicate accuracy.
An optional separately labeled corpus measures direct full-duplicate decisions,
not the connected components or semantic similarity of the candidate graph.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import csv
import hashlib
import io
import itertools
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import urllib.request

import onnx
import torch
from PIL import Image
from validation.model_inference.verify_cpu_inference import load_model
from validation.model_inference.verify_native_onnx import Pooled
from validation.image_precision.verify_image_corpus import metrics


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def run(exe, args, timeout=180):
    result=subprocess.run([str(exe),*map(str,args)],capture_output=True,
                          encoding="utf-8",errors="replace",timeout=timeout)
    if result.returncode!=0:
        raise RuntimeError(f"{exe}: {result.returncode}: {result.stderr[-4000:]}")
    return result.stdout


def require(condition, message):
    if not condition:
        raise ValueError(message)


def identity(path):
    return [path,path.stat().st_size,digest(path)]


def pairs_from(report, root):
    require(report["complete"] and report["review_only"] and
            not report["mutation_authorized"] and not report["exhaustive_near_search"],
            "Invalid review boundary or incomplete scan")
    paths=[Path(f["path"]).resolve().relative_to(root).as_posix() for f in report["files"]]
    require(len(paths)==len(set(paths)),"Duplicate review paths")
    def key(a,b):
        require(type(a) is int and type(b) is int and 0<=a<len(paths) and 0<=b<len(paths) and a!=b,
                "Invalid file reference")
        return tuple(sorted((paths[a],paths[b])))
    full=set()
    exact=set()
    for group in report["exact_groups"]:
        for a,b in itertools.combinations(group,2):
            exact.add(key(a,b))
    all_candidates=set(exact)
    for p in report["pairs"]:
        k=key(p["left"],p["right"])
        require(k not in all_candidates,"Duplicate candidate evidence")
        all_candidates.add(k)
        if p["kind"] in ("image_full_candidate","video_full_candidate"):
            full.add(k)
    for group in report["review_groups"]:
        require(all(key(a,b) in full for a,b in itertools.combinations(group,2)),
                "Group contains unverified transitive edge")
    return exact, full, all_candidates


def fixture_library(root, repo, ffmpeg):
    root.mkdir()
    manifest=json.loads((repo/"datasets/reference_corpora/natural-media.json").read_text())
    for i,item in enumerate(manifest["files"][:3]):
        url=f"https://raw.githubusercontent.com/scikit-image/scikit-image/{manifest['source_commit']}/skimage/data/{item['name']}"
        with urllib.request.urlopen(url,timeout=60) as response:
            data=response.read(item["bytes"]+1)
        require(len(data)==item["bytes"] and hashlib.sha256(data).hexdigest()==item["sha256"],
                "Pinned photo mismatch")
        with Image.open(io.BytesIO(data)) as image:
            rgb=image.convert("RGB")
            rgb.thumbnail((640,640))
            rgb.save(root/f"photo{i}.bmp")
            if i==0:
                rgb.save(root/"photo0.png")
                rgb.point(lambda p: round(25+.78*p)).save(root/"photo0-exposure.bmp")
                rgb.transpose(Image.Transpose.ROTATE_90).save(root/"photo0-rotated.bmp")
                local=rgb.resize((192,192),Image.Resampling.LANCZOS)
                local.save(root/"photo0-local-base.bmp")
                local.crop((12,24,156,168)).save(root/"photo0-local-crop.bmp")
    require((root/"photo2.bmp").is_file(),"Need three independent photo inputs")
    shutil.copyfile(root/"photo0.png",root/"photo0-copy.png")
    def encode(*args):
        run(ffmpeg,["-hide_banner","-loglevel","error","-nostdin","-n",*args],300)
    encode("-f","lavfi","-i","testsrc2=size=320x240:rate=20:duration=12","-an","-c:v","libx264",
           "-pix_fmt","yuv420p","-threads","1",root/"video.mp4")
    encode("-i",root/"video.mp4","-map","0:v:0","-c","copy",root/"video.mkv")
    encode("-i",root/"video.mp4","-vf","crop=160:120:80:60","-an","-c:v","libx264",
           "-pix_fmt","yuv420p",root/"video-crop.mp4")
    encode("-i",root/"video.mp4","-t","2","-an","-c:v","libx264","-pix_fmt","yuv420p",root/"short.mp4")
    encode("-f","lavfi","-i","color=black:size=320x240:rate=20:duration=12","-an","-c:v","libx264",root/"negative.mp4")
    # Two moving sequences with identical coarse RGB averages and distinct
    # four-pixel texture. The fine grid, not the old grid, must reject them.
    for variant in ("stripe","checker"):
        raw=root.parent/(variant+".rgb")
        with raw.open("xb") as stream:
            for t in range(12):
                frame=bytearray()
                for y in range(128):
                    for x in range(128):
                        base=105+((x//16+2*(y//16)+t)%5)*12
                        phase=x//4+(y//4 if variant=="checker" else 0)
                        value=base+(48 if phase%2 else -48)
                        frame.extend((value,value,value))
                stream.write(frame)
        encode("-f","rawvideo","-pixel_format","rgb24","-video_size","128x128",
               "-framerate","1","-i",raw,"-vf","fps=20","-an","-c:v","libx264",
               "-crf","12","-pix_fmt","yuv420p",root/("fine-"+variant+".mp4"))
        raw.unlink()


def corpus_gate(report, root, manifest, provenance, before):
    exact, full, candidates=pairs_from(report,root)
    counts=dict.fromkeys(("tp","fp","tn","fn"),0)
    strata={}
    positives=found=0
    observed_paths={Path(x["path"]).resolve().relative_to(root).as_posix() for x in report["files"]}
    seen=set()
    for a,b,positive,stratum in manifest:
        k=tuple(sorted((a,b)))
        require(k not in seen and set(k)<=observed_paths,"Repeated or missing labeled pair")
        seen.add(k)
        predicted=k in full or k in exact
        name=("tp" if predicted else "fn") if positive else ("fp" if predicted else "tn")
        counts[name]+=1
        strata.setdefault(stratum,dict.fromkeys(counts,0))[name]+=1
        positives+=int(positive)
        found+=int(positive and k in candidates)
    overall=metrics(counts)
    return {"provenance":provenance,"pairs":len(seen),"distinct_files":len(before),
            "candidate_recall":found/positives,"full_duplicate_metrics":overall,
            "strata":{k:metrics(v) for k,v in strata.items()},
            "passed":all(overall[k]>=.95 for k in ("precision","recall","f1")) and found/positives>=.98}


def read_manifest(root, csv_path):
    before={}
    pairs=[]
    seen=set()
    with csv_path.open(encoding="utf-8-sig",newline="") as stream:
        reader=csv.DictReader(stream)
        require(set(reader.fieldnames or ())=={"left","right","positive","stratum","left_sha256","right_sha256"},
                "Invalid manifest schema; labels must refer to whole duplicates only")
        for row in reader:
            require(len(pairs)<100000 and row["positive"] in ("0","1") and row["stratum"].strip(),"Invalid label")
            paths=[]
            for side in ("left","right"):
                p=(root/row[side]).resolve(strict=True)
                require(p.is_relative_to(root) and p.is_file(),"Label path outside corpus")
                if p not in before:
                    before[p]=digest(p)
                require(before[p]==row[side+"_sha256"].lower(),"Label source digest mismatch")
                paths.append(p)
            require(paths[0]!=paths[1],"Self label")
            require(row["positive"]=="1" or before[paths[0]]!=before[paths[1]],"Identical negative")
            key=tuple(sorted(p.relative_to(root).as_posix() for p in paths))
            require(key not in seen,"Repeated labeled pair")
            seen.add(key)
            pairs.append((*key,row["positive"]=="1",row["stratum"]))
    positives=sum(p[2] for p in pairs)
    require(positives>=1000 and len(pairs)-positives>=1000 and len(set(before.values()))>=1000,
            "Independent gate requires >=1000 positives, >=1000 negatives, >=1000 unique byte digests")
    return pairs,before


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","review","image-worker","video-worker","ffmpeg","repo","scratch","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--dataset",type=Path)
    p.add_argument("--pairs",type=Path)
    p.add_argument("--provenance")
    p.add_argument("--ablation",action="store_true",help="Compare primary-only and dual-model on the same independently labeled corpus")
    p.add_argument("--extra-model",type=Path,help="Trusted exported alternative secondary ONNX model")
    p.add_argument("--extra-sha256")
    p.add_argument("--extra-dimensions",type=int,choices=(512,768))
    args=p.parse_args()
    if os.name!="nt":
        p.error("Windows native library review required")
    if any((args.dataset,args.pairs,args.provenance)) and not all((args.dataset,args.pairs,args.provenance)):
        p.error("All corpus options are required together")
    require(not args.output.exists(),"Evidence already exists")
    if args.ablation and not args.dataset:
        p.error("--ablation requires an independent corpus")
    if any((args.extra_model,args.extra_sha256,args.extra_dimensions)) and not all((args.extra_model,args.extra_sha256,args.extra_dimensions)):
        p.error("All extra model options are required together")
    if args.extra_model and not args.ablation:
        p.error("Extra model comparison requires --ablation")
    if args.dataset:
        corpus_root=args.dataset.resolve(strict=True)
        require(not args.scratch.resolve().is_relative_to(corpus_root) and not args.output.resolve().is_relative_to(corpus_root),
                "Scratch/evidence must remain outside the dataset")
    torch.manual_seed(0)
    torch.set_num_threads(1)
    torch.use_deterministic_algorithms(True)
    with tempfile.TemporaryDirectory(prefix="library-review-",dir=args.scratch) as temp:
        base=Path(temp).resolve()
        def export(name, dimensions):
            model,source_digest=load_model(args.repo,name)
            path=base/(name+".onnx")
            torch.onnx.export(Pooled(model).eval(),torch.zeros(1,3,224,224),str(path),
                              dynamo=False,opset_version=17,input_names=["image"],output_names=["embedding"])
            graph=onnx.load(str(path),load_external_data=False)
            onnx.checker.check_model(graph)
            require(not any(t.data_location==onnx.TensorProto.EXTERNAL or t.external_data
                            for t in graph.graph.initializer),"External weights")
            require(graph.graph.output[0].type.tensor_type.shape.dim[1].dim_value==dimensions,"Embedding dimensions")
            return path,source_digest
        model_path,source_digest=export("mobilenet_v3_small",576)
        second_path,second_source_digest=export("mobilenet_v3_large",960)
        artifacts=[identity(p) for p in (args.review,args.cli,args.image_worker,args.video_worker,args.ffmpeg,model_path,second_path)]
        common=[*identity(model_path),576,1,*identity(args.image_worker),*identity(args.video_worker),
                *identity(second_path),960]
        def scan(library,workspace,selected=common):
            return json.loads(run(args.review,[workspace,library,*selected],1800))
        library=base/"library"
        fixture_library(library,args.repo,args.ffmpeg)
        workspace=base/"workspace"
        run(args.cli,["workspace-init",workspace])
        before={p:digest(p) for p in library.iterdir()}
        first=scan(library,workspace)
        second=scan(library,workspace)
        exact,full,candidates=pairs_from(first,library)
        require(exact=={("photo0-copy.png","photo0.png")},"Exact group mismatch")
        require(("photo0.bmp","photo0.png") in full,"Lossless cross-format image absent")
        require(("video.mkv","video.mp4") in full,"Video remux full candidate absent")
        require(("short.mp4","video.mp4") in candidates,"Short segment candidate absent")
        require(("video-crop.mp4","video.mp4") in candidates,"Center-cropped video candidate absent")
        require(("photo0-exposure.bmp","photo0.bmp") in candidates,"Exposure candidate absent")
        require(("photo0-rotated.bmp","photo0.bmp") in candidates,"Rotated photo candidate absent")
        path_names=[Path(f["path"]).name for f in first["files"]]
        exposure=next(p for p in first["pairs"] if {path_names[p["left"]],path_names[p["right"]]}=={"photo0-exposure.bmp","photo0.bmp"})
        require(exposure["kind"] in ("image_full_candidate","image_photometric_candidate"),"Exposure structure was not verified")
        require(first["secondary_model_sha256"]==digest(second_path) and first["video_anchor_count"]>0,
                "New retrieval channels not active")
        require(first["registration_deferred"]==0,"Small fixture exhausted registration budget")
        require(first["local_index_points"]>0 and first["local_attempts"]>0 and first["local_deferred"]==0,
                "Local geometry channel not fully exercised")
        local_pair=next((p for p in first["pairs"] if
            {path_names[p["left"]],path_names[p["right"]]}=={"photo0-local-base.bmp","photo0-local-crop.bmp"}),None)
        require(local_pair is not None and local_pair.get("local_geometry",{}).get("verified") is True,
                "Off-center real photo crop local geometry absent")
        negative_key=("fine-checker.mp4","fine-stripe.mp4")
        fine_pair=next((p for p in first["pairs"] if
            {path_names[p["left"]],path_names[p["right"]]}==set(negative_key)),None)
        require(fine_pair is not None and fine_pair["kind"] in ("video_detail_unconfirmed","video_segment_candidate") and
                fine_pair.get("fine_video",{}).get("verified") is False and negative_key not in full,
                "Coarse-grid collision was not independently rejected")
        remux=next(p for p in first["pairs"] if {path_names[p["left"]],path_names[p["right"]]}=={"video.mp4","video.mkv"})
        require(remux.get("fine_video",{}).get("verified") is True,"Fine video positive not verified")
        require(not any("negative.mp4" in pair or "short.mp4" in pair or "video-crop.mp4" in pair for pair in full),
                "Negative/partial clip promoted to full group")
        require(not any("photo1.bmp" in pair or "photo2.bmp" in pair for pair in full),
                "Unrelated photo promoted to full group")
        require(first["embedding_cache_hits"]>=0 and second["embedding_cache_hits"]==second["images"],
                "Warm embedding cache not reused")
        require(second["secondary_cache_hits"]==second["images"],"Warm secondary model cache not reused")
        require(first["video_cnn_count"]>0 and first["video_cnn_deferred"]==0 and
                second["video_cnn_cache_hits"]==second["video_cnn_count"],"Video CNN cache/channel not exercised")
        require(first["cnn_shards"]>0 and first["cnn_peak_shard"]<=512,"Primary shard bounds")
        for group_key,rep_key in (("exact_groups","exact_representatives"),("review_groups","review_representatives")):
            require(len(first[group_key])==len(first[rep_key]) and all(r in g for g,r in zip(first[group_key],first[rep_key])),
                    "Invalid representative suggestion")
        require(first["persistent_graph_nodes"]==first["images"] and first["persistent_inserted"]==first["images"] and
                second["persistent_inserted"]==0 and second["persistent_retained"]==second["images"],"Persistent graph not reused")
        for field in ("persistent_inserted","persistent_retained","persistent_removed"):
            first.pop(field)
            second.pop(field)
        first.pop("video_cnn_cache_hits")
        second.pop("video_cnn_cache_hits")
        first.pop("secondary_cache_hits")
        second.pop("secondary_cache_hits")
        first.pop("embedding_cache_hits")
        second.pop("embedding_cache_hits")
        require(first==second,"Cold/warm review outputs differ")
        stream_ws=base/"stream-workspace"
        run(args.cli,["workspace-init",stream_ws])
        def streamed():
            rows=[json.loads(line) for line in run(args.review,[stream_ws,library,*common[:-4],"--stream-images"],1800).splitlines()]
            require(rows[0]["scope"]=="image_candidates" and rows[-1]["complete"],"Stream completion")
            require(rows[-1]["images"]==first["images"],"Stream image count")
            nodes={r["id"]:r for r in rows[1:-1]}
            require(len(nodes)==first["images"] and all(c["id"] in nodes and c["id"]!=r["id"] for r in nodes.values() for c in r["candidates"]),"Stream membership")
            return rows
        cold_stream=streamed()
        warm_stream=streamed()
        require(cold_stream[-1]["inserted"]==first["images"] and warm_stream[-1]["retained"]==first["images"] and warm_stream[-1]["inserted"]==0,
                "Stream persistent reuse")
        require(cold_stream[:-1]==warm_stream[:-1],"Stream cold/warm parity")
        require(all(digest(p)==d for p,d in before.items()),"Source media changed")
        report={"fixture_passed":True,"fixture":first,"stream_fixture":warm_stream[-1],"model_source_sha256":source_digest,
                "model_onnx_sha256":digest(model_path),"secondary_source_sha256":second_source_digest,
                "secondary_onnx_sha256":digest(second_path),"corpus":{"status":"not_run"}}
        if args.dataset:
            root=args.dataset.resolve(strict=True)
            require(not args.scratch.resolve().is_relative_to(root) and not args.output.resolve().is_relative_to(root),
                    "Scratch/evidence must remain outside the dataset")
            label_digest=digest(args.pairs)
            manifest,original=read_manifest(root,args.pairs)
            ws=base/"corpus-workspace"
            run(args.cli,["workspace-init",ws])
            result=scan(root,ws)
            report["corpus"]=corpus_gate(result,root,manifest,args.provenance,original)
            report["corpus"]["manifest_sha256"]=label_digest
            if args.ablation:
                baseline=base/"primary-only-workspace"
                run(args.cli,["workspace-init",baseline])
                primary_result=scan(root,baseline,common[:-4])
                report["ablation"]={"primary_only":corpus_gate(primary_result,root,manifest,args.provenance,original),
                                    "dual_mobilenet":report["corpus"]}
                if args.extra_model:
                    artifact=identity(args.extra_model.resolve(strict=True))
                    require(artifact[1]<=128*1024*1024 and artifact[2]==args.extra_sha256,"Extra model identity mismatch")
                    artifacts.append(artifact)
                    alternative=base/"alternative-model-workspace"
                    run(args.cli,["workspace-init",alternative])
                    other=scan(root,alternative,[*common[:-4],*artifact,args.extra_dimensions])
                    report["ablation"]["alternative_secondary"]=corpus_gate(other,root,manifest,args.provenance,original)
                    report["ablation"]["alternative_sha256"]=artifact[2]
            require(digest(args.pairs)==label_digest and all(digest(p)==d for p,d in original.items()),
                    "External corpus or labels changed")
        require(all(p.stat().st_size==size and digest(p)==sha for p,size,sha in artifacts),"Artifact changed")
        with args.output.open("x",encoding="utf-8") as stream:
            json.dump(report,stream,indent=2,allow_nan=False)
        print(json.dumps({"fixture_passed":True,"corpus":report["corpus"]}))
        if report["corpus"].get("passed") is False:
            raise SystemExit("Independent unified review precision/recall gate failed")


if __name__=="__main__":
    main()
