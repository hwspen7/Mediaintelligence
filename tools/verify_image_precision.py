"""Consolidated image precision and quality engineering qualification."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import traceback
import numpy as np
from image_precision_review import read_image,compare
from quality_reference_review import digest,require

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("repo","scratch","output"):p.add_argument("--"+k,type=Path,required=True)
    a=p.parse_args()
    a.repo=a.repo.resolve(strict=True);a.scratch=a.scratch.resolve(strict=True)
    require(not a.output.exists(),"Report exists")
    base=Path(tempfile.mkdtemp(prefix="image-precision-",dir=a.scratch))
    report={"commit":subprocess.check_output(["git","-C",str(a.repo),"rev-parse","HEAD"],text=True).strip(),
        "scope":"image_precision_quality_engineering","cases":{},"fixture_directory":str(base),
        "real_gates":{k:"not_supplied" for k in ("matching_corpus","learned_local_features","ai_origin_model_and_corpus",
            "subjective_quality","high_bit_depth_color","large_library_precision","version_selection_corpus","verified_provenance")},"release_passed":False}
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
        ("08_learned_keypoint_runtime","test_image_learned_matching.py")):
        check(name,lambda script=script:run([sys.executable,a.repo/"tools"/script,"-v"]))
    def crop():
        from test_image_precision_review import texture
        x=texture(9);ev=compare(x,x[190:490,290:650].copy())
        require(ev["verified_containment"] and not ev["whole_image_equivalence_proven"],"Crop evidence")
        return ev
    check("09_small_crop_precision_evidence",crop)
    report["passed"]=len(report["cases"])==9 and all(x["passed"] for x in report["cases"].values());save()
    print(json.dumps({"passed":report["passed"],"release_passed":False,"report":str(a.output)}))
    if not report["passed"]:raise SystemExit(1)
if __name__=="__main__":main()
