"""Full-resolution professional static codecs through ordinary RGB/ICC/quality entry."""
import argparse
import hashlib
import json
import random
import subprocess
import tempfile
from pathlib import Path
from PIL import Image, ImageCms


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def run(*command, good=True):
    p = subprocess.run(list(map(str, command)), capture_output=True, timeout=600)
    if good:
        require(p.returncode == 0, f"Large professional still failed: {p.stderr[-4000:]!r}")
    else:
        require(p.returncode != 0 and not p.stdout, "Malformed professional image emitted evidence")
    return p.stdout


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("cli", "worker", "cjxl", "output"):
        parser.add_argument("--" + key, type=Path, required=True)
    a = parser.parse_args()
    require(not a.output.exists(), "Existing professional large image evidence")
    cli, worker, cjxl = [x.resolve(strict=True) for x in (a.cli, a.worker, a.cjxl)]
    worker_sha = digest(worker.read_bytes())
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    cases = []
    with tempfile.TemporaryDirectory(prefix="large-professional-stills-") as tmp:
        root = Path(tmp)
        workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        def verify(path, expected, w, h, tolerance, managed, quality):
            source = path.read_bytes()
            common = (workspace, worker, worker.stat().st_size, worker_sha, path)
            for mode in (["image-rgb-appcontainer", "image-color-managed-rgb-appcontainer"] if managed
                         else ["image-rgb-appcontainer"]):
                header, rgb = run(cli, mode, *common).split(b"\n", 1)
                info = json.loads(header)
                require((info["width"], info["height"]) == (w, h) and
                        len(rgb) == w*h*3 and len(rgb) > 32*1024*1024 and
                        info["source_sha256"] == digest(source), "Large professional geometry or source identity")
                error = 0 if rgb == expected else max(abs(x-y) for x,y in zip(rgb,expected))
                require(error <= tolerance, f"{path.name} {mode} pixel oracle: {error}")
                cases.append({"file":path.name,"mode":mode,"pixels":w*h,"encoded_bytes":len(source),
                              "rgb_bytes":len(rgb),"max_channel_error":error,"sha256":digest(source)})
                del rgb
            if quality:
                info = json.loads(run(cli,"image-quality-appcontainer",*common))
                require(info["complete"] and info["source_sha256"]==digest(source) and
                        info["quality"]["sampled_pixels"]==w*h,"Professional full-resolution quality coverage")
            require(path.read_bytes()==source,"Professional source mutated")
            path.write_bytes(source[:len(source)//2])
            run(cli,"image-rgb-appcontainer",*common,good=False)
            path.unlink()
        # 24 MP and 48 MP exercise well beyond typical mobile resolution.
        for w,h in ((6000,4000),(8000,6000)):
            image=Image.new("RGB",(w,h),(48,48,48))
            image.paste((120,120,120),(w//2,0,w,h))
            image.paste((200,200,200),(0,h//2,w//2,h))
            expected=image.tobytes()
            png=root/"fixture.png"
            image.save(png,icc_profile=profile)
            jxl=root/f"{w}x{h}.jxl"
            run(cjxl,png,jxl,"--distance=0","--effort=3")
            verify(jxl,expected,w,h,2,True,True)
            avif=root/f"{w}x{h}.avif"
            image.save(avif,format="AVIF",quality=100,subsampling="4:4:4",speed=8,icc_profile=profile)
            verify(avif,expected,w,h,5,True,True)
            png.unlink()
            del image,expected
        # High entropy, actual encoded lossless JXL >32 MiB, not padding.
        w,h=4200,3000
        expected=random.Random(971).randbytes(w*h*3)
        png=root/"noise.png"
        Image.frombytes("RGB",(w,h),expected).save(png,icc_profile=profile,compress_level=0)
        jxl=root/"entropy.jxl"
        run(cjxl,png,jxl,"--distance=0","--effort=3")
        require(jxl.stat().st_size>32*1024*1024,"High entropy JXL must cross encoded IPC limit")
        verify(jxl,expected,w,h,0,False,False)
    a.output.parent.mkdir(parents=True,exist_ok=True)
    with a.output.open("x",encoding="utf-8") as stream:
        json.dump({"passed":True,"worker_sha256":worker_sha,"cases":cases},stream,indent=2)
    print(json.dumps({"passed":True,"cases":len(cases)}))


if __name__=="__main__":
    main()
