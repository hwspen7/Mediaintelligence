"""Stage a self-contained semantic runtime and verified model before packaging.

Run on Windows with a relocatable, dependency-complete Python distribution.
Never copy a normal venv: its interpreter may depend on the build machine.
The regular release manifest must cover the resulting payload.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile

REPOSITORY = Path(__file__).resolve().parents[2]
SEMANTIC = Path("intelligence/library_intelligence/semantic_classification.py")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def ordinary_tree(root):
    for p in [root, *root.rglob("*")]:
        info = p.lstat()
        require(not p.is_symlink() and not getattr(info, "st_file_attributes", 0) & 0x400
                and (stat.S_ISDIR(info.st_mode) or stat.S_ISREG(info.st_mode)),
                "Runtime contains links or non-ordinary entries: " + str(p))


def run(python, arguments, cwd, timeout):
    env = dict(os.environ)
    for key in ("PYTHONHOME", "PYTHONPATH", "VIRTUAL_ENV", "CONDA_PREFIX"):
        env.pop(key, None)
    # Do not let globally installed user-site packages make an incomplete
    # staged runtime appear functional.
    env["PYTHONNOUSERSITE"] = "1"
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    result = subprocess.run([str(python), "-I", "-B", *map(str, arguments)],
                            cwd=cwd, env=env, capture_output=True, timeout=timeout)
    require(result.returncode == 0,
            "Staged runtime verification failed: " + result.stderr.decode(errors="replace")[-4000:])
    return json.loads(result.stdout)


def stage(runtime, payload, *, local_model=None):
    require(os.name == "nt", "Build a Windows package on Windows")
    runtime = runtime.resolve(strict=True)
    payload = payload.resolve(strict=True)
    require(runtime.is_dir() and payload.is_dir() and not runtime.is_relative_to(payload)
            and not payload.is_relative_to(runtime), "Separate runtime and package directories required")
    require((runtime / "python.exe").is_file() and not (runtime / "pyvenv.cfg").exists(),
            "Supply a relocatable Python distribution, not an ordinary venv")
    ordinary_tree(runtime)
    require(not (payload / "runtime").exists() and not (payload / "models").exists()
            and not (payload / SEMANTIC).exists(), "Refuse to overwrite staged application resources")
    require((payload / "media_desktop.exe").is_file(), "Stage the desktop binaries first")
    staging = Path(tempfile.mkdtemp(prefix=".semantic-bundle-", dir=payload.parent))
    published = []
    try:
        python_root = staging / "runtime/python"
        shutil.copytree(runtime, python_root)
        python = python_root / "python.exe"
        script = staging / SEMANTIC
        script.parent.mkdir(parents=True)
        shutil.copy2(REPOSITORY / SEMANTIC, script)
        deps = run(python, ["-c", "import json,sys,torch,transformers,PIL,huggingface_hub,safetensors;"
                    "print(json.dumps({'python':sys.version.split()[0],'torch':torch.__version__,"
                    "'transformers':transformers.__version__,'cuda':torch.cuda.is_available(),"
                    "'prefix':sys.prefix}))"], staging, 180)
        require(Path(deps["prefix"]).resolve().is_relative_to(python_root.resolve()),
                "Interpreter resolves outside packaged runtime")
        model = staging / "models/semantic/clip-vit-base-patch32"
        if local_model is None:
            result = run(python, [script, "prepare", "--model-dir", model], staging, 3600)
            sha = result["manifest_sha256"]
        else:
            local_model = local_model.resolve(strict=True)
            ordinary_tree(local_model)
            model.parent.mkdir(parents=True)
            shutil.copytree(local_model, model)
            receipt = local_model.parent / "manifest.sha256"
            sha = receipt.read_text(encoding="ascii").strip()
            (model.parent / "manifest.sha256").write_text(sha + "\n", encoding="ascii")
        manifest = model / "manifest.json"
        verified = run(python, [script, "verify", "--manifest", manifest,
                                "--manifest-sha256", sha, "--device", "cpu"], staging, 300)
        require(verified["verified"] is True and verified["device"] == "cpu",
                "Packaged CPU inference qualification failed")
        # Only publish after a real inference pass. The external trusted
        # release manifest must be generated AFTER publication.
        for relative in (Path("runtime"), Path("models"), SEMANTIC):
            target = payload / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            require(not target.exists(), "Package target already exists")
            (staging / relative).rename(target)
            published.append(target)
        packaged_python = payload / "runtime/python/python.exe"
        packaged_manifest = payload / "models/semantic/clip-vit-base-patch32/manifest.json"
        check = run(packaged_python, [payload / SEMANTIC, "verify", "--manifest",
                    packaged_manifest, "--manifest-sha256", sha, "--device", "cpu"], payload, 300)
        require(check["verified"] is True, "Relocated runtime failed inference")
        return {"complete": True, "payload": str(payload), "model_manifest_sha256": sha,
                "cpu_inference_verified": True, "runtime": deps}
    except BaseException:
        # Only remove new resources published by this invocation, not
        # pre-existing desktop binaries or user media.
        for target in reversed(published):
            if target.is_dir():
                shutil.rmtree(target)
            else:
                target.unlink(missing_ok=True)
        raise
    finally:
        shutil.rmtree(staging)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runtime", type=Path, required=True)
    parser.add_argument("--payload", type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(stage(args.runtime, args.payload), indent=2))


if __name__ == "__main__":
    main()
