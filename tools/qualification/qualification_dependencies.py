"""Check all dependencies of the system qualification before running any fixtures."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import importlib
import json
import sys

MODULES = ("numpy", "PIL", "torch", "torchvision", "onnx", "skimage",
           "skimage.data", "skimage.metrics", "torchvision.models", "torchvision.transforms")

def inspect_dependencies(importer=importlib.import_module):
    versions = {}
    errors = {}
    for name in MODULES:
        try:
            module = importer(name)
            if "." not in name:
                versions[name] = str(getattr(module, "__version__", "unknown"))
        except Exception as exc:
            errors[name] = f"{type(exc).__name__}: {exc}"
    return {"python": sys.executable, "versions": versions, "errors": errors,
            "passed": not errors}

def main():
    report = inspect_dependencies()
    print(json.dumps(report, indent=2))
    if not report["passed"]:
        raise SystemExit(1)

if __name__ == "__main__":
    main()
