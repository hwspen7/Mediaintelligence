"""Check actual full-resolution normal image entry, not a specialized command."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path
from PIL import Image, ImageCms


def run(*command,good=True):
    p=subprocess.run(list(map(str,command)),capture_output=True,timeout=600)
    if good and p.returncode:
        raise RuntimeError(f"RGB decode failed: {p.stderr[-2000:]!r}")
    if not good and (p.returncode==0 or p.stdout):
        raise RuntimeError(f"Invalid image emitted evidence: {command[-1]} (exit={p.returncode}, stdout={len(p.stdout)})")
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
        profile=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        for ext in ("png","jpg","bmp","webp","gif"):
            path=root/f"large.{ext}"
            options={"quality":100,"subsampling":0,"icc_profile":profile} if ext=="jpg" else {"compress_level":0,"icc_profile":profile} if ext=="png" else {"lossless":True} if ext=="webp" else {}
            image.save(path,**options)
            if ext in ("png","bmp") and path.stat().st_size<=32*1024*1024:
                raise RuntimeError("Encoded source must exceed legacy IPC")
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
            if ext in ("png","jpg"):
                managed=(cli,"image-color-managed-rgb-appcontainer",*command[2:])
                mh,mrgb=run(*managed).split(b"\n",1)
                if (json.loads(mh)["width"],json.loads(mh)["height"])!=(w,h) or len(mrgb)!=w*h*3:
                    raise RuntimeError("Large managed raster geometry")
                if max(abs(x-y) for x,y in zip(mrgb,expected))>(4 if ext=="jpg" else 2):
                    raise RuntimeError("Large managed raster pixels")
            quality=json.loads(run(cli,"image-quality-appcontainer",*command[2:]))
            if (quality["width"],quality["height"])!=(w,h) or quality["quality"]["sampled_pixels"]!=w*h:
                raise RuntimeError("Full-resolution quality coverage")
            source=path.read_bytes()
            path.write_bytes(source[:64]);run(*command,good=False)
            path.write_bytes(source)
        # A full-reference comparison must no longer fail at the old limit.
        reference=json.loads(run(cli,"image-reference-quality-appcontainer",workspace,worker,worker.stat().st_size,digest,
                                 root/"large.png",root/"large.bmp"))
        if reference["mse"]!=0 or abs(reference["ssim"]-1)>1e-10:
            raise RuntimeError("Large identical reference quality oracle")
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with a.output.open("x",encoding="utf-8") as stream:
        json.dump({"passed":True,"worker_sha256":digest,"cases":cases},stream,indent=2)
    print(json.dumps(cases))


if __name__=="__main__":
    main()
