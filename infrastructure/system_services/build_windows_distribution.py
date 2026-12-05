"""Assemble a verified Windows distribution candidate, including both default models.

The build machine provides a qualified Release directory, a portable runtime or
an independently hashed official CPython embeddable archive and offline wheels,
and reviewed third-party license notices. The customer provides none of these.
A candidate is not an authorized release until independent release gates pass.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO))
from infrastructure.system_services import release_package as package
from infrastructure.system_services.prepare_semantic_bundle import stage, ordinary_tree, run
from validation.model_inference.verify_cpu_inference import load_model

def require(ok, message):
    if not ok:
        raise ValueError(message)


def checked(command, cwd, timeout=1800):
    result = subprocess.run(list(map(str, command)), cwd=cwd, capture_output=True, timeout=timeout)
    require(result.returncode == 0, str(command[0])+": "+result.stderr.decode(errors="replace")[-4000:])
    return result.stdout


def prepare_runtime(archive, expected, wheels, wheel_manifest, wheel_sha, destination):
    require(package.digest(archive) == expected and package.digest(wheel_manifest) == wheel_sha,
            "Untrusted Python archive or wheel inventory")
    ordinary_tree(wheels)
    records = json.loads(wheel_manifest.read_text(encoding="utf-8"))
    require(isinstance(records, dict) and records and set(records)=={p.name for p in wheels.iterdir()},
            "Wheel inventory mismatch")
    for name, sha in records.items():
        require(name.endswith(".whl") and package.safe_name(name).name==name and
                package.digest(wheels/name)==sha, "Wheel hash mismatch")
    destination.mkdir()
    with zipfile.ZipFile(archive) as z:
        for entry in z.infolist():
            require(not entry.is_dir() and package.safe_name(entry.filename).name==entry.filename,
                    "Unexpected embedded Python archive entry")
        z.extractall(destination)
    require((destination/"python.exe").is_file(), "Invalid Python archive")
    pth=list(destination.glob("python*._pth"))
    require(len(pth)==1, "Embedded Python path contract")
    site=destination/"Lib/site-packages";site.mkdir(parents=True)
    pth[0].write_text(pth[0].read_text().rstrip()+"\nLib\\site-packages\n",encoding="utf-8")
    # No online dependency lookup at this stage. All transitive wheels are
    # independently identified in the build input manifest.
    checked([sys.executable,"-m","pip","install","--no-index","--no-compile",
             "--only-binary=:all:","--find-links",wheels,"--target",site,
             "-r",REPO/"infrastructure/dependencies/requirements-semantic-classification.txt",
             "-r",REPO/"infrastructure/dependencies/requirements-image-engineering.txt"],REPO)
    run(destination/"python.exe",["-c","import json,sys; print(json.dumps({'version':sys.version_info[:2]}))"],destination,60)


def default_embedding(payload):
    import torch
    import onnx
    from validation.model_inference.verify_native_onnx import Pooled
    torch.manual_seed(0)
    torch.set_num_threads(1)
    model, source_sha = load_model(REPO, "mobilenet_v3_large")
    pooled = Pooled(model).eval()
    target = payload/"models/similarity"
    target.mkdir(parents=True)
    graph = target/"mobilenet_v3_large.onnx"
    inputs = torch.stack([torch.linspace(-1,1,3*224*224).reshape(3,224,224),
                          torch.rand(3,224,224)])
    torch.onnx.export(pooled,inputs[:1],str(graph),opset_version=17,dynamo=False,
                      input_names=["image"],output_names=["embedding"])
    parsed=onnx.load(str(graph),load_external_data=False)
    onnx.checker.check_model(parsed)
    require(not any(t.data_location==onnx.TensorProto.EXTERNAL or t.external_data
                    for t in parsed.graph.initializer),"External ONNX tensors forbidden")
    size=graph.stat().st_size;sha=package.digest(graph)
    require(0<size<=128*1024**2,"Native ONNX size limit")
    with torch.inference_mode():
        expected=torch.cat([pooled(x.unsqueeze(0)) for x in inputs])
    require(expected.shape==(2,960) and bool(torch.isfinite(expected).all())
            and bool((expected.norm(dim=1)>0).all()),"Default embedding contract")
    with tempfile.TemporaryDirectory(prefix="embedding-probe-") as tmp:
        tensors=[]
        for i,x in enumerate(inputs):
            path=Path(tmp)/f"{i}.f32";path.write_bytes(x.numpy().astype("<f4").tobytes());tensors.append(path)
        command=[payload/"media_onnx_probe.exe",graph,size,sha,960,1,*tensors]
        first=checked(command,payload,180)
        require(first==checked(command,payload,180),"Native embedding is not repeatable")
        actual=torch.tensor([[float(v) for v in line.split()] for line in first.decode().splitlines()])
        require(actual.shape==expected.shape and bool(torch.isfinite(actual).all())
                and torch.allclose(actual,expected,atol=2e-4,rtol=2e-4)
                and float(torch.nn.functional.cosine_similarity(actual,expected).min())>=.99999,
                "Native embedding parity gate failed")
    record={"schema":1,"model":graph.name,"sha256":sha,"dimensions":960,"native_verified":True,
            "checkpoint_sha256":source_sha}
    (target/"manifest.json").write_text(json.dumps(record,indent=2),encoding="utf-8")
    return record


def copy_sources(payload):
    # Ship the application analysis modules, not the development repository.
    for group in ("intelligence","infrastructure"):
        for src in (REPO/group).rglob("*.py"):
            if "__pycache__" in src.parts:
                continue
            rel=src.relative_to(REPO);dst=payload/rel
            if dst.exists():
                require(package.digest(src)==package.digest(dst),"Staged script differs")
                continue
            dst.parent.mkdir(parents=True,exist_ok=True)
            shutil.copy2(src,dst)


def assemble(args):
    require(os.name=="nt","Windows build host required")
    release=args.release.resolve(strict=True);output=args.output.absolute()
    require(release.is_dir() and not output.exists() and output.parent.is_dir()
            and not output.is_relative_to(release),"New separate distribution directory required")
    stage_root=Path(tempfile.mkdtemp(prefix=".distribution-",dir=output.parent))
    payload=stage_root/"payload";payload.mkdir()
    try:
        # Ship runtime DLLs and application programs only, not CTest fixtures,
        # debug symbols, development objects or generated qualification data.
        executables=package.REQUIRED|package.DESKTOP_REQUIRED|{"media_dashboard_scheduler.exe","media_onnx_probe.exe"}
        for name in sorted(executables):
            src=release/name;package.ordinary(src);shutil.copy2(src,payload/name)
        for dll in release.glob("*.dll"):
            package.ordinary(dll);shutil.copy2(dll,payload/dll.name)
        shutil.copy2(release/"qt.conf",payload/"qt.conf")
        ordinary_tree(release/"qt-plugins");shutil.copytree(release/"qt-plugins",payload/"qt-plugins")
        # Builder must supply reviewed notices for the actual codec/Qt/Python/AI distribution.
        notices=args.licenses.resolve(strict=True);ordinary_tree(notices)
        shutil.copytree(notices,payload/"licenses")
        shutil.copy2(REPO/"LICENSE",payload/"licenses/MediaIntelligence-LICENSE")
        for name,sha in package.REQUIRED_LICENSES.items():
            dst=payload/name
            if not dst.exists():
                dst.parent.mkdir(parents=True,exist_ok=True)
                dst.write_bytes((REPO/"docs"/name).read_bytes().replace(b"\r\n",b"\n"))
            require(package.digest(dst)==sha,"Codec license mismatch")
        runtime=args.runtime
        if runtime is None:
            runtime=stage_root/"portable-python"
            prepare_runtime(args.python_archive,args.python_sha256,args.wheels,
                            args.wheel_manifest,args.wheel_manifest_sha256,runtime)
        semantic=stage(runtime,payload,local_model=args.local_model)
        embedding=default_embedding(payload)
        copy_sources(payload)
        ordinary_tree(payload)
        # Perform isolated inference and all four scans against the staged
        # binaries before generating any distribution manifest.
        qualifier=REPO/"validation/release_readiness/qualify_offline_scan.py"
        shutil.copy2(qualifier,stage_root/"qualify_offline_scan.py")
        shutil.copy2(REPO/"validation/release_readiness/qualify_windows_sandbox.ps1",stage_root/"qualify_windows_sandbox.ps1")
        evidence=run(payload/"runtime/python/python.exe",[qualifier,"--payload",payload,
                     "--scratch",stage_root/"qualification"],payload,1800)
        require(evidence["passed"] is True,"Scan qualification failed")
        rows=[]
        for file in sorted(payload.rglob("*")):
            if file.is_file():
                name=file.relative_to(payload).as_posix();package.safe_name(name)
                rows.append({"path":name,"bytes":file.stat().st_size,"sha256":package.digest(file)})
        names={r["path"].lower() for r in rows}
        require(package.REQUIRED|package.DESKTOP_REQUIRED|package.SCAN_REQUIRED<=names,
                "Required desktop distribution resources missing")
        require(len(rows)<=100000 and sum(r["bytes"] for r in rows)<=32*1024**3,"Package budget")
        manifest={"schema":1,"version":args.version,"profile":"qualification-candidate",
                  "release_authorized":False,"files":rows}
        package.verify_tree(payload,manifest)
        (stage_root/"manifest.json").write_text(json.dumps(manifest,indent=2),encoding="utf-8")
        (stage_root/"qualification.json").write_text(json.dumps({"semantic":semantic,"embedding":embedding,
                "scan":evidence,"clean_windows_verified":False,"release_authorized":False},indent=2),encoding="utf-8")
        # Fixture results contain no shipped user data.
        shutil.rmtree(stage_root/"qualification")
        if runtime==stage_root/"portable-python":
            shutil.rmtree(runtime)
        shutil.copy2(REPO/"infrastructure/system_services/install_windows_distribution.ps1",stage_root/"install_windows_distribution.ps1")
        stage_root.rename(output)
        return {"candidate":str(output),"manifest_sha256":package.digest(output/"manifest.json"),
                "scan_passed":True,"release_authorized":False}
    finally:
        if stage_root.exists():
            shutil.rmtree(stage_root)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("release","output","licenses"):
        parser.add_argument("--"+name,type=Path,required=True)
    parser.add_argument("--version",required=True)
    parser.add_argument("--runtime",type=Path)
    parser.add_argument("--local-model",type=Path)
    for name in ("python-archive","wheels","wheel-manifest"):
        parser.add_argument("--"+name,type=Path)
    parser.add_argument("--python-sha256")
    parser.add_argument("--wheel-manifest-sha256")
    args=parser.parse_args()
    require(package.VERSION.fullmatch(args.version),"Invalid release version")
    require(bool(args.runtime) != bool(args.python_archive),"Supply portable runtime or verified embedded Python archive")
    if args.runtime is None:
        require(all((args.python_sha256,args.wheels,args.wheel_manifest,args.wheel_manifest_sha256)),
                "Trusted offline wheelhouse and Python archive identities required")
    print(json.dumps(assemble(args),indent=2))


if __name__=="__main__":
    main()
