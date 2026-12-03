"""Compare the actual pinned camera sensor samples to a separate rawpy decode path.

rawpy also uses LibRaw, so this is a cross-build/data-transport oracle,
not an independent implementation of proprietary RAW decompression.
"""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path
from urllib.parse import urlsplit
from urllib.request import urlopen
import numpy as np
import rawpy


def require(ok,message):
    if not ok:
        raise RuntimeError(message)


def run(*args,good=True):
    p=subprocess.run(list(map(str,args)),capture_output=True,timeout=600)
    if good:
        require(p.returncode==0,f"RAW decode failed: {p.stderr[-2000:]!r}")
    else:
        require(p.returncode!=0 and not p.stdout,"Damaged RAW emitted evidence")
    return p.stdout


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","worker","manifest","output"):
        p.add_argument("--"+name,type=Path,required=True)
    a=p.parse_args()
    require(not a.output.exists(),"Existing RAW report")
    cli,worker=a.cli.resolve(strict=True),a.worker.resolve(strict=True)
    worker_sha=hashlib.sha256(worker.read_bytes()).hexdigest()
    manifest=json.loads(a.manifest.read_text(encoding="utf-8"))
    require(manifest["schema"]==1 and manifest["license"]=="CC-BY-4.0","RAW license manifest")
    reports=[]
    with tempfile.TemporaryDirectory(prefix="professional-raw-") as d:
        root=Path(d);workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        for sample in manifest["samples"]:
            url=urlsplit(sample["url"])
            require(url.scheme=="https" and url.hostname=="raw.githubusercontent.com" and
                    manifest["source_commit"] in url.path and url.path.endswith("/"+sample["name"]),
                    "Unpinned RAW source")
            with urlopen(sample["url"],timeout=60) as stream:
                source=stream.read(sample["size"]+1)
            digest=hashlib.sha256(source).hexdigest()
            require(len(source)==sample["size"] and digest==sample["sha256"],"RAW source identity")
            path=root/sample["name"];path.write_bytes(source)
            with rawpy.imread(str(path)) as reference:
                raw=np.array(reference.raw_image,dtype="<u2",order="C",copy=True)
                dimensions=reference.sizes
                expected=(dimensions.raw_width,dimensions.raw_height,dimensions.left_margin,
                          dimensions.top_margin,dimensions.width,dimensions.height)
                require(raw.ndim==2 and tuple(raw.shape)==(expected[1],expected[0]),"RAW oracle geometry")
            command=(cli,"image-native-raw-jsonl-appcontainer",workspace,worker,
                     worker.stat().st_size,worker_sha,path)
            rows=[json.loads(line) for line in run(*command).splitlines()]
            meta,footer=rows[0],rows[-1]
            require(meta["kind"]=="raw_metadata" and footer["kind"]=="footer" and footer["complete"] and
                    footer["source_sha256"]==digest and footer["native_bytes"]==raw.nbytes and
                    footer["sensor_unpack"]=="full_sensor","RAW completion evidence")
            require(tuple(meta[x] for x in ("width","height","left_margin","top_margin","active_width","active_height"))
                    ==expected and meta["bits"]==16 and meta["sample_format"]==1 and meta["finite"]==raw.size
                    and meta["nonfinite"]==0,"RAW native sample geometry")
            at=0
            for block in rows[1:-1]:
                n=block["rows"]
                require(block["kind"]=="raw_block" and block["first_row"]==at and n>0 and at+n<=raw.shape[0],
                        "RAW block coverage")
                values=raw[at:at+n].tobytes(order="C")
                require(block["bytes"]==len(values) and block["sha256"]==hashlib.sha256(values).hexdigest(),
                        "RAW original sensor sample hash mismatch")
                at+=n
            require(at==raw.shape[0] and meta["min"]==int(raw.min()) and meta["max"]==int(raw.max()),
                    "RAW sensor sample range mismatch")
            require(path.read_bytes()==source,"RAW source changed")
            path.write_bytes(source[:128]);run(*command,good=False)
            reports.append({"name":sample["name"],"sha256":digest,"sensor_sha256":hashlib.sha256(raw.tobytes()).hexdigest(),
                            "metadata":meta,"blocks":len(rows)-2})
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps({"passed":True,"worker_sha256":worker_sha,"rawpy":rawpy.__version__,
        "reference_libraw":list(rawpy.libraw_version),"oracle_scope":"cross_build_not_independent_codec",
        "license":manifest["license"],"samples":reports},indent=2)+"\n",encoding="utf-8")
    print(json.dumps({"passed":True,"samples":len(reports)}))


if __name__=="__main__":
    main()
