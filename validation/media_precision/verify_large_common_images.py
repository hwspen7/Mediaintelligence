"""Check actual full-resolution normal image entry, not a specialized command."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path
from PIL import Image


def run(*command,good=True):
    p=subprocess.run(list(map(str,command)),capture_output=True,timeout=300)
    if good and p.returncode:
        raise RuntimeError(f"RGB decode failed: {p.stderr[-2000:]!r}")
    if not good and (p.returncode==0 or p.stdout):
        raise RuntimeError("Invalid image emitted evidence")
    return p.stdout


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","worker","output"):
        p.add_argument("--"+name,type=Path,required=True)
    a=p.parse_args()
    cli,worker=a.cli.resolve(strict=True),a.worker.resolve(strict=True)
    digest=hashlib.sha256(worker.read_bytes()).hexdigest()
    cases=[]
    with tempfile.TemporaryDirectory(prefix="large-common-image-") as d:
        root=Path(d);workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        w,h=4200,3000
        image=Image.new("RGB",(w,h),(24,80,160))
        image.paste((190,42,12),(2100,0,w,h))
        image.paste((60,150,75),(0,1500,2100,h))
        for ext in ("png","jpg"):
            path=root/f"large.{ext}"
            image.save(path,**({"quality":100,"subsampling":0} if ext=="jpg" else {"compress_level":0}))
            if ext=="png" and path.stat().st_size<=32*1024*1024:
                raise RuntimeError("PNG source must exceed the legacy 32 MiB source mapping")
            command=(cli,"image-rgb-appcontainer",workspace,worker,worker.stat().st_size,digest,path)
            header,rgb=run(*command).split(b"\n",1)
            meta=json.loads(header)
            with Image.open(path) as reference:
                expected=reference.convert("RGB").tobytes()
            if (meta["width"],meta["height"])!=(w,h) or len(rgb)!=w*h*3 or len(rgb)<=32*1024*1024:
                raise RuntimeError("Full-resolution output was lost")
            error=max(abs(x-y) for x,y in zip(rgb,expected))
            if error>(3 if ext=="jpg" else 0):
                raise RuntimeError("Large image pixel oracle")
            cases.append({"format":ext,"pixels":w*h,"encoded_bytes":path.stat().st_size,
                          "rgb_bytes":len(rgb),"max_error":error})
            path.write_bytes(path.read_bytes()[:64]);run(*command,good=False)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with a.output.open("x",encoding="utf-8") as stream:
        json.dump({"passed":True,"worker_sha256":digest,"cases":cases},stream,indent=2)
    print(json.dumps(cases))


if __name__=="__main__":
    main()
