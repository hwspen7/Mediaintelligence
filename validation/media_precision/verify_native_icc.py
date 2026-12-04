"""Independent sRGB profile and EXIF orientation tests for isolated WIC."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path
from PIL import Image, ImageCms, ImageOps


def run(*args, good=True):
    p = subprocess.run(list(map(str, args)), capture_output=True, timeout=180)
    if good:
        if p.returncode:
            raise RuntimeError(f"ICC decode failed: {p.stderr[-2000:]!r}")
    elif p.returncode == 0 or p.stdout:
        raise RuntimeError("Invalid color input produced evidence")
    return p.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("cli", "worker", "output"):
        p.add_argument("--" + key, type=Path, required=True)
    a = p.parse_args()
    if a.output.exists():
        raise RuntimeError("Evidence already exists")
    cli, worker = a.cli.resolve(strict=True), a.worker.resolve(strict=True)
    worker_hash = hashlib.sha256(worker.read_bytes()).hexdigest()
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
    cases = []
    with tempfile.TemporaryDirectory(prefix="media-icc-") as d:
        root = Path(d); workspace = root / "workspace"
        run(cli, "workspace-init", workspace)
        image = Image.new("RGB", (64, 32), (20, 90, 200))
        for y in range(32):
            for x in range(32, 64):
                image.putpixel((x,y), (220, 40, 10))
        path = root / "profile.png"
        image.save(path, icc_profile=profile)
        for source, reference in [(path, image)]:
            command = (cli, "image-color-managed-rgb-appcontainer", workspace, worker,
                       worker.stat().st_size, worker_hash, source)
            header, rgb = run(*command).split(b"\n", 1)
            meta = json.loads(header)
            if (meta["width"],meta["height"]) != reference.size or len(rgb) != len(reference.tobytes()):
                raise RuntimeError("ICC geometry mismatch")
            error = max(abs(x-y) for x,y in zip(rgb,reference.tobytes()))
            if error > 3 or meta["encoding"] != "icc_managed_srgb8_white":
                raise RuntimeError(f"sRGB identity oracle error: {error}")
            cases.append({"file": source.name, "max_channel_error": error})
        # Explicit ICC must participate in ordinary quality, not only export.
        path = root / "alpha.png"
        Image.new("RGBA",(64,32),(0,0,0,128)).save(path,icc_profile=profile)
        common=(workspace,worker,worker.stat().st_size,worker_hash,path)
        quality=json.loads(run(cli,"image-quality-appcontainer",*common))
        expected=1.055*(1-128/255)**(1/2.4)-.055
        if not quality["color_managed"] or quality["sample_domain"]!="icc_srgb_prequantization" or abs(quality["quality"]["mean_luma"]-expected)>.005:
            raise RuntimeError("Ordinary ICC alpha must composite in linear light")
        alpha=quality["alpha_evidence"]
        if alpha["pixels"]!=64*32 or alpha["partial"]!=64*32 or abs(alpha["mean"]-128/255)>1e-5:
            raise RuntimeError("Decoded alpha evidence mismatch")
        cases.append({"file":path.name,"linear_alpha_mean":quality["quality"]["mean_luma"],"alpha":alpha})
        # A preview must use the same managed review policy as quality,
        # including linear-light alpha compositing, not an unmanaged RGB8 path.
        preview=json.loads(run(cli,"image-preview-appcontainer",*common))
        expected_code=round(expected*255)
        preview_rgb=bytes.fromhex(preview["rgb_hex"])
        if preview["sample_domain"]!="icc_srgb_prequantization" or len(preview_rgb)!=64*32*3 or any(abs(v-expected_code)>1 for v in preview_rgb):
            raise RuntimeError("Managed preview and quality diverged")
        cases.append({"file":path.name,"preview_domain":preview["sample_domain"]})
        # WebP with ICC must use the same prequantization and alpha contract.
        webp=root/"alpha.webp"
        Image.new("RGBA",(64,32),(0,0,0,128)).save(webp,lossless=True,icc_profile=profile)
        webp_common=(workspace,worker,worker.stat().st_size,worker_hash,webp)
        webp_quality=json.loads(run(cli,"image-quality-appcontainer",*webp_common))
        header,pixels=run(cli,"image-color-managed-rgb-appcontainer",*webp_common).split(b"\n",1)
        meta=json.loads(header)
        if not webp_quality["color_managed"] or webp_quality["sample_domain"]!="icc_srgb_prequantization" or meta["sample_domain"]!=webp_quality["sample_domain"]:
            raise RuntimeError("WebP managed color contract")
        if len(pixels)!=64*32*3 or any(abs(v-expected_code)>1 for v in pixels) or abs(webp_quality["alpha_evidence"]["mean"]-128/255)>1e-5:
            raise RuntimeError("WebP managed alpha numeric oracle")
        untagged=root/"untagged.webp"
        Image.new("RGB",(64,32),(100,100,100)).save(untagged,lossless=True)
        untagged_common=(workspace,worker,worker.stat().st_size,worker_hash,untagged)
        untagged_quality=json.loads(run(cli,"image-quality-appcontainer",*untagged_common))
        if untagged_quality["color_managed"] or untagged_quality["sample_domain"]!="assumed_srgb_prequantization":
            raise RuntimeError("Untagged WebP must disclose assumption")
        run(cli,"image-color-managed-rgb-appcontainer",*untagged_common,good=False)
        cases.append({"file":webp.name,"managed_alpha":True,"untagged_rejected_in_explicit_mode":True})
        # Two independent TIFF pages must retain page identity and ICC policy.
        path = root / "multipage.tiff"
        a_page=Image.new("RGB",(32,24),(64,64,64))
        b_page=Image.new("RGB",(32,24),(160,160,160))
        a_page.info["icc_profile"]=profile
        b_page.info["icc_profile"]=profile
        a_page.save(path,save_all=True,append_images=[b_page],icc_profile=profile,compression="raw")
        with Image.open(path) as fixture:
            if fixture.n_frames!=2:
                raise RuntimeError("TIFF fixture page count")
            for index in range(fixture.n_frames):
                fixture.seek(index)
                if fixture.tag_v2.get(34675)!=profile:
                    raise RuntimeError(f"TIFF fixture page {index} missing exact ICC tag")
        print("Multipage TIFF: independently verified both embedded ICC tags",flush=True)
        quality=json.loads(run(cli,"image-quality-appcontainer",workspace,worker,worker.stat().st_size,worker_hash,path))
        if not quality["complete"] or quality["quality_scope"]!="all_sequence_frames" or len(quality["frames"])!=2:
            raise RuntimeError("Multipage TIFF managed coverage")
        for index,(f,value) in enumerate(zip(quality["frames"],(64,160))):
            actual=f["white_background"]["mean_luma"]
            print(f"TIFF page {index}: domain={f['color_domain']} mean={actual:.9f} expected={value/255:.9f}",flush=True)
            if f["color_domain"]!=2 or abs(actual-value/255)>.005:
                raise RuntimeError(f"Multipage TIFF ICC numeric oracle: page={index}, domain={f['color_domain']}, actual={actual}, expected={value/255}")
        cases.append({"file":path.name,"managed_pages":2})
        # Untagged APNG preserves an explicit assumption rather than claiming ICC.
        path=root/"alpha-animation.png"
        frames=[Image.new("RGBA",(32,24),(0,0,0,128)),Image.new("RGBA",(32,24),(128,128,128,255))]
        frames[0].save(path,save_all=True,append_images=frames[1:],duration=[100,200],loop=0,blend=[0,0],disposal=[0,0])
        quality=json.loads(run(cli,"image-quality-appcontainer",workspace,worker,worker.stat().st_size,worker_hash,path))
        if not quality["complete"] or len(quality["frames"])!=2:
            raise RuntimeError("Managed APNG coverage")
        for f,value in zip(quality["frames"],(expected,128/255)):
            if f["color_domain"]!=1 or abs(f["white_background"]["mean_luma"]-value)>.005:
                raise RuntimeError("APNG alpha or source assumption oracle")
        cases.append({"file":path.name,"managed_frames":2})
        path = root / "orientation.jpg"
        exif = Image.Exif();exif[274] = 6
        image.save(path, quality=100, subsampling=0, icc_profile=profile, exif=exif)
        with Image.open(path) as opened:
            reference = ImageOps.exif_transpose(opened).convert("RGB")
        command = (cli, "image-color-managed-rgb-appcontainer", workspace, worker,
                   worker.stat().st_size, worker_hash, path)
        header,rgb = run(*command).split(b"\n",1);meta=json.loads(header)
        if (meta["width"],meta["height"]) != (32,64) or len(rgb) != len(reference.tobytes()):
            raise RuntimeError("EXIF orientation mismatch")
        error = max(abs(x-y) for x,y in zip(rgb,reference.tobytes()))
        if error > 5:
            raise RuntimeError(f"Oriented ICC JPEG oracle error: {error}")
        cases.append({"file":path.name,"max_channel_error":error})
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps({"passed":True,"worker_sha256":worker_hash,"cases":cases},
        indent=2)+"\n",encoding="utf-8")
    print("ICC sRGB and EXIF orientation passed")


if __name__ == "__main__":
    main()
