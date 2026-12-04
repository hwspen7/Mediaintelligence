"""Cold/warm desktop thumbnail qualification with a real isolated WebP oracle."""
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time

from PIL import Image, ImageCms


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def pixels(report, color, geometry=None):
    w, h = report["width"], report["height"]
    require(1 <= w <= 192 and 1 <= h <= 192, "Invalid thumbnail dimensions")
    if geometry:
        require((w, h) == geometry, f"Thumbnail geometry: {w, h}")
    rgb = bytes.fromhex(report["rgb_hex"])
    require(len(rgb) == w * h * 3, "Invalid thumbnail raster extent")
    require(all(abs(value - color[i % 3]) <= 5 for i, value in enumerate(rgb)),
            "Thumbnail pixel oracle")


def run_batch(desktop, sources, env, colors, lanes):
    groups = [sources[i::lanes] for i in range(lanes)]
    started = time.perf_counter()

    def run(group):
        request = b"".join((json.dumps({
            "source": str(source), "kind": "image", "bin": str(desktop.parent)
        }) + "\n").encode("utf-8") for source in group)
        proc = subprocess.run([str(desktop), "--library-thumbnail-server"],
                              input=request, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, env=env, timeout=180)
        require(proc.returncode == 0, f"Thumbnail helper exit: {proc.stderr[-2000:]!r}")
        records = [json.loads(line) for line in proc.stdout.splitlines()]
        require(len(records) == len(group), "Missing or duplicate helper responses")
        for source, report in zip(group, records):
            pixels(report, colors[source])
        return dict(zip(group, records))

    with concurrent.futures.ThreadPoolExecutor(max_workers=lanes) as pool:
        result = {}
        for records in pool.map(run, groups):
            result.update(records)
    return result, time.perf_counter() - started


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--desktop", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--workspace-parent", type=Path, required=True)
    p.add_argument("--count", type=int, default=32)
    p.add_argument("--lanes", type=int, default=4)
    a = p.parse_args()
    require(1 <= a.lanes <= 6 and 1 <= a.count <= 64 * a.lanes, "Invalid batch configuration")
    desktop = a.desktop.resolve(strict=True)
    cli = desktop.with_name("media_cli.exe")
    worker = desktop.with_name("media_bmp_worker.exe")
    require(cli.is_file() and worker.is_file(), "Native runtime missing")
    with tempfile.TemporaryDirectory(prefix="thumbnail-pipeline-", dir=a.workspace_parent) as directory:
        root = Path(directory)
        library = root / "library"
        library.mkdir()
        preview = root / "preview"
        preview.mkdir()
        cache = root / "cache"
        cache.mkdir()
        env = os.environ.copy()
        env.update(QT_QPA_PLATFORM="offscreen", MEDIA_DESKTOP_PREVIEW_PARENT=str(preview),
                   MEDIA_DESKTOP_THUMBNAIL_CACHE=str(cache))
        sources, colors = [], {}
        for i in range(a.count):
            source = library / f"fixture-{i:03d}.webp"
            color = (20 + i % 80, 90 + i % 90, 160 - i % 80)
            Image.new("RGB", (1600, 1000), color).save(source, lossless=True)
            sources.append(source)
            colors[source] = color
        original = {source: sha(source) for source in sources}
        workspace = preview / "MediaIntelligence-Preview"
        proc = subprocess.run([str(cli), "workspace-init", str(workspace)],
                              capture_output=True, timeout=30)
        require(proc.returncode == 0, f"Workspace initialization: {proc.stderr!r}")
        common = [str(workspace), str(worker), str(worker.stat().st_size), sha(worker)]
        direct = subprocess.run([str(cli), "image-thumbnail-appcontainer", *common, str(sources[0])],
                                capture_output=True, timeout=30)
        require(direct.returncode == 0, f"Scaled native WebP: {direct.stderr!r}")
        report = json.loads(direct.stdout)
        require(report["sample_domain"] == "scaled_assumed_srgb_display" and
                report["source_sha256"] == original[sources[0]] and report["review_only"],
                "Scaled native WebP identity or sample domain")
        pixels(report, colors[sources[0]], (192, 120))
        native_formats = {}
        for suffix, fmt in (("jpg", "JPEG"), ("png", "PNG"), ("bmp", "BMP"), ("tiff", "TIFF")):
            source = library / ("scaled." + suffix)
            color = (24, 80, 160)
            Image.new("RGB", (640, 400), color).save(source, format=fmt)
            result = subprocess.run([str(cli), "image-thumbnail-appcontainer", *common, str(source)],
                                    capture_output=True, timeout=30)
            require(result.returncode == 0, f"Scaled {fmt}: {result.stderr!r}")
            record = json.loads(result.stdout)
            require(record["source_sha256"] == sha(source), f"Scaled {fmt} identity")
            pixels(record, color, (192, 120))
            native_formats[fmt] = True
        # Reuse the trusted broker, including after a rejected request.
        # Each successful request still launches a fresh isolated decoder.
        broker_sources = [sources[0], library / "scaled.png", library / "missing.webp", sources[-1]]
        modes = ["scaled", "stream", "scaled", "stream"]
        request = b"".join((mode + " " + str(source).encode("utf-8").hex() + "\n").encode("ascii")
                           for mode, source in zip(modes, broker_sources))
        broker = subprocess.run([str(cli), "thumbnail-broker", *common, "image"],
                                input=request, capture_output=True, timeout=90)
        require(broker.returncode == 0, f"Native broker exit: {broker.stderr!r}")
        replies = [json.loads(line) for line in broker.stdout.splitlines()]
        require(len(replies) == 4 and replies[2] == {}, "Native broker failure isolation")
        for i, color in ((0, colors[sources[0]]), (1, (24, 80, 160)), (3, colors[sources[-1]])):
            require(replies[i]["source_sha256"] == sha(broker_sources[i]), "Native broker source binding")
            pixels(replies[i], color, (192, 120))
        require(replies[1]["sample_domain"] == "streamed_display_projection" and
                replies[3]["sample_domain"] == "streamed_display_projection", "Native stream projection domain")
        tagged = library / "tagged.webp"
        profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        Image.new("RGB", (96, 64), (24, 80, 160)).save(tagged, lossless=True, icc_profile=profile)
        alpha = library / "alpha.webp"
        Image.new("RGBA", (96, 64), (24, 80, 160, 128)).save(alpha, lossless=True)
        for source in (tagged, alpha):
            rejected = subprocess.run([str(cli), "image-thumbnail-appcontainer", *common, str(source)],
                                      capture_output=True, timeout=30)
            require(rejected.returncode != 0, "Fast path accepted a non-eligible color source")
        cold, cold_seconds = run_batch(desktop, sources, env, colors, a.lanes)
        cache_root = cache / "thumbnail-display"
        entries = {file.name: file.stat().st_mtime_ns for file in cache_root.glob("*.json")}
        require(len(entries) == a.count, "Missing persistent thumbnails")
        warm, warm_seconds = run_batch(desktop, sources, env, colors, a.lanes)
        require(cold == warm, "Warm cache pixel evidence mismatch")
        require(entries == {file.name: file.stat().st_mtime_ns for file in cache_root.glob("*.json")},
                "Warm cache regenerated entries")
        require(all(sha(source) == original[source] for source in sources), "Source changed")
        changed = sources[0]
        colors[changed] = (190, 32, 60)
        # Make the metadata change unambiguous even on coarse timestamp filesystems.
        before = changed.stat()
        Image.new("RGB", (1600, 1000), colors[changed]).save(changed, lossless=True)
        os.utime(changed, ns=(before.st_atime_ns, before.st_mtime_ns + 3_000_000_000))
        fresh, _ = run_batch(desktop, [changed], env, colors, 1)
        require(fresh[changed] != cold[changed], "Changed source reused stale display preview")
        summary = {
            "passed": True, "count": a.count, "lanes": a.lanes,
            "cold_seconds": cold_seconds, "warm_seconds": warm_seconds,
            "cold_thumbnails_per_second": a.count / cold_seconds,
            "warm_thumbnails_per_second": a.count / warm_seconds,
            "persistent_cache_hits_verified": a.count,
            "scaled_native_webp": True, "scaled_native_formats": native_formats,
            "native_broker_reuse_and_failure_recovery": True, "tagged_and_alpha_rejected_by_fast_path": True,
            "source_preserved": True, "source_change_invalidation": True,
            "desktop_sha256": sha(desktop), "worker_sha256": sha(worker),
        }
        a.output.parent.mkdir(parents=True, exist_ok=True)
        a.output.write_text(json.dumps(summary, indent=2), encoding="utf-8")
        print(json.dumps(summary))


if __name__ == "__main__":
    main()
