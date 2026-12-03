"""Consolidated image precision and quality engineering validation."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))
from infrastructure.repository_paths import TOOL_PATHS

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import traceback
import numpy as np
from PIL import Image
from intelligence.image_forensics.image_precision_review import read_image,compare
from intelligence.perceptual_quality.quality_reference_review import digest,require

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("repo","scratch","output"):p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--build",type=Path,required=True,help="Windows Release build for actual isolated RGB qualification")
    a=p.parse_args()
    a.repo=a.repo.resolve(strict=True);a.scratch=a.scratch.resolve(strict=True)
    require(not a.output.exists(),"Report exists")
    base=Path(tempfile.mkdtemp(prefix="image-precision-",dir=a.scratch))
    report={"commit":subprocess.check_output(["git","-C",str(a.repo),"rev-parse","HEAD"],text=True).strip(),
        "scope":"image_precision_quality_engineering","cases":{},"fixture_directory":str(base),
        "real_gates":{k:"not_supplied" for k in ("matching_corpus","learned_local_features","ai_origin_model_and_corpus",
            "subjective_quality","high_bit_depth_color","large_library_precision","version_selection_corpus","verified_provenance",
            "localization_masks","binary_ai_generalization","ai_upscale","compression_history","sandbox_stress","desktop_interaction")},"release_passed":False}
    def save():
        temp=a.output.with_suffix(".tmp")
        temp.write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8");temp.replace(a.output)
    def check(name,fn):
        print("Running:",name,flush=True);start=time.monotonic()
        try:row={"passed":True,"evidence":fn()}
        except Exception as e:row={"passed":False,"error":str(e),"traceback":traceback.format_exc()}
        row["seconds"]=time.monotonic()-start;report["cases"][name]=row;save()
        print(name,"PASS" if row["passed"] else "FAIL",flush=True)
    def run(args):
        p=subprocess.run(list(map(str,args)),capture_output=True,timeout=600)
        evidence=(p.stdout+p.stderr).decode("utf-8",errors="replace")
        require(p.returncode==0,f"Exit {p.returncode}: {evidence[-16000:]}")
        return evidence
    for name,script in (("01_high_resolution_geometry_and_incremental_index","test_image_precision_review.py"),
        ("02_quality_reference_and_artifacts","test_image_quality_precision.py"),
        ("03_onnx_quality_runtime","test_image_model_precision.py"),
        ("04_ai_origin_forensics","test_image_forensics.py"),
        ("05_version_selection_and_abstention","test_image_version_review.py"),
        ("06_forensic_calibration","test_image_forensic_calibration.py"),
        ("07_high_depth_color_metrics","test_image_color_precision.py"),
        ("08_learned_keypoint_runtime","test_image_learned_matching.py"),
        ("10_spatial_heatmap_numeric_masks","test_image_evidence_maps.py"),
        ("11_provenance_state_policy","test_image_provenance.py"),
        ("12_binary_ai_runtime","test_image_binary_forensics.py"),
        ("13_jpeg_quantization_hypotheses","test_image_compression_forensics.py"),
        ("14_dense_localization_onnx","test_image_localization.py"),
        ("15_independent_production_metrics","test_image_production.py"),
        ("17_resampling_phase_and_detail","test_image_upscale_forensics.py"),
        ("18_named_model_adapter_contracts","test_image_pretrained_models.py"),
        ("19_native_rgb_protocol","test_image_native_pixels.py")):
        check(name,lambda script=script:run([sys.executable,a.repo/TOOL_PATHS[script],"-v"]))
    def crop():
        from tests.image_processing.test_image_precision_review import texture
        x=texture(9);ev=compare(x,x[190:490,290:650].copy())
        require(ev["verified_containment"] and not ev["whole_image_equivalence_proven"],"Crop evidence")
        return ev
    check("09_small_crop_precision_evidence",crop)
    def heatmap_roundtrip():
        x=np.random.default_rng(36).integers(20,230,(256,256,3),dtype=np.uint8)
        path=base/"source.png";Image.fromarray(x).save(path);sha=digest(path)
        out=base/"evidence"
        run([sys.executable,a.repo/"intelligence/image_forensics/image_evidence_maps.py","--source",path,"--source-sha256",sha,
            "--reference",path,"--reference-sha256",sha,"--output",out,"--trusted-images"])
        e=json.loads((out/"evidence.json").read_text(encoding="utf-8"))
        require(e["complete"] and e["source_sha256"]==sha and e["reference_sha256"]==sha and
            e["registration"]["identical_decoded_pixels"] and digest(path)==sha,"Heatmap source identity")
        layers=list(e["quality"].values())+list(e["registered"][0].values())
        for v in layers:
            require(digest(out/v["numeric"])==v["numeric_sha256"] and digest(out/v["overlay"])==v["overlay_sha256"],"Heatmap output identity")
            with np.load(out/v["numeric"],allow_pickle=False) as n:
                require(n["values"].shape==n["valid"].shape and np.isfinite(n["values"]).all() and
                    n["valid"].dtype==np.bool_ and n["y_edges"][-1]==256 and n["x_edges"][-1]==256,"Heatmap numeric geometry")
        with np.load(out/e["registered"][0]["difference"]["numeric"],allow_pickle=False) as n:
            require(n["valid"].all() and np.max(n["values"])==0,"Exact image difference")
        return {"layers":len(layers),"output":str(out),"source_sha256":sha,"source_unchanged":True}
    check("16_encoded_heatmap_roundtrip",heatmap_roundtrip)
    def isolated_heatmap():
        from intelligence.image_forensics.image_native_pixels import decode
        exe=a.build/"Release";cli=exe/"media_cli.exe";worker=exe/"media_bmp_worker.exe"
        require(cli.is_file() and worker.is_file(),"Native Windows Release artifacts not built")
        ws=base/"native-workspace";run([cli,"workspace-init",ws])
        x=np.random.default_rng(19).integers(16,240,(128,192,3),dtype=np.uint8)
        path=base/"native.bmp";Image.fromarray(x).save(path);sha=digest(path)
        cs,ws_sha=digest(cli),digest(worker)
        y=decode(path,sha,cli,cs,worker,ws_sha,ws)
        require(np.array_equal(x,y),"Native RGB pixel parity")
        try:decode(path,"0"*64,cli,cs,worker,ws_sha,ws)
        except ValueError:pass
        else:raise ValueError("Wrong source hash accepted")
        out=base/"native-evidence"
        run([sys.executable,a.repo/"intelligence/image_forensics/image_evidence_maps.py","--source",path,"--source-sha256",sha,
            "--reference",path,"--reference-sha256",sha,"--output",out,
            "--native-cli",cli,"--native-cli-sha256",cs,"--native-worker",worker,
            "--native-worker-sha256",ws_sha,"--native-workspace",ws])
        record=json.loads((out/"evidence.json").read_text(encoding="utf-8"))
        require(record["complete"] and record["decode_policy"]=="native_appcontainer_rgb8" and
            record["registration"]["identical_decoded_pixels"] and digest(path)==sha,"Isolated heatmap evidence")
        for row in record["quality"].values():
            require(digest(out/row["numeric"])==row["numeric_sha256"] and digest(out/row["overlay"])==row["overlay_sha256"],"Output integrity")
        return {"pixel_parity":True,"source_unchanged":True,"native_cli_sha256":cs,"worker_sha256":ws_sha,
            "output":str(out),"scope":"actual_native_appcontainer_decode_and_rgb8_heatmaps"}
    check("20_native_appcontainer_heatmap_roundtrip",isolated_heatmap)
    report["passed"]=len(report["cases"])==20 and all(x["passed"] for x in report["cases"].values());save()
    print(json.dumps({"passed":report["passed"],"release_passed":False,"report":str(a.output)}))
    if not report["passed"]:raise SystemExit(1)
if __name__=="__main__":main()
