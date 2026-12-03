"""Export trusted MobileNet pooled embeddings and compare native CPU outputs."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import io
import urllib.request
import numpy as np
from PIL import Image
import json
import math
import subprocess
import tempfile
from pathlib import Path

import onnx
import torch
from validation.model_inference.verify_cpu_inference import CHECKPOINTS, checked_inputs, load_model


class Pooled(torch.nn.Module):
    def __init__(self, model):
        super().__init__()
        self.features = model.features
        self.pool = model.avgpool

    def forward(self, image):
        return torch.flatten(self.pool(self.features(image)), 1)


def run(exe, arguments, valid=True):
    result = subprocess.run([str(exe), *map(str, arguments)], capture_output=True,
                            encoding="utf-8", timeout=180)
    if valid and result.returncode != 0:
        raise RuntimeError(result.stderr)
    if not valid and result.returncode == 0:
        raise ValueError("Invalid inference request accepted")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--worker", type=Path)
    args = parser.parse_args()
    probe = args.probe.resolve(strict=True)
    torch.manual_seed(0)
    torch.set_num_threads(1)
    torch.set_num_interop_threads(1)
    torch.use_deterministic_algorithms(True)
    torch.backends.mkldnn.enabled = False
    inputs = checked_inputs(json.loads((args.root / "datasets/reference_corpora/natural-media.json").read_text()))
    manifest = json.loads((args.root / "datasets/reference_corpora/natural-media.json").read_text())
    report = {}
    with tempfile.TemporaryDirectory(prefix="media-onnx-") as scratch:
        root = Path(scratch)
        # Independently compute exact area resampling of decoded RGB bytes.
        # The production profile is intentionally distinct from Pillow resize.
        item = manifest["files"][0]
        url = f"https://raw.githubusercontent.com/scikit-image/scikit-image/{manifest['source_commit']}/skimage/data/{item['name']}"
        with urllib.request.urlopen(url, timeout=30) as response:
            encoded = response.read(item["bytes"] + 1)
        if len(encoded) != item["bytes"] or hashlib.sha256(encoded).hexdigest() != item["sha256"]:
            raise ValueError("Decoded fixture digest mismatch")
        with Image.open(io.BytesIO(encoded)) as image:
            rgb = image.convert("RGB")
            bmp = root / "decoded.bmp"
            rgb.save(bmp)
            pixels = np.asarray(rgb, dtype=np.float64)
        h, w, _ = pixels.shape
        def weights(n):
            a = np.arange(224, dtype=np.int64)[:, None]
            b = np.arange(n, dtype=np.int64)[None, :]
            return np.maximum(0, np.minimum((a + 1)*n, (b + 1)*224) -
                              np.maximum(a*n, b*224)).astype(np.float64)
        wy, wx = weights(h), weights(w)
        means = (0.48145466, 0.4578275, 0.40821073)
        deviations = (0.26862954, 0.26130258, 0.27577711)
        independent = np.stack([((wy @ pixels[:, :, c] @ wx.T)/(w*h*255)-means[c])/deviations[c]
                                for c in range(3)]).astype(np.float32)
        decoded_tensor = torch.from_numpy(independent).unsqueeze(0)
        worker_args = []
        if args.worker:
            worker = args.worker.resolve(strict=True)
            payload = worker.read_bytes()
            worker_args = [worker, len(payload), hashlib.sha256(payload).hexdigest()]
        paths = []
        for i, image in enumerate(inputs):
            path = root / f"{i}.f32"
            path.write_bytes(image.numpy().astype("<f4").tobytes())
            paths.append(path)
        for name in CHECKPOINTS:
            model, source_digest = load_model(args.root, name)
            pooled = Pooled(model).eval()
            path = root / (name + ".onnx")
            # Explicit legacy exporter, fixed shape, no custom operators.
            torch.onnx.export(pooled, inputs[0:1], str(path), dynamo=False, opset_version=17,
                              input_names=["image"], output_names=["embedding"])
            graph = onnx.load(str(path), load_external_data=False)
            onnx.checker.check_model(graph)
            if any(t.data_location == onnx.TensorProto.EXTERNAL or t.external_data for t in graph.graph.initializer):
                raise ValueError("External model weights are forbidden")
            with torch.inference_mode():
                reference = torch.cat([pooled(x.unsqueeze(0)) for x in inputs])
            if not bool(torch.isfinite(reference).all()) or not bool((reference.norm(dim=1)>0).all()):
                raise ValueError("Invalid reference embeddings")
            dims = reference.shape[1]
            data = path.read_bytes()
            digest = hashlib.sha256(data).hexdigest()
            common = [path, len(data), digest, dims]
            runs = {}
            for threads in (1, 4):
                output = run(probe, [*common, threads, *paths])
                rows = [[float(x) for x in line.split()] for line in output.splitlines()]
                if len(rows) != len(inputs) or any(len(row) != dims for row in rows):
                    raise ValueError("Incomplete native output")
                actual = torch.tensor(rows, dtype=torch.float32)
                if not bool(torch.isfinite(actual).all()) or not torch.allclose(reference, actual, atol=2e-4, rtol=2e-4):
                    raise ValueError("Native ONNX parity failed")
                runs[str(threads)] = {"max_abs_error": float((actual-reference).abs().max()),
                                      "minimum_cosine": float(torch.nn.functional.cosine_similarity(reference, actual).min())}
                if not math.isfinite(runs[str(threads)]["minimum_cosine"]) or runs[str(threads)]["minimum_cosine"] < .99999:
                    raise ValueError("Embedding cosine gate failed")
                repeated = run(probe, [*common, threads, *paths])
                if repeated != output:
                    raise ValueError("Repeated native output changed")
            run(probe, [path, len(data), "0"*64, dims, 1, paths[0]], False)
            bad = root / "bad.f32"
            bad.write_bytes(b"short")
            run(probe, [*common, 1, bad], False)
            with torch.inference_mode():
                decoded_reference = torch.nn.functional.normalize(pooled(decoded_tensor), dim=1)[0]
            decoded_output = run(probe, [*common, 1, "--decoded", root / ("workspace-" + name), bmp, *worker_args])
            decoded_actual = torch.tensor([float(x) for x in decoded_output.split()], dtype=torch.float32)
            if decoded_actual.shape != decoded_reference.shape or not torch.allclose(decoded_actual, decoded_reference, atol=2e-4, rtol=2e-4):
                raise ValueError("Native decoded RGB embedding parity failed")
            decoded_cosine = float(torch.nn.functional.cosine_similarity(decoded_reference, decoded_actual, dim=0))
            if decoded_cosine < .99999:
                raise ValueError("Decoded embedding cosine gate failed")
            report[name] = {"decoded_rgb": {"maximum_abs_error": float((decoded_actual-decoded_reference).abs().max()),
                                            "cosine": decoded_cosine, "cache_hit_verified": True},
                            "source_sha256": source_digest, "onnx_sha256": digest,
                            "dimensions": dims, "images": len(inputs), "runs": runs}
    with args.output.open("x", encoding="utf-8") as stream:
        json.dump(report, stream, indent=2, allow_nan=False)
    print(json.dumps(report))


if __name__ == "__main__":
    main()
