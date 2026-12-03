"""Test actual encoded AVIF/JXL pixels, ICC projection and failure behavior."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path
from PIL import Image, ImageCms


def require(condition,message):
    if not condition:
        raise RuntimeError(message)


def run(*command,good=True):
    p=subprocess.run(list(map(str,command)),capture_output=True,timeout=300)
    if good:
        require(p.returncode==0,f"Professional still failed: {p.stderr[-2000:]!r}")
    else:
        require(p.returncode!=0 and not p.stdout,"Invalid still emitted evidence")
    return p.stdout


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","worker","cjxl","output"):
        p.add_argument("--"+name,type=Path,required=True)
    a=p.parse_args()
    require(not a.output.exists(),"Existing still report")
    cli,worker,cjxl=[x.resolve(strict=True) for x in (a.cli,a.worker,a.cjxl)]
    worker_sha=hashlib.sha256(worker.read_bytes()).hexdigest()
    profile=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    w,h=64,48
    # Nonuniform grayscale avoids chroma subsampling errors; large stripes
    # expose geometry/transposition mistakes without relying on an encoder's
    # exact choice of RGB/YUV matrix rounding.
    image=Image.new("RGB",(w,h))
    for y in range(h):
        for x in range(w):
            v=32+32*(x//16)+16*(y//16)
            image.putpixel((x,y),(v,v,v))
    cases=[]
    with tempfile.TemporaryDirectory(prefix="professional-stills-") as directory:
        root=Path(directory);workspace=root/"workspace"
        run(cli,"workspace-init",workspace)
        png=root/"fixture.png";image.save(png,icc_profile=profile)
        jxl=root/"fixture.jxl"
        run(cjxl,png,jxl,"--distance=0","--effort=3")
        avif=root/"fixture.avif"
        image.save(avif,format="AVIF",quality=100,subsampling="4:4:4",icc_profile=profile)
        for path,threshold in ((jxl,2),(avif,5)):
            source=path.read_bytes()
            for mode in ("image-rgb-appcontainer","image-color-managed-rgb-appcontainer"):
                command=(cli,mode,workspace,worker,worker.stat().st_size,worker_sha,path)
                result=run(*command)
                header,rgb=result.split(b"\n",1)
                meta=json.loads(header)
                require((meta["width"],meta["height"])==(w,h) and len(rgb)==w*h*3 and
                        meta["source_sha256"]==hashlib.sha256(source).hexdigest(),"Still geometry or identity")
                error=max(abs(x-y) for x,y in zip(rgb,image.tobytes()))
                require(error<=threshold,f"{path.suffix} pixel oracle {mode}: max error {error}")
                require(run(*command)==result and path.read_bytes()==source,"Unstable still evidence")
                cases.append({"file":path.name,"mode":mode,"max_channel_error":error,
                              "source_sha256":meta["source_sha256"]})
                path.write_bytes(source[:len(source)//2])
                run(*command,good=False)
                path.write_bytes(source)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(json.dumps({"passed":True,"worker_sha256":worker_sha,"cases":cases},indent=2)+"\n",
                        encoding="utf-8")
    print(json.dumps({"passed":True,"cases":len(cases)}))


if __name__=="__main__":
    main()
