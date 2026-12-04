"""Mixed actual encoded images through ordinary inventory, quality and scalable review."""
import argparse
import hashlib
import json
import sqlite3
from contextlib import closing
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from PIL import Image
import onnx
from onnx import helper, TensorProto


def require(value, reason):
    if not value:
        raise RuntimeError(reason)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args):
    p = subprocess.run(list(map(str,args)),capture_output=True,timeout=600)
    require(p.returncode==0, f"Unified route failed ({args[1]}): {p.stderr[-4000:]!r}")
    return p.stdout


def psd(path,image):
    w,h=image.size
    pixels=image.tobytes()
    header=b"8BPS"+struct.pack(">H6xHIIHH",1,3,h,w,8,3)+bytes(14)
    path.write_bytes(header+b"".join(pixels[c::3] for c in range(3)))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("cli","review","worker","video-worker","output"):
        p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--exr-generator",type=Path)
    a=p.parse_args()
    cli,review,worker,video=[x.resolve(strict=True) for x in (a.cli,a.review,a.worker,a.video_worker)]
    require(not a.output.exists(),"Existing unified evidence")
    script=Path(__file__).resolve().parents[2]/"intelligence/library_intelligence/scale_library_review.py"
    with tempfile.TemporaryDirectory(prefix="unified-entry-") as d:
        root=Path(d);library=root/"library";library.mkdir();workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        image=Image.new("RGB",(64,48))
        for y in range(48):
            for x in range(64):
                image.putpixel((x,y),((x*3+y*5)%256,(x*7+y*2)%256,(x*11+y*13)%256))
        for ext in ("png","bmp","tiff"):
            image.save(library/("same."+ext))
        psd(library/"same.psd",image)
        # PFM is stored bottom-up; use a distinct positive linear image.
        pfm=library/"linear.pfm"
        pfm.write_bytes(b"PF\n64 48\n-1\n"+b"".join(
            struct.pack("<fff",*(v/255 for v in image.getpixel((x,y))))
            for y in range(47,-1,-1) for x in range(64)))
        hdr=library/"linear.hdr"
        hdr.write_bytes(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 48 +X 64\n"+
                        bytes([128,64,32,129])*(64*48))
        frames=[Image.new("RGB",(32,32),c) for c in ((255,0,0),(0,255,0))]
        for name in ("a.gif","b.gif"):
            frames[0].save(library/name,save_all=True,append_images=frames[1:],duration=[100,200],loop=0)
        b=library/"b.gif";data=b.read_bytes()
        require(data[-1:]==b"\x3b","GIF trailer")
        b.write_bytes(data[:-1]+b"\x21\xfe\x03xyz\x00"+data[-1:])
        if a.exr_generator:
            generator=a.exr_generator.resolve(strict=True)
            run(generator,library/"native.exr")
            run(generator,library/"visual-a.exr","--visual","first")
            run(generator,library/"visual-b.exr","--visual","second")
        before={p.name:digest(p) for p in library.iterdir()}
        inventory=[json.loads(line) for line in run(cli,"inventory-jsonl",library).splitlines()]
        require(inventory[-1]["complete"] and inventory[-1]["files"]==len(before),"Mixed inventory incomplete")
        worker_sha=digest(worker)
        quality={}
        for path in sorted(library.iterdir()):
            report=json.loads(run(cli,"image-quality-appcontainer",workspace,worker,worker.stat().st_size,worker_sha,path))
            require(report["complete"] and report["review_only"] and report["source_sha256"]==before[path.name],
                    "Ordinary quality evidence identity")
            if path.suffix==".gif":
                require(report["quality_scope"]=="all_sequence_frames" and len(report["frames"])==2 and
                        report["frames"][0]["rgba16le_sha256"]!=report["frames"][1]["rgba16le_sha256"],
                        "First-frame-only quality")
            elif path.suffix==".exr":
                require(report["quality_scope"]=="all_exr_parts_levels_channels" and report["channels"],
                        "Ordinary structured EXR quality missing")
            else:
                require(report["quality_scope"]=="single_full_image" and report["width"]==64 and report["height"]==48,
                        "Ordinary image quality geometry")
            quality[path.name]={"scope":report["quality_scope"],"sample_domain":report["sample_domain"]}
        for ext in ("png","bmp","tiff","psd"):
            head,rgb=run(cli,"image-rgb-appcontainer",workspace,worker,worker.stat().st_size,worker_sha,library/("same."+ext)).split(b"\n",1)
            require(json.loads(head)["source_sha256"]==before["same."+ext] and rgb==image.tobytes(),
                    "Cross-format common RGB equality")
        model=root/"model.onnx"
        graph=helper.make_graph([helper.make_node("AveragePool",["image"],["pooled"],kernel_shape=[14,14],strides=[14,14]),
            helper.make_node("Flatten",["pooled"],["embedding"],axis=1)],"mixed_format_oracle",
            [helper.make_tensor_value_info("image",TensorProto.FLOAT,[1,3,224,224])],
            [helper.make_tensor_value_info("embedding",TensorProto.FLOAT,[1,768])])
        fixture=helper.make_model(graph,opset_imports=[helper.make_opsetid("",13)],ir_version=8)
        onnx.checker.check_model(fixture);onnx.save(fixture,model)
        common=(review,workspace,library,model,model.stat().st_size,digest(model),768,1,
                worker,worker.stat().st_size,worker_sha,video,video.stat().st_size,digest(video))
        report=json.loads(run(*common))
        require(report["complete"] and report["images"]==len(before) and report["sequences"]==2 and
                report["sequence_frames"]==4,"Mixed ordinary AI review incomplete")
        require(any(x["kind"]=="sequence_candidate" and x["sequence"]["exact_decoded_frames"] for x in report["pairs"]),
                "Mixed review missing complete sequence match")
        if a.exr_generator:
            require(report["exr_files"]==3 and report["exr_parts"]==9 and report["exr_visual_parts"]==4,
                    "Incomplete native/visual EXR model coverage")
            require(any(x["kind"]=="exr_structured_candidate" and x["exr"]["same_native_block_layout"]
                        and x["exr"]["visual_part_coverage"]==1 for x in report["pairs"]),
                    "Structured EXR native and AI candidate absent")
        dbpath=root/"review.sqlite"
        run(sys.executable,script,"--cli",cli,"--review",review,"--image-worker",worker,"--video-worker",video,
            "--workspace",workspace,"--library",library,"--model",model,"--model-sha256",digest(model),
            "--dimensions",768,"--block",8,"--mode","sparse","--output",dbpath)
        with closing(sqlite3.connect(dbpath)) as db:
            require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),
                    "Scalable mixed review not complete")
            require(db.execute("SELECT count(*) FROM file").fetchone()[0]==len(before),"Scalable inventory lost files")
            require(db.execute("SELECT count(*) FROM edge WHERE kind='sequence_full_review'").fetchone()[0]>=1,
                    "Scalable sequence candidate lost")
            if a.exr_generator:
                require(db.execute("SELECT count(*) FROM edge WHERE kind='exr_structured_candidate'").fetchone()[0]>=1,
                        "Scalable EXR candidate lost")
        require(before=={p.name:digest(p) for p in library.iterdir()},"Source mutation")
        result={"passed":True,"worker_sha256":worker_sha,"model_sha256":digest(model),
                "files":before,"quality":quality,"bounded_and_sparse":True,
                "model_scope":"synthetic_inference_execution_not_model_accuracy"}
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with a.output.open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2)
    print("Mixed ordinary image analysis and scalable sequence review passed")


if __name__=="__main__":
    main()
