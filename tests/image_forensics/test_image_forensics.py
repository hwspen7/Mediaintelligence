
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from PIL import Image,PngImagePlugin
from intelligence.image_forensics.image_forensics import analyze,model_scores,assessment,calibrated_assessment,CLASSES
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import digest

class ForensicsTests(unittest.TestCase):
    def test_metadata_not_proof(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/"x.png";info=PngImagePlugin.PngInfo();info.add_text("Software","AI Generator")
            Image.fromarray(np.full((128,128,3),128,np.uint8)).save(p,pnginfo=info)
            r=analyze(p)
            self.assertEqual(r["metadata"]["declared_text"]["Software"],"AI Generator")
            self.assertEqual(r["conclusion"],"undetermined")
            self.assertFalse(r["ai_origin_proven"]);self.assertFalse(r["metadata"]["claims_authenticated"])
    def test_actual_onnx_scores_not_verdict(self):
        import onnx
        from onnx import helper,TensorProto,numpy_helper
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/"detector.onnx"
            g=helper.make_graph([helper.make_node("Constant",[],["y"],
                value=numpy_helper.from_array(np.array([[0,0,20,0]],np.float32)))],"fixture",
                [helper.make_tensor_value_info("x",TensorProto.FLOAT,[1,3,64,64])],
                [helper.make_tensor_value_info("y",TensorProto.FLOAT,[1,4])])
            onnx.save(helper.make_model(g,opset_imports=[helper.make_opsetid("",17)],ir_version=9),p)
            s=model_scores(np.full((128,128,3),128,np.uint8),session_for(p,digest(p)),
                {"schema":1,"kind":"image_origin_classifier","classes":list(CLASSES),"tile":64,"mean":[0]*3,"std":[1]*3})
            self.assertGreater(s["mean_scores"][2],.99)
            self.assertEqual(assessment(s)["conclusion"],"undetermined")
    def test_domain_and_abstention(self):
        record={"schema":1,"qualified":True,"independent_evidence_attested":True,"model_sha256":"a","manifest_sha256":"b","domain":"fixture",
            "thresholds":[.9]*4,"heldout":{"classes":{v:{"precision_lower95":.95,"group_recall":.8} for v in CLASSES}}}
        score={"mean_scores":[.01,.01,.97,.01],"view_disagreement":False}
        e=calibrated_assessment(score,record,"a","b","fixture")
        self.assertEqual(e["conclusion"],"model_indicates_ai_generated")
        self.assertFalse(e["ai_origin_proven"])
        with self.assertRaises(ValueError):calibrated_assessment(score,record,"a","b","other")
        self.assertEqual(calibrated_assessment(score|{"view_disagreement":True},record,"a","b","fixture")["conclusion"],"undetermined")
if __name__=="__main__":unittest.main()
