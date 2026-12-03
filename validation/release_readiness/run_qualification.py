"""Run isolated native qualification profiles; never mutate a real media library."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import datetime as dt
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import time

from validation.performance.check_performance import check

HNSW_COMMIT = "3f3429661187e4c24a490a0f148fc6bc89042b3d"


def output(command, cwd):
    return subprocess.check_output(list(map(str, command)), cwd=cwd, text=True, encoding="utf-8").strip()


class Session:
    def __init__(self, root, scratch, profile):
        self.root = root
        self.path = Path(tempfile.mkdtemp(prefix="media-qualification-", dir=scratch))
        self.temp = self.path / "scratch"
        self.temp.mkdir()
        self.env = dict(os.environ, TEMP=str(self.temp), TMP=str(self.temp), TMPDIR=str(self.temp))
        self.build = self.path / "build"
        self.report = {"profile": profile, "commit": output(["git", "rev-parse", "HEAD"], root),
                       "platform": platform.platform(), "python": sys.version,
                       "logical_processors": os.cpu_count(),
                       "started_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
                       "checks": [], "completed": False}
        self.save()
        print(f"Evidence directory: {self.path}", flush=True)

    def save(self):
        temporary = self.path / "report.pending.json"
        with temporary.open("w", encoding="utf-8") as stream:
            json.dump(self.report, stream, indent=2, allow_nan=False)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, self.path / "report.json")

    def run(self, name, command, timeout, *, capture=False):
        command = list(map(str, command))
        log = self.path / (name + ".log")
        entry = {"name": name, "command": command, "log": log.name, "status": "running"}
        self.report["checks"].append(entry)
        self.save()
        started = time.monotonic()
        print(f"Running {name}", flush=True)
        try:
            with log.open("xb") as stream:
                proc = subprocess.run(command, cwd=self.root, env=self.env, stdout=stream,
                                      stderr=subprocess.STDOUT, timeout=timeout)
            entry["returncode"] = proc.returncode
            if proc.returncode:
                raise RuntimeError(f"{name} failed; inspect {log}")
            entry["status"] = "passed"
            if capture:
                return log.read_text(encoding="utf-8-sig")
        except BaseException:
            entry["status"] = "failed"
            raise
        finally:
            entry["seconds"] = time.monotonic() - started
            self.save()

    def exe(self, name):
        suffix = ".exe" if os.name == "nt" else ""
        candidates = [self.build / "Release" / (name + suffix), self.build / (name + suffix)]
        found = [path for path in candidates if path.is_file()]
        if len(found) != 1:
            raise RuntimeError(f"Expected exactly one executable for {name}")
        return found[0]

    def record_executable(self, name):
        path = self.exe(name)
        with path.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        self.report.setdefault("executables", {})[name] = digest
        self.save()
        return path

    def validate(self, name, fn):
        entry = {"name": name, "status": "running"}
        self.report["checks"].append(entry)
        self.save()
        try:
            result = fn()
            entry["status"] = "passed"
            if result is not None:
                entry["result"] = result
        except BaseException:
            entry["status"] = "failed"
            raise
        finally:
            self.save()


def provision(session):
    sdk = session.path / "onnx-sdk"
    session.run("onnx-sdk", [sys.executable, "infrastructure/dependencies/provision_onnx_sdk.py", sdk], 600)
    hnsw = session.path / "hnsw-source"
    session.run("hnsw-init", ["git", "init", hnsw], 60)
    session.run("hnsw-fetch", ["git", "-C", hnsw, "fetch", "--depth=1",
                              "https://github.com/nmslib/hnswlib.git", HNSW_COMMIT], 300)
    session.run("hnsw-checkout", ["git", "-C", hnsw, "checkout", "--detach", "FETCH_HEAD"], 60)
    if output(["git", "-C", hnsw, "rev-parse", "HEAD"], session.root) != HNSW_COMMIT:
        raise RuntimeError("HNSW checkout mismatch")
    return [f"-DMEDIA_ONNX_ROOT={sdk / 'sdk'}", f"-DMEDIA_HNSW_ROOT={hnsw}"]


def configure(session, jobs, with_ai):
    options = provision(session) if with_ai else []
    session.run("configure", ["cmake", "-S", session.root, "-B", session.build,
                              "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON", *options], 300)
    session.run("build", ["cmake", "--build", session.build, "--config", "Release",
                          "--parallel", jobs], 1800)


def quick(session, with_ai):
    session.run("ctest", ["ctest", "--test-dir", session.build, "-C", "Release", "--output-on-failure"], 1800)
    cli = session.record_executable("media_cli")
    session.run("natural-photo-exact", [sys.executable, "validation/image_precision/verify_natural_media.py", cli,
                                      "datasets/reference_corpora/natural-media.json", session.path / "natural-photo.json"], 900)
    session.run("natural-video-exact", [sys.executable, "validation/video_precision/verify_video_media.py", cli,
                                      "datasets/reference_corpora/natural-video.json", session.path / "natural-video.json"], 1800)
    if with_ai:
        environment = session.path / "python-env"
        session.run("venv", [sys.executable, "-m", "venv", environment], 180)
        python = environment / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
        session.run("cpu-reference-dependencies", [python, "-m", "pip", "install",
                    "torch==2.7.1", "torchvision==0.22.1", "--index-url",
                    "https://download.pytorch.org/whl/cpu"], 1800)
        session.run("visual-reference-dependencies", [python, "-m", "pip", "install",
                    "Pillow==11.2.1", "onnx==1.18.0"], 900)
        onnx_args = [python, "validation/model_inference/verify_native_onnx.py",
                     session.record_executable("media_onnx_probe"), session.root,
                     session.path / "native-onnx.json"]
        if os.name == "nt":
            onnx_args += ["--worker", session.record_executable("media_bmp_worker")]
        session.run("native-onnx", onnx_args, 1800)
        args = [python, "validation/image_precision/verify_visual_intelligence.py", cli,
                "datasets/reference_corpora/natural-media.json", session.path / "visual.json"]
        if os.name == "nt":
            args += ["--worker", session.record_executable("media_bmp_worker")]
        session.run("visual-transforms", args, 1800)
    else:
        session.report["not_run"] = ["native ONNX", "HNSW", "natural visual transforms"]
        session.save()


def library_review(session, ffmpeg, image_corpus=None):
    session.run("ctest", ["ctest", "--test-dir", session.build, "-C", "Release", "--output-on-failure"], 1800)
    environment = session.path / "python-env"
    session.run("venv", [sys.executable, "-m", "venv", environment], 180)
    python = environment / "Scripts/python.exe"
    session.run("cpu-reference-dependencies", [python, "-m", "pip", "install",
                "torch==2.7.1", "torchvision==0.22.1", "--index-url",
                "https://download.pytorch.org/whl/cpu"], 1800)
    session.run("visual-reference-dependencies", [python, "-m", "pip", "install",
                "Pillow==11.2.1", "onnx==1.18.0"], 900)
    evidence = session.path / "library-review.json"
    command = [python, "validation/library_integrity/verify_library_review.py", "--cli", session.record_executable("media_cli"),
               "--review", session.record_executable("media_library_review"),
               "--image-worker", session.record_executable("media_bmp_worker"),
               "--video-worker", session.record_executable("media_video_worker"),
               "--ffmpeg", ffmpeg, "--repo", session.root, "--scratch", session.temp, "--output", evidence]
    if image_corpus:
        dataset, pairs, provenance = image_corpus
        command += ["--dataset", dataset, "--pairs", pairs, "--provenance", provenance]
    else:
        session.report.setdefault("not_run", []).append("independent labeled unified full-duplicate corpus")
        session.save()
    session.run("library-review", command, 21600)
    def validate():
        data = json.loads(evidence.read_text(encoding="utf-8"))
        if data.get("fixture_passed") is not True or (image_corpus and data["corpus"].get("passed") is not True):
            raise ValueError("Unified library review evidence incomplete")
        return data
    session.validate("library-review-oracle", validate)


def media_runtime(session, native_ffmpeg=None, require_codecs=False, image_corpus=None):
    if os.name != "nt":
        raise RuntimeError("Native media runtime profile requires Windows")
    session.run("media-targeted-unit", ["ctest", "--test-dir", session.build, "-C", "Release",
                "-R", "^(bmp_decode|image_preprocess|video_intelligence|visual_features|transfer|recovery_catalog|journal_protection)$",
                "--output-on-failure"], 300)
    video = session.record_executable("media_video_runtime_tests")
    worker = session.record_executable("media_video_worker")
    fixture = session.root / "datasets/video_fixtures/colors.mp4"
    session.run("native-video", [video, worker, fixture], 300)
    session.run("strict-isolation", [session.record_executable("media_decoder_isolation_tests"),
                session.record_executable("media_bmp_worker"), session.record_executable("media_abnormal_bmp_worker")], 300)
    session.run("strict-video", [video, worker, fixture, "strict"], 300)
    if native_ffmpeg is None:
        session.report.setdefault("not_run", []).append("generated image/video transform qualification")
        session.save()
    else:
        cli = session.record_executable("media_cli")
        image_worker = session.record_executable("media_bmp_worker")
        for isolation in ("restricted", "appcontainer"):
            result = session.path / f"native-media-{isolation}.json"
            session.run(f"native-media-{isolation}", [sys.executable, "validation/video_precision/verify_native_media.py",
                        "--cli", cli, "--image-worker", image_worker, "--video-worker", worker,
                        "--ffmpeg", native_ffmpeg, "--scratch", session.temp, "--output", result,
                        "--isolation", isolation], 7200)
            def verify_report():
                data = json.loads(result.read_text(encoding="utf-8"))
                if data.get("passed") is not True or data.get("isolation") != isolation:
                    raise ValueError("Native media qualification evidence incomplete")
                return data
            session.validate(f"native-media-{isolation}-oracle", verify_report)
        advanced_reports = {}
        advanced_failures = []
        for isolation in ("restricted", "appcontainer"):
            result = session.path / f"advanced-media-{isolation}.json"
            command = [sys.executable, "validation/video_precision/verify_advanced_media.py", "--cli", cli,
                       "--worker", worker, "--ffmpeg", native_ffmpeg, "--scratch", session.temp,
                       "--output", result, "--isolation", isolation]
            if require_codecs:
                command.append("--require-codecs")
            try:
                session.run(f"advanced-media-{isolation}", command, 7200)
            except (RuntimeError, subprocess.TimeoutExpired) as exc:
                advanced_failures.append(str(exc))
            try:
                data = json.loads(result.read_text(encoding="utf-8"))
                advanced_reports[isolation] = data
                for name, case in data["cases"].items():
                    if case["status"] != "passed":
                        session.report.setdefault("unqualified_capabilities", []).append(
                            {"isolation": isolation, "case": name, "error": case.get("error", "")})
                def verify_advanced():
                    if data.get("passed") is not True or data.get("isolation") != isolation:
                        raise ValueError("Advanced video evidence incomplete")
                    if require_codecs and not data.get("all_codecs_passed"):
                        raise ValueError("Required native codecs did not pass")
                    return data
                session.validate(f"advanced-media-{isolation}-oracle", verify_advanced)
            except (OSError, ValueError, KeyError, TypeError) as exc:
                advanced_failures.append(f"{isolation}: {exc}")
            finally:
                session.save()
        def compare_policies():
            if len(advanced_reports)!=2:
                raise ValueError("Missing isolation report")
            first, second = (advanced_reports[policy] for policy in ("restricted","appcontainer"))
            if set(first["cases"])!=set(second["cases"]):
                raise ValueError("Different advanced case sets")
            for name, case in first["cases"].items():
                if case["status"] != second["cases"][name]["status"]:
                    raise ValueError("Isolation changed advanced capability: " + name)
                if case["status"] == "passed" and case["result"] != second["cases"][name]["result"]:
                    raise ValueError("Isolation changed advanced result: " + name)
            return {"identical_passed_results": True}
        try:
            session.validate("advanced-media-policy-parity", compare_policies)
        except (ValueError,KeyError,TypeError) as exc:
            advanced_failures.append(str(exc))

    if native_ffmpeg is None:
        advanced_failures = []
    if image_corpus is None:
        session.report.setdefault("not_run", []).append("independent labeled large image corpus")
        session.save()
    else:
        dataset, pairs, provenance = image_corpus
        result = session.path / "image-corpus.json"
        session.run("image-corpus", [sys.executable, "validation/image_precision/verify_image_corpus.py",
                    "--cli", session.record_executable("media_cli"),
                    "--worker", session.record_executable("media_bmp_worker"),
                    "--dataset", dataset, "--pairs", pairs, "--provenance", provenance,
                    "--scratch", session.temp, "--output", result, "--isolation", "appcontainer"], 86400)
        def verify_corpus():
            data = json.loads(result.read_text(encoding="utf-8"))
            if not data.get("passed"):
                raise ValueError("Independent image accuracy evidence failed")
            return {k:v for k,v in data.items() if k!="observations"}
        session.validate("image-corpus-oracle", verify_corpus)
    if advanced_failures:
        raise RuntimeError("Advanced qualification failures: " + "; ".join(advanced_failures))


def scale(session, count, timeout):
    exe = session.record_executable("media_benchmark")
    for files in sorted({100000, count}):
        if files > count:
            continue
        raw = session.run(f"external-{files}", [exe, "--external", files], timeout, capture=True)
        def validate():
            result = json.loads(raw)
            check(result, files, timeout, 256)
            if not all(type(result.get(key)) is int and 0 <= result[key] <= 2*1024*1024
                       for key in ("queue_input_peak", "queue_result_peak")):
                raise ValueError("Queue gate failed")
            return result
        session.validate(f"external-{files}-oracle", validate)


def soak(session, hours, files, workers):
    seconds = math.ceil(hours * 3600)
    exe = session.record_executable("media_resident_soak")
    # Stream JSONL into a durable log; no per-iteration child restart.
    session.run("resident-soak", [exe, files, seconds, workers], seconds + 7200)
    def validate():
        path = session.path / "resident-soak.log"
        last = None
        iterations = 0
        previous = -1.0
        with path.open(encoding="utf-8-sig") as stream:
            for line in stream:
                row = json.loads(line)
                if last is not None:
                    raise ValueError("Extra data after final soak record")
                if row.get("completed") is True:
                    last = row
                    continue
                iterations += 1
                if (row["iteration"] != iterations or row["generation"] != iterations or
                        row["files"] != files or row["groups"] != files//2 or row["members"] != files or
                        not 0 < row["rss_bytes"] <= 256*1024**2 or
                        not 0 <= row["queue_input_peak"] <= 2*1024**2 or
                        not 0 <= row["queue_result_peak"] <= 2*1024**2 or
                        not math.isfinite(row["elapsed_seconds"]) or row["elapsed_seconds"] < previous):
                    raise ValueError("Invalid soak iteration")
                previous = row["elapsed_seconds"]
        if (not last or last["iterations"] != iterations or iterations < 2 or
                not math.isfinite(last["actual_seconds"]) or last["actual_seconds"] < seconds or
                last["actual_seconds"] != previous):
            raise ValueError("Incomplete soak duration or iteration evidence")
        return last
    session.validate("resident-soak-oracle", validate)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", choices=("quick", "scale", "soak", "media", "library"), default="quick")
    parser.add_argument("--scratch", required=True, type=Path,
                        help="Existing dedicated scratch directory; creates a unique child")
    parser.add_argument("--with-ai", action="store_true", help="Provision signed ONNX SDK, pinned HNSW and isolated CPU Python dependencies")
    parser.add_argument("--native-media-ffmpeg", type=Path,
                        help="Explicit trusted FFmpeg fixture encoder for Windows media or library profiles")
    parser.add_argument("--require-video-codecs", action="store_true",
                        help="Require all HEVC, VP9, AV1, MKV and WebM codec/container cases in both isolation modes")
    parser.add_argument("--image-corpus", type=Path, help="Read-only independently labeled image dataset root")
    parser.add_argument("--image-pairs", type=Path, help="SHA-256-pinned labeled image pair CSV")
    parser.add_argument("--image-provenance", help="Dataset release and label provenance")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--scale-files", type=int, choices=(100000, 1000000, 10000000), default=1000000)
    parser.add_argument("--scale-timeout", type=int, default=21600)
    parser.add_argument("--soak-hours", type=float, default=72)
    parser.add_argument("--soak-files", type=int, default=10000)
    parser.add_argument("--workers", type=int, default=8)
    args = parser.parse_args()
    if args.native_media_ffmpeg is not None:
        if os.name != "nt" or args.profile not in ("media", "library"):
            parser.error("--native-media-ffmpeg requires the Windows media or library profile")
        args.native_media_ffmpeg = args.native_media_ffmpeg.resolve(strict=True)
        if not args.native_media_ffmpeg.is_file():
            parser.error("An explicit FFmpeg executable is required")
    if args.profile == "library" and (os.name != "nt" or not args.with_ai or args.native_media_ffmpeg is None):
        parser.error("Library profile requires Windows, --with-ai and --native-media-ffmpeg")
    if args.require_video_codecs and args.profile != "media":
        parser.error("--require-video-codecs applies to the media profile")
    if args.require_video_codecs and args.native_media_ffmpeg is None:
        parser.error("--require-video-codecs requires --native-media-ffmpeg")
    image_corpus = None
    image_args = (args.image_corpus, args.image_pairs, args.image_provenance)
    if any(x is not None for x in image_args):
        if args.profile not in ("media", "library") or os.name != "nt" or not all(image_args):
            parser.error("All corpus arguments are required with Windows media or library profiles")
        image_corpus = (args.image_corpus.resolve(strict=True), args.image_pairs.resolve(strict=True),
                        args.image_provenance)
    if not 1 <= args.jobs <= 16 or not 1 <= args.workers <= 8 or not 60 <= args.scale_timeout <= 172800:
        parser.error("Invalid execution limits")
    if not math.isfinite(args.soak_hours) or not 0 < args.soak_hours <= 168:
        parser.error("Invalid soak duration")
    if not 2 <= args.soak_files <= 100000 or args.soak_files % 2:
        parser.error("Invalid even soak file count")
    if sys.version_info < (3, 12) or (args.with_ai and sys.version_info[:2] != (3, 12)):
        parser.error("Python 3.12 is required for the AI profile; 3.12 or newer otherwise")
    root = Path(__file__).resolve().parents[2]
    for executable in ("git", "cmake", "ctest") + (("dotnet",) if args.with_ai else ()):
        if shutil.which(executable) is None:
            parser.error(f"Required tool is missing: {executable}")
    if output(["git", "status", "--porcelain", "--untracked-files=no"], root):
        parser.error("Tracked source changes exist; qualify a clean committed checkout")
    scratch = args.scratch.resolve(strict=True)
    if not scratch.is_dir() or scratch == root or scratch.is_relative_to(root):
        parser.error("Use an existing dedicated scratch directory outside the source checkout")
    required = 96*1024**3 if args.profile == "scale" and args.scale_files == 10000000 else 16*1024**3
    if shutil.disk_usage(scratch).free < required:
        parser.error(f"Insufficient scratch capacity: require at least {required//1024**3} GiB free")
    session = Session(root, scratch, args.profile)
    try:
        configure(session, args.jobs, args.with_ai)
        if args.profile == "quick":
            quick(session, args.with_ai)
        elif args.profile == "media":
            media_runtime(session, args.native_media_ffmpeg, args.require_video_codecs, image_corpus)
        elif args.profile == "library":
            library_review(session, args.native_media_ffmpeg, image_corpus)
        elif args.profile == "scale":
            scale(session, args.scale_files, args.scale_timeout)
        else:
            soak(session, args.soak_hours, args.soak_files, args.workers)
        session.report["completed"] = True
    finally:
        session.report["finished_utc"] = dt.datetime.now(dt.timezone.utc).isoformat()
        session.save()
        print(f"Qualification report: {session.path / 'report.json'}", flush=True)


if __name__ == "__main__":
    main()
