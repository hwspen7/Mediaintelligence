
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import tempfile
from pathlib import Path
import numpy as np
from intelligence.image_forensics.image_learned_matching import describe
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import digest

class LearnedTests(unittest.TestCase):
    def test_onnx_keypoints(self):
        import onnx
        from onnx import helper,TensorProto,numpy_helper
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"keypoints.onnx"
            p=np.stack(np.meshgrid(np.arange(8,120,16),np.arange(8,120,16)),axis=-1).reshape(-1,2)[:32].astype(np.float32)[None]
            d=np.eye(32,dtype=np.float32)[None];s=np.ones((1,32),np.float32)
            values=[("p",p),("d",d),("s",s)]
            g=helper.make_graph([helper.make_node("Constant",[],[n],value=numpy_helper.from_array(v)) for n,v in values],
                "contract",[helper.make_tensor_value_info("x",TensorProto.FLOAT,[1,1,128,128])],
                [helper.make_tensor_value_info(n,TensorProto.FLOAT,list(v.shape)) for n,v in values])
            onnx.save(helper.make_model(g,opset_imports=[helper.make_opsetid("",17)],ir_version=9),path)
            x=np.full((128,128,3),128,np.uint8)
            m={"schema":1,"kind":"sparse_local_descriptor","tile":128,"points":32,"dimensions":32,"channels":1}
            q,e=describe(x,session_for(path,digest(path)),m)
            self.assertEqual(q.shape,(32,2));self.assertEqual(e.shape,(32,32))
            self.assertTrue(np.allclose(np.linalg.norm(e,axis=1),1))
if __name__=="__main__":unittest.main()
