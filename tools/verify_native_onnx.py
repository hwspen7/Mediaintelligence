"""Export trusted MobileNet pooled embeddings and compare native CPU outputs."""
import argparse
import hashlib
import json
import math
import subprocess
import tempfile
from pathlib import Path

import onnx
import torch
from verify_cpu_inference import CHECKPOINTS, checked_inputs, load_model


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
    args = parser.parse_args()
    probe = args.probe.resolve(strict=True)
    torch.manual_seed(0)
    torch.set_num_threads(1)
    torch.set_num_interop_threads(1)
    torch.use_deterministic_algorithms(True)
    torch.backends.mkldnn.enabled = False
    inputs = checked_inputs(json.loads((args.root / "tests/fixtures/natural-media.json").read_text()))
    report = {}
    with tempfile.TemporaryDirectory(prefix="media-onnx-") as scratch:
        root = Path(scratch)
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
            report[name] = {"source_sha256": source_digest, "onnx_sha256": digest,
                            "dimensions": dims, "images": len(inputs), "runs": runs}
    with args.output.open("x", encoding="utf-8") as stream:
        json.dump(report, stream, indent=2, allow_nan=False)
    print(json.dumps(report))


if __name__ == "__main__":
    main()
