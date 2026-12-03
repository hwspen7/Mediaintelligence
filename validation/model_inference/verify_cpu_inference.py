"""Reference CPU inference acceptance for the existing MobileNet checkpoints."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import io
import json
import math
import re
import urllib.request
from pathlib import Path

import torch
from PIL import Image
from torchvision import models, transforms

# Git blob identities from the original repository baseline. This verifies
# checkout identity, not publisher authenticity or a release signature.
CHECKPOINTS = {
    "mobilenet_v3_large": (22132113, "53d9dd65419d3998d4d4684b24e022f19adffb38", models.mobilenet_v3_large),
    "mobilenet_v3_small": (10306551, "07f9718bddfecb6ad0cb586949837c2539c9c7cb", models.mobilenet_v3_small),
}
PREPROCESS = transforms.Compose([
    transforms.Resize((224, 224), antialias=True),
    transforms.ToTensor(),
    transforms.Normalize([0.48145466, 0.4578275, 0.40821073],
                         [0.26862954, 0.26130258, 0.27577711]),
])


def checked_inputs(manifest):
    inputs = []
    commit = manifest["source_commit"]
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("Unpinned image corpus")
    for item in manifest["files"]:
        if not re.fullmatch(r"[a-z_]+\.(png|jpg)", item["name"]):
            raise ValueError("Invalid image filename")
        url = f"https://raw.githubusercontent.com/scikit-image/scikit-image/{commit}/skimage/data/{item['name']}"
        with urllib.request.urlopen(url, timeout=30) as response:
            data = response.read(item["bytes"] + 1)
        if len(data) != item["bytes"] or hashlib.sha256(data).hexdigest() != item["sha256"]:
            raise ValueError("Image integrity mismatch")
        with Image.open(io.BytesIO(data)) as image:
            inputs.append(PREPROCESS(image.convert("RGB")))
    return torch.stack(inputs)


def load_model(root, name):
    size, git_blob, factory = CHECKPOINTS[name]
    path = root / "models" / "mobilenet" / f"{name}.pth"
    with path.open("rb") as source:
        payload = source.read(size + 1)
    if len(payload) != size or hashlib.sha1(f"blob {size}\0".encode("ascii") + payload).hexdigest() != git_blob:
        raise ValueError("Unexpected checkpoint bytes")
    model = factory(weights=None).cpu().eval()
    state = torch.load(io.BytesIO(payload), map_location="cpu", weights_only=True)
    expected = model.state_dict()
    if not isinstance(state, dict) or set(state) != set(expected):
        raise ValueError("Unexpected checkpoint keys")
    for key, tensor in state.items():
        reference = expected[key]
        if (type(tensor) is not torch.Tensor or tensor.shape != reference.shape or
                tensor.dtype != reference.dtype or tensor.layout != torch.strided or
                not bool(torch.isfinite(tensor).all())):
            raise ValueError(f"Invalid tensor: {key}")
    model.load_state_dict(state, strict=True)
    return model, hashlib.sha256(payload).hexdigest()


def validate(result, count):
    if result.shape != (count, 1000) or result.dtype != torch.float32:
        raise ValueError("Unexpected model output contract")
    if not bool(torch.isfinite(result).all()) or not bool((result.norm(dim=1) > 0).all()):
        raise ValueError("Invalid model output")
    # Reject a constant or trivially repeated model output on distinct photos.
    if float((result[0] - result[1]).abs().max()) < 1e-3:
        raise ValueError("Model outputs do not distinguish the fixture inputs")


def compare(reference, actual, label):
    validate(actual, len(reference))
    error = float((reference - actual).abs().max())
    if not math.isfinite(error) or not torch.allclose(reference, actual, atol=2e-4, rtol=2e-4):
        raise ValueError(f"Inference reproducibility gate failed: {label}, {error}")
    return error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    torch.manual_seed(0)
    torch.use_deterministic_algorithms(True)
    torch.set_num_interop_threads(1)
    torch.set_num_threads(1)
    # Use the native reference kernels rather than architecture-specific
    # accelerated backend selection for this reproducibility fixture.
    torch.backends.mkldnn.enabled = False
    inputs = checked_inputs(json.loads((args.root / "datasets/reference_corpora/natural-media.json").read_text(encoding="utf-8")))
    result = {"torch": torch.__version__, "input_shape": list(inputs.shape),
              "atol": 2e-4, "rtol": 2e-4, "models": {}}
    with torch.inference_mode():
        for name in CHECKPOINTS:
            torch.set_num_threads(1)
            model, digest = load_model(args.root, name)
            reference = model(inputs)
            validate(reference, len(inputs))
            repeat = model(inputs)
            if not torch.equal(reference, repeat):
                raise ValueError("Same-process repeated inference was not bit-identical")
            errors = {"repeat": compare(reference, repeat, "repeat"),
                      "single": compare(reference, torch.cat([model(x.unsqueeze(0)) for x in inputs]), "single")}
            torch.set_num_threads(4)
            errors["four_threads"] = compare(reference, model(inputs), "four_threads")
            order = torch.arange(len(inputs) - 1, -1, -1)
            errors["reordered"] = compare(reference, model(inputs[order])[order], "reordered")
            result["models"][name] = {"sha256": digest, "max_abs_error": errors,
                                     "output_shape": list(reference.shape), "outputs": reference.tolist()}
    with args.output.open("x", encoding="utf-8") as stream:
        json.dump(result, stream, allow_nan=False)
    print(json.dumps({name: entry["max_abs_error"] for name, entry in result["models"].items()}))


if __name__ == "__main__":
    main()
