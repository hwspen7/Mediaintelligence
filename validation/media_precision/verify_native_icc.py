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
