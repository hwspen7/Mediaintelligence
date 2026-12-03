
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from intelligence.image_forensics.image_localization import infer,mask_metrics,export
from intelligence.image_forensics.image_model_precision import session_for
from intelligence.perceptual_quality.quality_reference_review import digest
class LocalizationTests(unittest.TestCase):
    def test_actual_dense_onnx_and_overlap(self):
        import onnx
        from onnx import helper,TensorProto,numpy_helper
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);p=root/"fixture.onnx"
            g=helper.make_graph([helper.make_node("ReduceMean",["x"],["a"],axes=[1],keepdims=1),
                helper.make_node("Mul",["a","k"],["b"]),helper.make_node("Sub",["b","c"],["y"])],
                "fixture",[helper.make_tensor_value_info("x",TensorProto.FLOAT,[1,3,64,64])],
                [helper.make_tensor_value_info("y",TensorProto.FLOAT,[1,1,64,64])],
                [numpy_helper.from_array(np.array(20.,np.float32),name="k"),
                 numpy_helper.from_array(np.array(10.,np.float32),name="c")])
            onnx.save(helper.make_model(g,opset_imports=[helper.make_opsetid("",17)],ir_version=9),p)
            x=np.zeros((157,183,3),np.uint8);x[40:112,52:130]=255
            m={"schema":1,"kind":"manipulation_mask_logits","tile":64,"mean":[0]*3,"std":[1]*3}
            s=infer(x,session_for(p,digest(p)),m)
            self.assertEqual(s.shape,x.shape[:2])
            self.assertEqual(mask_metrics(s,x[:,:,0]>0,.5)["iou"],1.)
            e=export(x,s,root/"out");self.assertFalse(e["localization_qualified"])
            self.assertEqual(mask_metrics(s,np.zeros(s.shape,bool),.5)["fp"],72*78)
if __name__=="__main__":unittest.main()
