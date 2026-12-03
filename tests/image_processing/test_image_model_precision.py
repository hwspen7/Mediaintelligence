
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from intelligence.image_forensics.image_model_precision import session_for,restore,score
from intelligence.perceptual_quality.quality_reference_review import digest
class ModelTests(unittest.TestCase):
    def test_real_onnx_tiles(self):
        import onnx
        from onnx import helper,TensorProto
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"identity.onnx";shape=[1,3,64,64]
            graph=helper.make_graph([helper.make_node("Identity",["x"],["y"])],"identity",
                [helper.make_tensor_value_info("x",TensorProto.FLOAT,shape)],
                [helper.make_tensor_value_info("y",TensorProto.FLOAT,shape)])
            onnx.save(helper.make_model(graph,opset_imports=[helper.make_opsetid("",17)],ir_version=9),path)
            sess=session_for(path,digest(path));x=np.random.default_rng(22).integers(0,256,(157,183,3),dtype=np.uint8)
            data={"kind":"restoration","tile":64,"scale":1,"mean":[0]*3,"std":[1]*3,"output_encoding":"rgb_unit_srgb"}
            y,e=restore(x,sess,data)
            self.assertTrue(np.array_equal(x,y));self.assertGreater(e["tiles"],1)
            self.assertFalse(e["original_detail_recovered"])
            with self.assertRaises(ValueError):session_for(path,"0"*64)
            with self.assertRaises(ValueError):restore(x,sess,data|{"scale":2})
    def test_real_onnx_score(self):
        import onnx
        from onnx import helper,TensorProto
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"score.onnx"
            graph=helper.make_graph([helper.make_node("ReduceMean",["x"],["y"],keepdims=0)],"score",
                [helper.make_tensor_value_info("x",TensorProto.FLOAT,[1,3,64,64])],
                [helper.make_tensor_value_info("y",TensorProto.FLOAT,[])])
            onnx.save(helper.make_model(graph,opset_imports=[helper.make_opsetid("",17)],ir_version=9),path)
            s=session_for(path,digest(path));x=np.full((128,128,3),128,np.uint8)
            e=score(x,s,{"kind":"quality","tile":64,"mean":[0]*3,"std":[1]*3})
            self.assertAlmostEqual(e["mean"],128/255,places=5)
            self.assertFalse(e["calibrated_mos"])
if __name__=="__main__":unittest.main()
