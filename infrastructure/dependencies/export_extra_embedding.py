"""Export and qualify trusted local SqueezeNet1.1 or ConvNeXt-Tiny weights.

Never loads an unpinned checkpoint or arbitrary ONNX graph. The native
preprocessing profile remains the repository's existing CLIP-area profile;
these are candidate embeddings, not claimed classifier accuracy.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import io
import json
from pathlib import Path
import tempfile

import onnx
import torch
from torchvision import models
from validation.model_inference.verify_cpu_inference import checked_inputs
from validation.model_inference.verify_native_onnx import run


ARCH = {"squeezenet1_1": (models.squeezenet1_1, 512),
        "convnext_tiny": (models.convnext_tiny, 768)}


class Pooled(torch.nn.Module):
    def __init__(self, model):
        super().__init__()
        self.features = model.features

    def forward(self, image):
        return self.features(image).mean(dim=(2, 3))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--architecture", choices=ARCH, required=True)
    for name in ("checkpoint", "repo", "probe", "output", "report"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--sha256", required=True)
    a = p.parse_args()
    if a.output.exists() or a.report.exists():
        raise ValueError("Refusing to overwrite existing artifacts")
    with a.checkpoint.open("rb") as stream:
        payload = stream.read(128*1024*1024+1)
    if len(payload)>128*1024*1024 or hashlib.sha256(payload).hexdigest()!=a.sha256:
        raise ValueError("Checkpoint digest or size mismatch")
    torch.manual_seed(0)
    torch.set_num_threads(1)
    torch.use_deterministic_algorithms(True)
    factory,dim=ARCH[a.architecture]
    model=factory(weights=None).cpu().eval()
    state=torch.load(io.BytesIO(payload),map_location="cpu",weights_only=True)
    expected=model.state_dict()
    if not isinstance(state,dict) or set(state)!=set(expected):
        raise ValueError("Unexpected checkpoint keys")
    for key,t in state.items():
        ref=expected[key]
        if type(t) is not torch.Tensor or t.shape!=ref.shape or t.dtype!=ref.dtype or t.layout!=torch.strided or not bool(torch.isfinite(t).all()):
            raise ValueError("Invalid checkpoint tensor: "+key)
    model.load_state_dict(state,strict=True)
    pooled=Pooled(model).eval()
    inputs=checked_inputs(json.loads((a.repo/"datasets/reference_corpora/natural-media.json").read_text()))
    with tempfile.TemporaryDirectory(prefix="extra-embedding-") as d:
        base=Path(d)
        graph_path=base/"model.onnx"
        torch.onnx.export(pooled,inputs[0:1],str(graph_path),opset_version=17,dynamo=False,
                          input_names=["image"],output_names=["embedding"])
        graph=onnx.load(str(graph_path),load_external_data=False)
        onnx.checker.check_model(graph)
        if any(t.data_location==onnx.TensorProto.EXTERNAL or t.external_data for t in graph.graph.initializer):
            raise ValueError("External initializer forbidden")
        graph_bytes=graph_path.read_bytes()
        if len(graph_bytes)>128*1024*1024:
            raise ValueError("Graph exceeds native size policy")
        sha=hashlib.sha256(graph_bytes).hexdigest()
        paths=[]
        for i,x in enumerate(inputs):
            path=base/f"{i}.f32"
            path.write_bytes(x.numpy().astype("<f4").tobytes())
            paths.append(path)
        with torch.inference_mode():
            reference=torch.cat([pooled(x.unsqueeze(0)) for x in inputs])
        if reference.shape!=(len(inputs),dim) or not bool(torch.isfinite(reference).all()) or not bool((reference.norm(dim=1)>0).all()):
            raise ValueError("Invalid reference output")
        common=[graph_path,len(graph_bytes),sha,dim,1,*paths]
        first=run(a.probe,common)
        if first!=run(a.probe,common):
            raise ValueError("Nonrepeatable native output")
        native=torch.tensor([[float(v) for v in line.split()] for line in first.splitlines()])
        if native.shape!=reference.shape or not torch.allclose(native,reference,atol=2e-4,rtol=2e-4):
            raise ValueError("Native parity failed")
        cosine=float(torch.nn.functional.cosine_similarity(native,reference).min())
        if cosine<.99999:
            raise ValueError("Native cosine parity failed")
        report={"architecture":a.architecture,"checkpoint_sha256":a.sha256,"onnx_sha256":sha,
                "dimensions":dim,"bytes":len(graph_bytes),"minimum_cosine":cosine,
                "maximum_abs_error":float((native-reference).abs().max()),"passed":True}
        with a.output.open("xb") as stream:
            stream.write(graph_bytes)
        with a.report.open("x",encoding="utf-8") as stream:
            json.dump(report,stream,indent=2,allow_nan=False)
        print(json.dumps(report))


if __name__=="__main__":
    main()
