"""Execute every GIF frame through a deterministic, independently generated ONNX graph."""
import argparse
from contextlib import closing
import hashlib
import json
import subprocess
import sqlite3
import sys
import tempfile
from pathlib import Path
from PIL import Image
import onnx
from onnx import helper, TensorProto


def run(*args, good=True):
    p = subprocess.run(list(map(str, args)), capture_output=True, timeout=300)
    if good:
        if p.returncode:
            raise RuntimeError(f"Semantic inference failed: {p.stderr[-2000:]!r}")
    elif p.returncode == 0 or p.stdout:
        raise RuntimeError("Incomplete semantic source emitted evidence")
    return p.stdout


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for k in ("cli", "review", "worker", "video-worker", "output"):
        p.add_argument("--" + k, type=Path, required=True)
    a = p.parse_args()
    cli, review, worker, video_worker = [x.resolve(strict=True) for x in (a.cli, a.review, a.worker, a.video_worker)]
    require(not a.output.exists(), "Existing semantic report")
    with tempfile.TemporaryDirectory(prefix="media-semantics-") as d:
        root = Path(d)
        model = root / "fixture.onnx"
        graph = helper.make_graph([
            helper.make_node("AveragePool", ["image"], ["pooled"], kernel_shape=[14,14], strides=[14,14]),
            helper.make_node("Flatten", ["pooled"], ["embedding"], axis=1)
        ], "independent_color_pool", [helper.make_tensor_value_info("image", TensorProto.FLOAT, [1,3,224,224])],
            [helper.make_tensor_value_info("embedding", TensorProto.FLOAT, [1,768])])
        fixture = helper.make_model(graph, opset_imports=[helper.make_opsetid("",13)], ir_version=8)
        onnx.checker.check_model(fixture)
        onnx.save(fixture, model)
        model_sha = hashlib.sha256(model.read_bytes()).hexdigest()
        workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        def animation(path, colors):
            frames = [Image.new("RGB",(32,32),color) for color in colors]
            frames[0].save(path,save_all=True,append_images=frames[1:],duration=[100,200],loop=0)
        left, right = root/"left.gif", root/"right.gif"
        animation(left, [(255,0,0),(0,255,0)])
        animation(right, [(255,0,0),(0,0,255)])
        worker_sha=hashlib.sha256(worker.read_bytes()).hexdigest()
        common=(review,"--sequence-semantic",workspace,model,model.stat().st_size,model_sha,768,1,
                worker,worker.stat().st_size,worker_sha,left)
        same=[json.loads(line) for line in run(*common,left).splitlines()]
        other=[json.loads(line) for line in run(*common,right).splitlines()]
        require(len(same)==len(other)==3 and same[-1]["complete"] and other[-1]["complete"],"Missing semantic frames")
        require(same[0]["embedding_sha256"]!=same[1]["embedding_sha256"],"First-frame-only inference")
        require(same[-1]["model_sha256"]==model_sha and same[-1]["source_sha256"]==hashlib.sha256(left.read_bytes()).hexdigest(),
                "Semantic model or source identity")
        require(abs(same[-1]["comparison"]["semantic_similarity"]-1)<1e-6 and
                other[-1]["comparison"]["semantic_similarity"]<.99 and
                other[-1]["comparison"]["coverage"]==1,"Full-timeline semantic comparison")
        require(same[:-1]==other[:-1],"Source frame inference changed across comparisons")
        library=root/"library"
        library.mkdir()
        animation(library/"a.gif",[(255,0,0),(0,255,0)])
        animation(library/"b.gif",[(255,0,0),(0,255,0)])
        # Keep the same decoded animation but change source bytes, so exact
        # byte grouping cannot stand in for semantic sequence comparison.
        path=library/"b.gif"
        data=path.read_bytes()
        require(data.endswith(b"\x3b"),"GIF trailer fixture")
        path.write_bytes(data[:-1]+b"\x21\xfe\x03xyz\x00"+data[-1:])
        animation(library/"c.gif",[(255,0,0),(0,0,255)])
        video_sha=hashlib.sha256(video_worker.read_bytes()).hexdigest()
        scan=(review,workspace,library,model,model.stat().st_size,model_sha,768,1,
              worker,worker.stat().st_size,worker_sha,video_worker,video_worker.stat().st_size,video_sha)
        first=json.loads(run(*scan))
        require(first["complete"] and first["sequences"]==3 and first["sequence_frames"]==6 and
                first["sequence_graph_nodes"]==6 and not first["exact_groups"] and
                not first["review_groups"] and len(first["sequence_review_groups"])==1,"Integrated sequence review or persistent index")
        matches=[p for p in first["pairs"] if p["kind"]=="sequence_candidate" and
                 p["sequence"]["exact_decoded_frames"]]
        require(len(matches)==1 and matches[0]["sequence"]["coverage"]==1 and
                matches[0]["sequence"]["review_only"] and matches[0]["sequence"]["full_review_match"],"Complete decoded sequence candidate missing")
        second=json.loads(run(*scan))
        require(second["sequence_retained"]==6 and second["sequence_inserted"]==0 and second["sequence_cache_hits"]==6,
                "Persistent sequence index not reused")
        # Exercise the actual scalable retrieval protocol, including every
        # frame node and owner association, not the bounded review alone.
        for flag in ("--stream-images","--stream-image-grid","--stream-image-hash"):
            stream=[json.loads(line) for line in run(*scan,flag).splitlines()]
            require(stream[0]["kind"]=="header" and stream[-1]["complete"] and stream[-1]["images"]==3,
                    "Streaming sequence review coverage")
            require(stream[0]["frame_index_schema"]==3,"Missing unified frame index schema")
            if flag in ("--stream-images","--stream-image-grid"):
                owners={row["id"] for row in stream if row["kind"]=="image"}
                frames=[row for row in stream if row["kind"]=="image_frame"]
                require(len(owners)==3 and len(frames)==6 and stream[-1]["frame_nodes"]==6 and
                        len({row["id"] for row in frames})==6 and
                        all(row["owner"] in owners for row in frames),"Missing sequence frame graph nodes")
                node_ids={row["id"] for row in frames}
                require(all(h["id"] in node_ids for row in frames for h in row["candidates"]),
                        "Frame candidate lacks graph owner")
        # A still matching only the second frame must not enter a whole-file
        # duplicate group. Use a lossless BMP independent of GIF encoding.
        Image.new("RGB",(32,32),(0,255,0)).save(library/"green.bmp")
        mixed=json.loads(run(*scan))
        partial=[p for p in mixed["pairs"] if p["kind"]=="still_sequence_frame_candidate"]
        require(len(partial)==2 and all(p["still_sequence"]["best_frame_index"]==1 and
            p["still_sequence"]["matched_frames"]==1 and not p["still_sequence"]["full_file_match"]
            for p in partial),"Missing or unsafe still/sequence frame evidence")
        require(len(mixed["sequence_review_groups"])==1 and not mixed["review_groups"],"Partial frame entered file group")
        # Real sparse catalog, owner-level candidate join and native tile
        # re-verification; a sequence review group must remain non-destructive.
        script=Path(__file__).resolve().parents[2]/"intelligence/library_intelligence/scale_library_review.py"
        catalog=root/"scale.sqlite"
        scaled=json.loads(run(sys.executable,script,"--cli",cli,"--review",review,"--image-worker",worker,
            "--video-worker",video_worker,"--workspace",workspace,"--library",library,"--model",model,
            "--model-sha256",model_sha,"--dimensions",768,"--block",1,"--output",catalog))
        require(scaled["complete"] and scaled["sequence_review_groups"]==1 and not scaled["review_groups"]
                and not scaled["mutation_authorized"],"Scale sequence grouping")
        with closing(sqlite3.connect(catalog)) as db:
            require(db.execute("SELECT count(*) FROM sequence_native").fetchone()[0]==3,"Timeline catalog coverage")
            require(db.execute("SELECT count(*) FROM grouped WHERE category='sequence'").fetchone()[0]==2,
                    "Only complete matching sequences may group")
            require(db.execute("SELECT count(*) FROM edge WHERE kind='sequence_full_review'").fetchone()[0]==1,
                    "Native full sequence evidence missing")
            require(db.execute("SELECT count(*) FROM edge WHERE kind='still_sequence_frame_candidate'").fetchone()[0]==2,
                    "Scalable partial frame match missing")
        (library/"green.bmp").unlink()
        # Deletion, replacement and empty-sequence refresh must invalidate membership.
        (library/"b.gif").unlink()
        third=json.loads(run(*scan))
        require(third["sequence_removed"]==2 and third["sequence_graph_nodes"]==4 and
                not third["sequence_review_groups"],"Deleted sequence membership retained")
        animation(library/"c.gif",[(255,0,0),(255,255,0)])
        fourth=json.loads(run(*scan))
        require(fourth["sequence_removed"]==2 and fourth["sequence_inserted"]==2 and
                fourth["sequence_graph_nodes"]==4,"Changed sequence membership retained")
        for path in library.glob("*.gif"):path.unlink()
        Image.new("RGB",(32,32),(25,50,75)).save(library/"still.bmp")
        last=json.loads(run(*scan))
        require(last["complete"] and last["sequence_graph_nodes"]==0 and last["sequence_removed"]==4,
                "Empty sequence snapshot did not clear stale graph")
        left.write_bytes(left.read_bytes()[:-1]);run(*common,right,good=False)
        report={"passed":True,"scope":"synthetic_onnx_execution_not_semantic_model_accuracy",
                "model_sha256":model_sha,"worker_sha256":worker_sha,"identical":same[-1],"changed":other[-1],"library_sequences":first["sequences"],
                "persistent_frames":second["sequence_retained"]}
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    print("Every frame inferred and compared on complete timeline")


if __name__=="__main__":
    main()
