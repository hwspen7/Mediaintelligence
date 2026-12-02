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
from PIL import Image,ImageCms
from image_precision_review import read_image,compare
from image_quality_precision import restoration_gate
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
        "real_gates":{k:"not_supplied" for k in ("matching_corpus","learned_local_features","real_restoration_models",
            "subjective_quality","high_bit_depth_color","large_library_precision")},"release_passed":False}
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
    for name,script in (("01_high_resolution_geometry","test_image_precision_review.py"),
        ("02_classical_restoration","test_image_restoration.py"),
        ("03_quality_reference_and_artifacts","test_image_quality_precision.py"),
        ("04_onnx_tiled_and_quality_runtime","test_image_model_precision.py")):
        check(name,lambda script=script:run([sys.executable,a.repo/"tools"/script,"-v"]))
    def roundtrip():
        rng=np.random.default_rng(83);clean=np.full((192,192,3),100,np.uint8);clean[40:150,50:140]=180
        degraded=np.clip(clean.astype(float)+rng.normal(0,9,clean.shape),0,255).astype(np.uint8)
        source=base/"source.png";out=base/"restored.png";evidence=base/"restored.json"
        profile=ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
        Image.fromarray(degraded).save(source,icc_profile=profile)
        before=digest(source)
        run([sys.executable,a.repo/"tools/image_restoration.py","--source",source,"--source-sha256",before,
            "--trusted-images","--noise",10,"--output",out,"--report",evidence])
        record=json.loads(evidence.read_text(encoding="utf-8"))
        gate=restoration_gate(clean,degraded,read_image(out))
        require(record["complete"] and record["source_sha256"]==before and record["output_sha256"]==digest(out)
            and digest(source)==before and gate["reference_improvement_supported"],"Restoration roundtrip quality/identity")
        with Image.open(out) as im:require(bool(im.info.get("icc_profile")),"Output ICC missing")
        return gate
    check("05_encoded_restoration_color_and_identity",roundtrip)
    def crop():
        from test_image_precision_review import texture
        x=texture(9);ev=compare(x,x[190:490,290:650].copy())
        require(ev["verified_containment"] and not ev["whole_image_equivalence_proven"],"Crop evidence")
        return ev
    check("06_small_crop_precision_evidence",crop)
    report["passed"]=len(report["cases"])==6 and all(x["passed"] for x in report["cases"].values());save()
    print(json.dumps({"passed":report["passed"],"release_passed":False,"report":str(a.output)}))
    if not report["passed"]:raise SystemExit(1)
if __name__=="__main__":main()
