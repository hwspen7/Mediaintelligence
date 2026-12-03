"""Real camera RAW transport and review projection matrix; cross-build LibRaw oracle."""
import argparse
import hashlib
import json
import subprocess
import tempfile
import time
from pathlib import Path
from urllib.parse import urlsplit
from urllib.request import urlopen
import numpy as np
import rawpy


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def run(*args, good=True):
    p = subprocess.run(list(map(str, args)), capture_output=True, timeout=600)
    if good:
        require(p.returncode == 0, f"Camera RAW failed: {p.stderr[-3000:]!r}")
    else:
        require(p.returncode != 0 and not p.stdout, "Damaged camera RAW emitted evidence")
    return p.stdout


def fetch(sample):
    url = urlsplit(sample["url"])
    require(url.scheme=="https" and url.hostname=="github.com" and
            url.path=="/tellodaniel/revelraw-sample-raw-files/releases/download/v1/"+sample["name"] and
            0<sample["size"]<=128*1024*1024,"RAW asset URL/extent")
    for attempt in range(3):
        try:
            with urlopen(sample["url"],timeout=90) as stream:
                data=stream.read(sample["size"]+1)
            require(len(data)==sample["size"] and digest(data)==sample["sha256"],"Pinned camera source changed")
            return data
        except (OSError,TimeoutError):
            if attempt==2:
                raise
            time.sleep(2**attempt)
    raise RuntimeError("Camera source unavailable")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ("cli","worker","manifest","output"):
        parser.add_argument("--"+key,type=Path,required=True)
    a=parser.parse_args()
    require(not a.output.exists(),"Existing camera report")
    cli,worker=a.cli.resolve(strict=True),a.worker.resolve(strict=True)
    worker_sha=digest(worker.read_bytes())
    manifest=json.loads(a.manifest.read_text(encoding="utf-8"))
    require(manifest["schema"]==1 and manifest["license"]=="CC0-1.0" and
            len(manifest["samples"])>=12,"Incomplete real camera matrix")
    results=[]
    with tempfile.TemporaryDirectory(prefix="camera-raw-matrix-") as d:
        root=Path(d);workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        for sample in manifest["samples"]:
            source=fetch(sample)
            path=root/sample["name"];path.write_bytes(source)
            common=(workspace,worker,worker.stat().st_size,worker_sha,path)
            with rawpy.imread(str(path)) as oracle:
                raw=np.array(oracle.raw_image,copy=True)
                dims=oracle.sizes
                native=False
                if raw.ndim==2 and raw.dtype.kind=="u" and raw.dtype.itemsize==2:
                    raw=np.asarray(raw,dtype="<u2",order="C")
                    rows=[json.loads(line) for line in run(cli,"image-native-raw-jsonl-appcontainer",*common).splitlines()]
                    meta,footer=rows[0],rows[-1]
                    require((meta["width"],meta["height"],meta["left_margin"],meta["top_margin"],meta["active_width"],meta["active_height"])==
                            (dims.raw_width,dims.raw_height,dims.left_margin,dims.top_margin,dims.width,dims.height),
                            "Native camera geometry")
                    require(footer["complete"] and footer["source_sha256"]==sample["sha256"] and footer["native_bytes"]==raw.nbytes,
                            "Native camera completion")
                    at=0
                    for block in rows[1:-1]:
                        n=block["rows"]
                        require(block["first_row"]==at and n>0 and at+n<=raw.shape[0] and
                                block["sha256"]==digest(raw[at:at+n].tobytes()),"Native camera sensor sample mismatch")
                        at+=n
                    require(at==raw.shape[0],"Native camera sensor coverage")
                    native=True
                else:
                    # The current native mosaic protocol deliberately does not
                    # represent multi-plane sensor arrays as one CFA plane.
                    require(raw.ndim==3,"Unsupported camera oracle sample layout")
                reference=oracle.postprocess(output_bps=16,output_color=rawpy.ColorSpace.sRGB,
                    use_camera_wb=True,use_auto_wb=False,no_auto_bright=True,gamma=(2.4,12.92))
                height,width=reference.shape[:2]
                require(reference.ndim==3 and reference.shape[2]==3,"Camera oracle RGB layout")
            head,rgb=run(cli,"image-rgb-appcontainer",*common).split(b"\n",1)
            info=json.loads(head)
            require((info["width"],info["height"])==(width,height) and info["source_sha256"]==sample["sha256"] and
                    len(rgb)==width*height*3,"Normal RAW review geometry")
            actual=np.frombuffer(rgb,dtype=np.uint8).reshape(height,width,3)
            count=0;error=0;maximum=0
            for y in range(0,height,64):
                expected=((reference[y:y+64].astype(np.uint32)+128)//257).astype(np.int16)
                diff=np.abs(actual[y:y+64].astype(np.int16)-expected)
                error+=int(diff.sum(dtype=np.int64));count+=diff.size;maximum=max(maximum,int(diff.max()))
            require(count==width*height*3 and error/count<=1.0,"Cross-build RAW review color error")
            if native and not any(r.get("ordinary_native_quality") for r in results):
                quality=json.loads(run(cli,"image-quality-appcontainer",*common))
                require(quality["complete"] and quality["native_precision"]["complete"] and
                        quality["native_precision"]["sample_domain"]=="native_raw_sensor_single_plane" and
                        quality["quality_precision"]=="float64_prequantization_review",
                        "RAW ordinary native and visual precision route")
                ordinary_native_quality=True
            else:
                ordinary_native_quality=False
            require(path.read_bytes()==source,"Camera source changed")
            path.write_bytes(source[:128]);run(cli,"image-rgb-appcontainer",*common,good=False)
            path.unlink()
            results.append({"name":sample["name"],"sha256":sample["sha256"],"native_mosaic_oracle":native,
                            "width":width,"height":height,"mean_abs_rgb8_error":error/count,"max_rgb8_error":maximum,
                            "ordinary_native_quality":ordinary_native_quality})
            print(sample["name"],"PASS",flush=True)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with a.output.open("x",encoding="utf-8") as f:
        json.dump({"passed":True,"worker_sha256":worker_sha,"license":"CC0-1.0",
                   "oracle_scope":"cross_build_LibRaw_not_independent_proprietary_codec",
                   "samples":results},f,indent=2)


if __name__=="__main__":
    main()
