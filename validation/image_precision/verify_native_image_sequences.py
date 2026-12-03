"""Independent pixel/timeline acceptance for the isolated sequence worker.

Generated fixtures are not a substitute for the real encoded corpus.
Only GIF, APNG, animated WebP and classic multipage TIFF are exercised.
"""
import argparse
import hashlib
import io
import json
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

from PIL import Image


def digest(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def run(*args, success=True):
    p = subprocess.run(list(map(str, args)), capture_output=True, timeout=180)
    if success:
        require(p.returncode == 0, f"Native sequence command failed: {p.stderr[-3000:]!r}")
    else:
        require(p.returncode != 0 and not p.stdout, "Invalid sequence was accepted or partial evidence escaped")
    return p.stdout


RED = (255, 0, 0, 255)
GREEN = (0, 255, 0, 255)
BLUE = (0, 0, 255, 255)
CLEAR = (0, 0, 0, 0)


def rgba16_hash(pixels):
    return digest(b"".join(struct.pack("<4H", *(channel * 257 for channel in p)) for p in pixels))


def png_chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))


def png_rows(w, h, pixel):
    return zlib.compress((b"\0" + bytes(pixel) * w) * h, 9)


def apng(hidden_default=False, wrong_sequence=False):
    u32 = lambda *v: struct.pack(">" + "I" * len(v), *v)
    frame = lambda seq, w, h, x, y, n, d, dispose, blend: png_chunk(
        b"fcTL", struct.pack(">IIIIIHHBB", seq, w, h, x, y, n, d, dispose, blend))
    head = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", u32(2, 2) + bytes([8, 6, 0, 0, 0]))
    end = png_chunk(b"IEND", b"")
    default = png_chunk(b"IDAT", png_rows(2, 2, RED))
    if hidden_default:
        return (head + png_chunk(b"acTL", u32(1, 0)) + default +
                frame(0, 1, 1, 1, 0, 3, 100, 0, 0) +
                png_chunk(b"fdAT", u32(1) + png_rows(1, 1, GREEN)) + end)
    return (head + png_chunk(b"acTL", u32(3, 2)) +
            frame(0, 2, 2, 0, 0, 7, 100, 0, 0) + default +
            frame(1, 1, 1, 1, 0, 3, 0, 2, 1) +
            png_chunk(b"fdAT", u32(99 if wrong_sequence else 2) + png_rows(1, 1, GREEN)) +
            frame(3, 1, 1, 0, 1, 11, 100, 0, 0) +
            png_chunk(b"fdAT", u32(4) + png_rows(1, 1, CLEAR)) + end)


def gif():
    return bytes([
        71,73,70,56,57,97,2,0,1,0,0x81,0,0,0,0,0,255,0,0,0,255,0,0,0,255,
        0x21,0xff,11,78,69,84,83,67,65,80,69,50,46,48,3,1,0,0,0,
        0x21,0xf9,4,5,7,0,0,0,0x2c,0,0,0,0,2,0,1,0,0,2,2,0x0c,0x53,0,
        0x21,0xf9,4,13,3,0,0,0,0x2c,1,0,0,0,1,0,1,0,0,2,2,0x54,1,0,
        0x21,0xf9,4,5,0,0,0,0,0x2c,1,0,0,0,1,0,1,0,0,2,2,0x44,1,0,0x3b])


def webp():
    frames = [Image.new("RGBA", (2, 2), p) for p in (RED, GREEN, BLUE)]
    out = io.BytesIO()
    frames[0].save(out, format="WEBP", save_all=True, append_images=frames[1:],
                   lossless=True, duration=[70, 30, 110], loop=2)
    return out.getvalue()


def tiff():
    pages = [Image.new("RGB", (2, 1), RED[:3]), Image.new("RGB", (1, 2), BLUE[:3])]
    out = io.BytesIO()
    pages[0].save(out, format="TIFF", save_all=True, append_images=pages[1:], compression="raw")
    return out.getvalue()


def expected(w, h, pixels, duration):
    return {"width": w, "height": h, "pixels": pixels, "duration": duration}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cli", "worker", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    a = parser.parse_args()
    require(not a.output.exists(), "Evidence output already exists")
    cli, worker = a.cli.resolve(strict=True), a.worker.resolve(strict=True)
    worker_hash, cli_hash = digest(worker.read_bytes()), digest(cli.read_bytes())
    cases = [
        ("timeline.gif", gif(), "GIF", "gif_repeats", 0, [
            expected(2, 1, [RED, RED], (7, 100)),
            expected(2, 1, [RED, GREEN], (3, 100)),
            expected(2, 1, [RED, RED], (0, 100))]),
        ("timeline.png", apng(), "APNG", "total_plays", 2, [
            expected(2, 2, [RED] * 4, (7, 100)),
            expected(2, 2, [RED, GREEN, RED, RED], (3, 100)),
            expected(2, 2, [RED, RED, CLEAR, RED], (11, 100))]),
        ("fallback.apng", apng(True), "APNG", "total_plays", 0, [
            expected(2, 2, [CLEAR, GREEN, CLEAR, CLEAR], (3, 100))]),
        ("timeline.webp", webp(), "WebP", "webp_loop", 2, [
            expected(2, 2, [RED] * 4, (70, 1000)),
            expected(2, 2, [GREEN] * 4, (30, 1000)),
            expected(2, 2, [BLUE] * 4, (110, 1000))]),
        ("pages.tiff", tiff(), "TIFF", "unspecified", 0, [
            expected(2, 1, [RED] * 2, None),
            expected(1, 2, [BLUE] * 2, None)])]
    report = {"schema": 1, "scope": "isolated_generated_sequence_oracles",
              "worker_sha256": worker_hash, "cli_sha256": cli_hash,
              "cases": [], "rejected": [], "passed": False}
    with tempfile.TemporaryDirectory(prefix="media-sequence-") as directory:
        base = Path(directory)
        workspace = base / "workspace"
        run(cli, "workspace-init", workspace)
        common = (workspace, worker, worker.stat().st_size, worker_hash)
        for name, encoded, codec, repeat, count, oracle in cases:
            source = base / name
            source.write_bytes(encoded)
            command = (cli, "image-sequence-jsonl-appcontainer", *common, source)
            records = [json.loads(line) for line in run(*command).splitlines()]
            require(len(records) == len(oracle) + 1, "Sequence evidence count")
            footer = records[-1]
            require(footer["kind"] == "footer" and footer["complete"] and footer["review_only"] and
                    footer["codec"] == codec and footer["frames"] == len(oracle) and
                    footer["repeat_model"] == repeat and footer["repeat_count"] == count and
                    footer["source_sha256"] == digest(encoded) and
                    footer["encoding"] == "straight_rgba16le_projection" and not footer["color_managed"],
                    "Sequence footer mismatch")
            if codec == "TIFF":
                require(footer["sequence_kind"] == "page" and not footer["width"] and not footer["height"],
                        "TIFF must not have an animation canvas")
            else:
                require(footer["sequence_kind"] == "animation" and
                        (footer["width"], footer["height"]) == (oracle[0]["width"], oracle[0]["height"]),
                        "Animation canvas mismatch")
            if codec == "APNG":
                require(footer["flags"] == (0 if name == "fallback.apng" else 1), "APNG default policy")
            for index, (actual, reference) in enumerate(zip(records[:-1], oracle)):
                duration = reference["duration"]
                duration = None if duration is None else {"numerator": duration[0], "denominator": duration[1]}
                require(actual["index"] == index and actual["kind"] == footer["sequence_kind"] and
                        actual["width"] == reference["width"] and actual["height"] == reference["height"] and
                        actual["duration"] == duration and actual["bytes"] == len(reference["pixels"]) * 8 and
                        actual["rgba16le_sha256"] == rgba16_hash(reference["pixels"]),
                        f"Frame pixel/timing oracle mismatch: {name} #{index}")
            require(source.read_bytes() == encoded, "Sequence source changed")
            require([json.loads(line) for line in run(*command).splitlines()] == records,
                    "Repeated sequence evidence changed")
            quality_command = (cli, "image-sequence-analysis-jsonl-appcontainer", *common, source)
            quality = [json.loads(line) for line in run(*quality_command).splitlines()]
            require(len(quality) == len(oracle) + 1 and quality[-1]["complete"] and
                    quality[-1]["source_sha256"] == digest(encoded), "Incomplete quality evidence")
            for actual, reference, frame in zip(quality[:-1], oracle, records[:-1]):
                pixels = reference["pixels"]
                count_pixels = len(pixels)
                mean_alpha = sum(p[3] / 255 for p in pixels) / count_pixels
                black = sum((77*p[0]+150*p[1]+29*p[2])*p[3]/(256*255*255)
                            for p in pixels) / count_pixels
                require(actual["rgba16le_sha256"] == frame["rgba16le_sha256"] and
                        abs(actual["mean_alpha"] - mean_alpha) < 1e-12 and
                        abs(actual["black_background"]["mean_luma"] - black) < 1e-12 and
                        abs(actual["white_background"]["mean_luma"] - (black+1-mean_alpha)) < 1e-12,
                        "Full-resolution alpha-aware quality oracle mismatch")
            comparison = json.loads(run(cli, "image-sequence-compare-appcontainer", *common, source, source))
            require(comparison["complete"] and comparison["comparable"] and
                    comparison["exact_decoded_frames"] and comparison["same_repeat_model"] and
                    abs(comparison["visual_similarity"]-1) < 1e-12 and
                    abs(comparison["coverage"]-1) < 1e-12,
                    "Sequence self-comparison mismatch")
            report["cases"].append({"name": name, "sha256": digest(encoded), "footer": footer,
                                    "frames": records[:-1]})
            invalid = base / ("truncated-" + name)
            invalid.write_bytes(encoded[:8] if codec == "TIFF" else encoded[:-1])
            run(cli, "image-sequence-jsonl-appcontainer", *common, invalid, success=False)
            run(cli, "image-sequence-analysis-jsonl-appcontainer", *common, invalid, success=False)
            report["rejected"].append(invalid.name)
        malformed = base / "invalid-sequence.apng"
        malformed.write_bytes(apng(wrong_sequence=True))
        run(cli, "image-sequence-jsonl-appcontainer", *common, malformed, success=False)
        report["rejected"].append(malformed.name)
        run(cli, "image-rgb-appcontainer", *common, base / "timeline.png", success=False)
        report["rejected"].append("apng_static_fallback")
    require(digest(worker.read_bytes()) == worker_hash and digest(cli.read_bytes()) == cli_hash,
            "Executable changed during acceptance")
    report["passed"] = True
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"passed": True, "cases": len(report["cases"]), "rejected": len(report["rejected"])}))


if __name__ == "__main__":
    main()
