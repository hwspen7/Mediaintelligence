
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import tempfile
from pathlib import Path
import numpy as np
from intelligence.image_forensics.image_binary_forensics import preprocess,score
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import digest
class BinaryTests(unittest.TestCase):
    def test_preprocessing_and_onnx(self):
        import onnx
        from onnx import helper,TensorProto,numpy_helper
        x=np.full((480,640,3),128,np.uint8)
        p=preprocess(x);self.assertEqual(p.shape,(1,3,384,384))
        self.assertAlmostEqual(float(p[0,0,100,100]),(128/255-.485)/.229,places=5)
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"fixture.onnx"
            g=helper.make_graph([helper.make_node("Constant",[],["y"],value=numpy_helper.from_array(np.array([[2.]],np.float32)))],
                "fixture",[helper.make_tensor_value_info("x",TensorProto.FLOAT,[1,3,384,384])],
                [helper.make_tensor_value_info("y",TensorProto.FLOAT,[1,1])])
            onnx.save(helper.make_model(g,opset_imports=[helper.make_opsetid("",17)],ir_version=9),path)
            self.assertAlmostEqual(score(x,session_for(path,digest(path))),.880797078,places=7)
if __name__=="__main__":unittest.main()
