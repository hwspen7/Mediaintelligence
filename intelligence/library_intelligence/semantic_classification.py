"""Offline, read-only visual theme classification with a pinned CLIP checkpoint.

Native sandbox preview decoding; no original media is decoded by Python.
Scores are relative model scores, not calibrated probabilities. Video uses one
representative preview; audio and unsupported inputs are explicitly unclassified.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import sqlite3
import stat
import subprocess
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor, as_completed
from itertools import islice
import sys
import time
import threading

REPO = "openai/clip-vit-base-patch32"
REVISION = "e4b57025458bf5454b0de44068e7cdce28218bc9"
ASSETS = ("config.json", "preprocessor_config.json", "merges.txt", "vocab.json",
          "tokenizer.json", "tokenizer_config.json", "special_tokens_map.json",
          "model.safetensors")
THEMES = {
    "People": "a photograph of people, portraits or a group of people",
    "Nature": "a photograph of natural scenery, mountains, forests or lakes",
    "City": "a photograph of a city, streets, buildings or architecture",
    "Animals": "a photograph of animals, pets or wildlife",
    "Food": "a photograph of food, meals or drinks",
    "Travel": "a photograph of transport, landmarks or travel destinations",
    "Sports": "a photograph of sports, exercise or athletic activity",
    "Documents": "a photograph or scan of a document, receipt or printed text",
    "Screenshots": "a computer or phone screenshot, software interface or digital illustration",
    "Objects": "a photograph of products, objects, tools or household items",
}
GROUPS = tuple(THEMES) + ("Uncertain", "Unsupported", "Failed")
MAX_RECORDS = 2_000_000
MAX_RECORD = 262144
CANCELLED = threading.Event()


class ScanCancelled(RuntimeError):
    pass


def check_cancelled():
    if CANCELLED.is_set():
        raise ScanCancelled("Classification cancelled")


def desktop_control():
    # The desktop assigns our process to its Windows job before sending G.
    require(os.read(sys.stdin.fileno(), 1) == b"G", "Desktop process authorization missing")
    def watch():
        try:
            # An OS-level read avoids holding a buffered Python I/O lock
            # during interpreter shutdown when the desktop keeps the pipe open.
            os.read(sys.stdin.fileno(), 1)
        finally:
            CANCELLED.set()
    threading.Thread(target=watch, daemon=True, name="desktop-cancel").start()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def sha_valid(value):
    return isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value) is not None


def regular(path):
    s = path.lstat()
    return stat.S_ISREG(s.st_mode) and not path.is_symlink() and not getattr(s, "st_file_attributes", 0) & 0x400


def directory(path):
    s = path.lstat()
    return stat.S_ISDIR(s.st_mode) and not path.is_symlink() and not getattr(s, "st_file_attributes", 0) & 0x400


def verify_model(manifest, expected):
    require(regular(manifest) and manifest.stat().st_size <= 65536 and sha_valid(expected)
            and digest(manifest) == expected, "Model manifest identity mismatch")
    data = json.loads(manifest.read_text(encoding="utf-8"))
    root = manifest.parent
    require(directory(root) and data["schema"] == 1 and data["repo"] == REPO
            and data["revision"] == REVISION and set(data["files"]) == set(ASSETS),
            "Unsupported CLIP model contract")
    require({p.name for p in root.iterdir()} == set(ASSETS) | {manifest.name},
            "Unexpected model assets")
    for name in ASSETS:
        path = root / name
        require(regular(path) and 0 < path.stat().st_size <= 1024**3
                and sha_valid(data["files"][name]) and digest(path) == data["files"][name],
                "Invalid model artifact: " + name)
    return data


def provision(root):
    from huggingface_hub import HfApi, hf_hub_download
    require(not root.exists(), "Choose a new model directory")
    info = HfApi().model_info(REPO, revision=REVISION, files_metadata=True)
    require(info.sha == REVISION, "Unexpected upstream revision")
    files = {item.rfilename: item for item in info.siblings}
    require(all(name in files and files[name].size is not None
                and 0 < files[name].size <= 1024**3 for name in ASSETS),
            "Missing or oversized upstream asset")
    root.mkdir()
    hashes = {}
    try:
        for name in ASSETS:
            asset = files[name]
            cached = Path(hf_hub_download(REPO, name, revision=REVISION))
            target = root / name
            with cached.open("rb") as src, target.open("xb") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)
            hashes[name] = digest(target)
            require(target.stat().st_size == asset.size, "Model asset size mismatch")
            if asset.lfs is not None:
                require(hashes[name] == asset.lfs.sha256, "Upstream LFS digest mismatch")
        manifest = root / "manifest.json"
        with manifest.open("x", encoding="utf-8") as stream:
            json.dump({"schema": 1, "repo": REPO, "revision": REVISION, "files": hashes},
                      stream, indent=2)
        identity = digest(manifest)
        verify_model(manifest, identity)
        return {"manifest": str(manifest), "manifest_sha256": identity}
    except BaseException:
        # Retain partial assets for diagnosis; never mark them trusted.
        raise


def resolve_device(device):
    import torch
    if device == "auto":
        return "cuda" if torch.cuda.is_available() else "cpu"
    require(device != "cuda" or torch.cuda.is_available(), "CUDA unavailable")
    return device


def ready_predictor(manifest, expected, device):
    selected = resolve_device(device)
    try:
        emit_progress("Initializing inference", device=selected)
        predict = predictor(manifest, expected, selected)
        emit_progress("Checking inference", device=selected)
        choose(predict(bytes(32 * 32 * 3), 32, 32))
        predict.parity_check()
    except RuntimeError:
        if device != "auto" or selected != "cuda":
            raise
        # A driver may expose CUDA but fail during kernel initialization.
        # Retry before any media is processed; explicit CUDA never falls back.
        selected = "cpu"
        emit_progress("Initializing inference", device=selected)
        predict = predictor(manifest, expected, selected)
        emit_progress("Checking inference", device=selected)
        choose(predict(bytes(32 * 32 * 3), 32, 32))
        predict.parity_check()
    return selected, predict


def verify_configuration(manifest, expected, device):
    selected, _ = ready_predictor(manifest, expected, device)
    # Execute a real forward pass; imports alone are not readiness.
    verify_model(manifest, expected)
    return {"verified": True, "manifest_sha256": expected, "device": selected}


def prepare(root):
    # Provision into a sibling staging directory; failed downloads cannot
    # masquerade as a complete model or overwrite a known installation.
    root = root.absolute()
    root.parent.mkdir(parents=True, exist_ok=True)
    require(directory(root.parent) and not root.exists(), "Existing model installation; verify or repair explicitly")
    receipt = root.parent / "manifest.sha256"
    require(not receipt.exists(), "Existing model receipt; inspect installation")
    stage = Path(tempfile.mkdtemp(prefix=".clip-", dir=root.parent))
    try:
        assets = stage / root.name
        result = provision(assets)
        sha = result["manifest_sha256"]
        verify_configuration(assets / "manifest.json", sha, "auto")
        assets.rename(root)
        with receipt.open("x", encoding="ascii") as stream:
            stream.write(sha + "\n")
        return {"manifest": str(root / "manifest.json"), "manifest_sha256": sha}
    finally:
        shutil.rmtree(stage)


def predictor(manifest, expected, device):
    os.environ["HF_HUB_OFFLINE"] = "1"
    os.environ["TRANSFORMERS_OFFLINE"] = "1"
    verify_model(manifest, expected)
    import torch
    from PIL import Image
    from transformers import CLIPModel, CLIPProcessor
    torch.set_num_threads(2)
    require(device != "cuda" or torch.cuda.is_available(), "CUDA unavailable")
    opts = {"local_files_only": True, "trust_remote_code": False}
    processor = CLIPProcessor.from_pretrained(str(manifest.parent), **opts)
    model = CLIPModel.from_pretrained(str(manifest.parent), use_safetensors=True, **opts).eval().to(device)
    prompts = list(THEMES.values())
    text_inputs = processor(text=prompts, return_tensors="pt", padding=True)
    with torch.inference_mode():
        text_features = torch.nn.functional.normalize(
            model.get_text_features(**{k: v.to(device) for k, v in text_inputs.items()}), dim=-1)
        scale = model.logit_scale.exp()

    def batch(previews):
        images = [Image.frombytes("RGB", (w, h), rgb) for rgb, w, h in previews]
        inputs = processor(images=images, return_tensors="pt")
        with torch.inference_mode():
            features = torch.nn.functional.normalize(
                model.get_image_features(pixel_values=inputs["pixel_values"].to(device)), dim=-1)
            return (features @ text_features.T * scale).float().softmax(dim=-1).cpu().tolist()

    def predict(rgb, width, height):
        return batch([(rgb, width, height)])[0]

    def parity_check():
        samples = [(bytes(32*32*3), 32, 32),
                   (bytes((i*17)%256 for i in range(32*32*3)), 32, 32)]
        images = [Image.frombytes("RGB", (w, h), rgb) for rgb, w, h in samples]
        inputs = processor(text=prompts, images=images, return_tensors="pt", padding=True)
        with torch.inference_mode():
            reference = model(**{k: v.to(device) for k, v in inputs.items()}).logits_per_image.float().softmax(dim=-1).cpu()
        actual = torch.tensor(batch(samples), dtype=reference.dtype)
        require(torch.allclose(actual, reference, atol=2e-5, rtol=2e-4),
                "Batched CLIP score parity failed")
        for sample, scores in zip(samples, actual.tolist()):
            require(max(abs(x-y) for x,y in zip(predict(*sample), scores)) <= 2e-5,
                    "Single/batch score parity failed")

    predict.batch = batch
    predict.parity_check = parity_check
    return predict

def choose(scores):
    require(len(scores) == len(THEMES) and all(math.isfinite(v) and 0 <= v <= 1 for v in scores)
            and abs(sum(scores) - 1) < 1e-4, "Invalid CLIP score vector")
    ranked = sorted(zip(THEMES, scores), key=lambda row: (-row[1], row[0]))
    label, score = ranked[0]
    if score < .30 or score - ranked[1][1] < .10:
        label = "Uncertain"
    return label, score, ranked[:3]


def inventory(stream):
    count = 0
    while True:
        raw = stream.readline(MAX_RECORD + 1)
        require(raw and len(raw) <= MAX_RECORD and raw.endswith(b"\n"),
                "Missing or malformed inventory record")
        row = json.loads(raw)
        require(row.get("review_only") is True and row.get("mutation_authorized") is False,
                "Inventory authority mismatch")
        if row.get("kind") == "footer":
            require(row.get("complete") is True and row.get("files") == count
                    and not stream.read(1), "Inventory coverage mismatch")
            return
        name = row.get("path")
        require(isinstance(name, str) and name and "\\" not in name and ":" not in name
                and not PurePosixPath(name).is_absolute()
                and all(part not in ("", ".", "..") for part in name.split("/"))
                and row.get("kind") == "file" and row.get("media") in ("image", "video", "audio")
                and sha_valid(row.get("sha256")) and type(row.get("bytes")) is int
                and row["bytes"] >= 0 and "identity" not in row and count < MAX_RECORDS,
                "Invalid inventory file")
        count += 1
        yield row


def source_path(root, relative):
    path = root
    parts = relative.split("/")
    for part in parts[:-1]:
        path = path / part
        require(directory(path), "Linked or invalid directory")
    path = path / parts[-1]
    require(regular(path) and path.resolve(strict=True).is_relative_to(root),
            "Linked or invalid media source")
    return path


def native_preview(cli, worker, workspace, source, expected, media, worker_sha):
    check_cancelled()
    require(digest(source) == expected, "Source changed before preview")
    command = "video-preview-appcontainer" if media == "video" else "image-preview-appcontainer"
    with tempfile.TemporaryFile() as output, tempfile.TemporaryFile() as errors:
        with subprocess.Popen([str(cli), command, str(workspace), str(worker),
                               str(worker.stat().st_size), worker_sha, str(source)],
                              stdin=subprocess.DEVNULL, stdout=output, stderr=errors) as proc:
            deadline = time.monotonic()+150
            try:
                while proc.poll() is None:
                    check_cancelled()
                    if time.monotonic() >= deadline:
                        raise subprocess.TimeoutExpired(proc.args,150)
                    CANCELLED.wait(.05)
            finally:
                if proc.poll() is None:
                    proc.kill()
                proc.wait()
            result_code = proc.returncode
        check_cancelled()
        require(result_code == 0 and output.tell() <= 1024 * 1024,
                "Isolated preview decoder failed or exceeded output budget")
        output.seek(0)
        record = json.load(output)
    width, height = record.get("width"), record.get("height")
    require(record.get("review_only") is True and record.get("source_sha256") == expected
            and type(width) is int and type(height) is int and 1 <= width <= 192
            and 1 <= height <= 192, "Preview geometry or digest mismatch")
    rgb = bytes.fromhex(record["rgb_hex"])
    require(len(rgb) == width * height * 3 and digest(source) == expected,
            "Invalid preview pixels or modified source")
    return rgb, width, height


def create_database(db, library, model_sha, device):
    db.executescript("""
        CREATE TABLE metadata(key TEXT PRIMARY KEY, value TEXT NOT NULL);
        CREATE TABLE classification(
            id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE, media TEXT NOT NULL,
            sha TEXT NOT NULL, category TEXT NOT NULL, score REAL,
            scope TEXT NOT NULL, evidence TEXT NOT NULL);
        CREATE INDEX classification_category ON classification(category,id);
    """)
    db.executemany("INSERT INTO metadata VALUES (?,?)",
                   [("schema", "1"), ("status", "incomplete"), ("library", str(library)),
                    ("model_sha256", model_sha), ("model_revision", REVISION),
                    ("device", device), ("review_only", "true"),
                    ("mutation_authorized", "false"), ("qualified_accuracy", "false")])


def classify_rows(db, rows, root, predict, decode, *, workers=1, batch_size=1, progress=None):
    require(1 <= workers <= 8 and 1 <= batch_size <= 64, "Invalid classification resource limits")
    counts = Counter()
    rows = iter(rows)
    decode_errors = (ValueError, OSError, KeyError, subprocess.TimeoutExpired)
    processed = 0
    last_report = 0.0

    def prepare_row(row):
        if row["media"] == "audio":
            return None, "Unsupported", {}
        try:
            source = source_path(root, row["path"])
            require(source.stat().st_size == row["bytes"], "Source size changed")
            return decode(source, row["sha256"], row["media"]), None, {}
        except decode_errors as exc:
            return None, "Failed", {"reason": str(exc)[:512]}

    with ThreadPoolExecutor(max_workers=workers, thread_name_prefix="isolated-preview") as pool:
        while True:
            check_cancelled()
            chunk = list(islice(rows, batch_size))
            if not chunk:
                break
            prepared = [None] * len(chunk)
            futures = {pool.submit(prepare_row, row): i for i, row in enumerate(chunk)}
            for future in as_completed(futures):
                prepared[futures[future]] = future.result()
                if progress and time.monotonic()-last_report >= 1:
                    progress(processed, "Decoding")
                    last_report = time.monotonic()
            indices = [i for i, (preview, _, _) in enumerate(prepared) if preview is not None]
            predictions = {}
            if indices:
                previews = [prepared[i][0] for i in indices]
                if progress:
                    progress(processed, "Inference")
                if callable(getattr(predict, "batch", None)):
                    scores = predict.batch(previews)
                else:
                    scores = [predict(*preview) for preview in previews]
                require(len(scores) == len(indices), "Batch inference coverage mismatch")
                for i, vector in zip(indices, scores):
                    predictions[i] = choose(vector)
            check_cancelled()
            for i, row in enumerate(chunk):
                preview, label, evidence = prepared[i]
                media = row["media"]
                scope = "representative_frame" if media == "video" else "image_preview"
                score = None
                if i in predictions:
                    label, score, candidates = predictions[i]
                    _, width, height = preview
                    evidence = {"candidates": candidates, "width": width, "height": height}
                elif media == "audio":
                    scope = "audio_not_classified"
                db.execute("INSERT INTO classification(path,media,sha,category,score,scope,evidence)"
                           " VALUES(?,?,?,?,?,?,?)", (row["path"], media, row["sha256"], label,
                           score, scope, json.dumps(evidence, allow_nan=False)))
                counts[label] += 1
                processed += 1
                if processed % 256 == 0:
                    db.commit()
            if progress:
                progress(processed, "Classifying")
    return counts


def emit_progress(stage, done=0, total=None, device=None):
    print("MI_SEMANTIC_PROGRESS " + json.dumps(
        {"stage": stage, "done": done, "total": total, "device": device},
        separators=(",", ":")), file=sys.stderr, flush=True)


def discover_inventory(cli, root, discovery, device):
    # The native scanner owns file hashing and link handling. Stream its
    # bounded records into a private temporary file while reporting actual
    # discovery progress, not guessed percentages.
    with tempfile.TemporaryFile() as errors:
        with subprocess.Popen([str(cli), "review-inventory-jsonl", str(root)],
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=errors) as proc:
            timer = threading.Timer(1800, proc.kill)
            timer.daemon = True
            timer.start()
            count = size = 0
            last_report = time.monotonic()
            try:
                while True:
                    check_cancelled()
                    raw = proc.stdout.readline(MAX_RECORD + 1)
                    if not raw:
                        break
                    size += len(raw)
                    require(len(raw) <= MAX_RECORD and raw.endswith(b"\n") and size <= 2*1024**3,
                            "Native discovery exceeded record or output budget")
                    row = json.loads(raw)
                    require(isinstance(row, dict), "Invalid native discovery record")
                    if row.get("kind") == "file":
                        count += 1
                        require(count <= MAX_RECORDS, "Native discovery exceeded file budget")
                    discovery.write(raw)
                    if time.monotonic()-last_report >= 1:
                        emit_progress("Discovering media", count, device=device)
                        last_report = time.monotonic()
                require(proc.wait() == 0, "Native discovery failed or exceeded time budget")
            finally:
                timer.cancel()
                if proc.poll() is None:
                    proc.kill()
                proc.wait()
                timer.join()
    discovery.seek(0)
    total = sum(1 for _ in inventory(discovery))
    require(total == count, "Native discovery coverage mismatch")
    discovery.seek(0)
    return total


def scan(args):
    check_cancelled()
    started = time.monotonic()
    root = args.library.resolve(strict=True)
    workspace = args.workspace.resolve(strict=True)
    output = args.output.absolute()
    require(directory(root) and directory(workspace) and not workspace.is_relative_to(root)
            and output.parent.resolve(strict=True) == workspace and not output.exists(),
            "Separate evidence workspace and new output required")
    manifest = args.manifest.resolve(strict=True)
    require(not manifest.is_relative_to(root), "Model assets must be outside source library")
    emit_progress("Verifying model")
    verify_model(manifest, args.manifest_sha256)
    cli, image, video = (p.resolve(strict=True) for p in (args.cli, args.image_worker, args.video_worker))
    runtime = {p: digest(p) for p in (cli, image, video)}
    emit_progress("Loading model")
    selected_device, predict = ready_predictor(manifest, args.manifest_sha256, args.device)
    model_seconds = time.monotonic()-started
    workers = min(4, max(1, (os.cpu_count() or 2)//2))
    batch_size = 24 if selected_device == "cuda" else 8

    def decode(source, sha, media):
        worker = video if media == "video" else image
        require(digest(cli) == runtime[cli] and digest(worker) == runtime[worker],
                "Native runtime changed")
        return native_preview(cli, worker, workspace, source, sha, media, runtime[worker])

    check_cancelled()
    if getattr(args, "desktop_controlled", False):
        staging = output.with_name(output.name+".partial")
        fd = os.open(staging, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    else:
        fd, name = tempfile.mkstemp(prefix=".semantic-", suffix=".sqlite", dir=workspace)
        staging = Path(name)
    os.close(fd)
    try:
        with tempfile.TemporaryFile() as discovery:
            discovery_started = time.monotonic()
            emit_progress("Discovering media", device=selected_device)
            total_inventory = discover_inventory(cli, root, discovery, selected_device)
            discovery_seconds = time.monotonic()-discovery_started
            classification_started = time.monotonic()
            emit_progress("Classifying", 0, total_inventory, selected_device)
            db = sqlite3.connect(staging)
            try:
                create_database(db, root, args.manifest_sha256, selected_device)
                counts = classify_rows(db, inventory(discovery), root, predict, decode,
                                       workers=workers, batch_size=batch_size,
                                       progress=lambda done, stage: emit_progress(stage, done, total_inventory, selected_device))
                classification_seconds = time.monotonic()-classification_started
                require(sum(counts.values()) == total_inventory, "Classification coverage mismatch")
                emit_progress("Verifying results", total_inventory, total_inventory, selected_device)
                verify_model(manifest, args.manifest_sha256)
                require(all(digest(p) == value for p, value in runtime.items()),
                        "Native runtime changed during scan")
                total = sum(counts.values())
                db.execute("INSERT INTO metadata VALUES('files',?)", (str(total),))
                db.execute("UPDATE metadata SET value='complete' WHERE key='status'")
                db.commit()
                require(db.execute("PRAGMA quick_check").fetchone() == ("ok",),
                        "Classification database integrity failure")
            finally:
                db.close()
        check_cancelled()
        if os.name == "nt":
            os.rename(staging, output)  # Windows rename does not replace an existing file.
        else:
            os.link(staging, output)
            staging.unlink()
        return {"complete": True, "review_only": True, "mutation_authorized": False,
                "qualified_accuracy": False, "files": total, "counts": dict(counts),
                "database": str(output), "model_manifest_sha256": args.manifest_sha256,
                "device": selected_device, "decode_workers": workers, "batch_size": batch_size,
                "timings": {"model_seconds": model_seconds, "discovery_seconds": discovery_seconds,
                            "classification_seconds": classification_seconds,
                            "total_seconds": time.monotonic()-started}}
    finally:
        staging.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("provision", "prepare"):
        install = commands.add_parser(name)
        install.add_argument("--model-dir", type=Path, required=True)
    check = commands.add_parser("verify")
    check.add_argument("--manifest", type=Path, required=True)
    check.add_argument("--manifest-sha256", required=True)
    check.add_argument("--device", choices=("auto", "cpu", "cuda"), default="auto")
    run = commands.add_parser("scan")
    for name in ("library", "workspace", "manifest", "cli", "image-worker", "video-worker", "output"):
        run.add_argument("--" + name, type=Path, required=True)
    run.add_argument("--manifest-sha256", required=True)
    run.add_argument("--device", choices=("auto", "cpu", "cuda"), default="auto")
    run.add_argument("--desktop-controlled", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.command == "provision":
        result = provision(args.model_dir.absolute())
    elif args.command == "prepare":
        result = prepare(args.model_dir)
    elif args.command == "verify":
        result = verify_configuration(args.manifest, args.manifest_sha256, args.device)
    else:
        if args.desktop_controlled:
            desktop_control()
        try:
            result = scan(args)
        except ScanCancelled:
            raise SystemExit(125) from None
    print(json.dumps(result, allow_nan=False))


if __name__ == "__main__":
    main()
