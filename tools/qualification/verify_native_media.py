"""Windows CPU native decoder qualification on disposable, generated fixtures.

Requires an explicitly supplied FFmpeg executable with libx264. No real media
is read or modified. The reference encoder is not the production decoder.
Run the restricted and appcontainer profiles separately; neither falls back.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import time


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def run(args, *, expected_failure=False, timeout=300):
    result = subprocess.run([str(a) for a in args], capture_output=True,
                            text=True, encoding="utf-8", errors="replace",
                            timeout=timeout, check=False)
    if (result.returncode != 0) != expected_failure:
        raise RuntimeError(f"Unexpected return code {result.returncode}: "
                           f"{args[0]} {args[1]}\n{result.stderr[-4000:]}")
    return result.stdout


def require(condition, description):
    if not condition:
        raise RuntimeError(description)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True)
    parser.add_argument("--image-worker", type=Path, required=True)
    parser.add_argument("--video-worker", type=Path, required=True)
    parser.add_argument("--ffmpeg", type=Path, required=True)
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--isolation", choices=("restricted", "appcontainer"), required=True)
    args = parser.parse_args()
    if os.name != "nt":
        parser.error("This qualification requires native Windows")
    cli, image_worker, video_worker, ffmpeg, scratch = (
        p.resolve(strict=True) for p in
        (args.cli, args.image_worker, args.video_worker, args.ffmpeg, args.scratch))
    output = args.output.resolve()
    require(scratch.is_dir(), "Scratch directory required")
    require(not output.exists(), "Evidence output already exists")
    suffix = "-appcontainer" if args.isolation == "appcontainer" else ""
    report = {"isolation": args.isolation, "artifacts": {
        "cli": digest(cli), "image_worker": digest(image_worker),
        "video_worker": digest(video_worker), "ffmpeg": digest(ffmpeg)},
        "cases": {}, "passed": False}
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="native-media-", dir=scratch) as temp:
        root = Path(temp)
        workspace = root / "workspace"
        fixtures = root / "fixtures"
        fixtures.mkdir()
        run([cli, "workspace-init", workspace])
        original, scaled, negative, short, broken = [
            fixtures / name for name in ("original.mp4", "scaled.mp4", "black.mp4",
                                         "short.mp4", "broken.mp4")]
        png, jpeg, bad_image = [fixtures / name for name in ("frame.png", "frame.jpg", "bad.png")]

        def encode(*options):
            run([ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-n", *options])

        encoder = ["-an", "-c:v", "libx264", "-pix_fmt", "yuv420p",
                   "-preset", "fast", "-crf", "17", "-threads", "1"]
        encode("-f", "lavfi", "-i", "testsrc2=size=320x240:rate=10:duration=12",
               *encoder, original)
        encode("-i", original, "-vf", "scale=160:120", *encoder, scaled)
        encode("-f", "lavfi", "-i", "color=black:size=320x240:rate=10:duration=12",
               *encoder, negative)
        encode("-i", original, "-t", "2", *encoder, short)
        broken.write_bytes(b"\x00\x00\x00\x18ftypisom" + b"\x00" * 12)
        encode("-i", original, "-frames:v", "1", "-threads", "1", png)
        encode("-i", png, "-frames:v", "1", "-q:v", "2", "-threads", "1", jpeg)
        bad_image.write_bytes(b"\x89PNG\r\n\x1a\n")
        before = {p.name: digest(p) for p in fixtures.iterdir()}

        def compare(kind, worker, left, right, fail=False):
            return run([cli, kind + "-compare" + suffix, workspace, worker,
                        worker.stat().st_size, digest(worker), left, right],
                       expected_failure=fail, timeout=600)

        def image(left, right):
            tokens = compare("image", image_worker, left, right).split()
            require(len(tokens) == 6, "Unexpected image result")
            score = float(tokens[0])
            require(math.isfinite(score) and 0 <= score <= 1, "Invalid image score")
            return score, int(tokens[4]), int(tokens[5])

        score, _, _ = image(png, png)
        require(score == 1, "PNG self match failed")
        score, _, _ = image(jpeg, jpeg)
        require(score == 1, "JPEG self match failed")
        score, hit1, hit2 = image(png, jpeg)
        require(score >= .97 and hit1 == 1 and hit2 == 1,
                "Lossy transform or feature-cache oracle failed")
        report["cases"]["image_cross_codec"] = {"score": score, "cache_hits": [hit1, hit2]}
        print("image_cross_codec:", json.dumps(report["cases"]["image_cross_codec"]), flush=True)
        compare("image", image_worker, bad_image, png, True)
        require(image(png, png)[0] == 1, "Image worker recovery failed")
        report["cases"]["image_recovery"] = True

        def video(left, right):
            data = json.loads(compare("video", video_worker, left, right))
            for key in ("mean_similarity", "left_coverage", "right_coverage"):
                require(math.isfinite(data[key]) and 0 <= data[key] <= 1, "Invalid video score")
            return data

        identical = video(original, original)
        print("video_self:", json.dumps(identical, allow_nan=False), flush=True)
        require(identical["dense_frames"] == 12 and identical["coarse_frames"] == 3
                and identical["left_coverage"] == identical["right_coverage"] == 1
                and identical["mean_similarity"] == 1,
                "Video self oracle failed: " + json.dumps(identical, allow_nan=False))
        scaled_self = video(scaled, scaled)
        print("video_scaled_self:", json.dumps(scaled_self, allow_nan=False), flush=True)
        require(scaled_self == identical, "Scaled video self/timeline oracle failed")
        report["cases"]["video_scaled_self"] = scaled_self
        resized = video(original, scaled)
        print("video_transform:", json.dumps(resized, allow_nan=False), flush=True)
        require(resized["dense_frames"] >= 10 and resized["mean_similarity"] >= .97,
                "Video resize/re-encode oracle failed")
        unrelated = video(original, negative)
        print("video_negative:", json.dumps(unrelated, allow_nan=False), flush=True)
        require(unrelated["dense_frames"] == 0, "Unrelated video accepted as a match")
        short_result = video(original, short)
        print("video_short:", json.dumps(short_result, allow_nan=False), flush=True)
        require(short_result["right_samples"] == 2 and short_result["dense_frames"] == 0,
                "Insufficient short-video evidence was not rejected")
        compare("video", video_worker, broken, original, True)
        recovered = video(original, original)
        print("video_recovery:", json.dumps(recovered, allow_nan=False), flush=True)
        require(recovered == identical, "Video worker recovery failed")
        report["cases"].update(video_self=identical, video_transform=resized,
                               video_negative=unrelated, video_short=short_result,
                               video_recovery=True)
        require(before == {p.name: digest(p) for p in fixtures.iterdir()}, "Fixture media changed")
        require(report["artifacts"] == {
            "cli": digest(cli), "image_worker": digest(image_worker),
            "video_worker": digest(video_worker), "ffmpeg": digest(ffmpeg)},
            "Executable artifact changed during test")
        report["fixture_sha256"] = before
        report["ffmpeg_version"] = run([ffmpeg, "-version"]).splitlines()[0]
    report["elapsed_seconds"] = time.monotonic() - started
    report["passed"] = True
    with output.open("x", encoding="utf-8") as stream:
        json.dump(report, stream, indent=2, allow_nan=False)
    print(json.dumps(report, allow_nan=False))


if __name__ == "__main__":
    main()
