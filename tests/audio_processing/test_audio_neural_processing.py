
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from intelligence.audio_intelligence.audio_neural_processing import overlap_process

class NeuralStreamTests(unittest.TestCase):
    def test_long_overlap_and_negative(self):
        rate=8000;x=np.random.default_rng(19).normal(0,.1,(rate*135+17,1)).astype(np.float32)
        with tempfile.TemporaryDirectory() as tmp:
            out=[np.memmap(Path(tmp)/str(i),dtype="<f4",mode="w+",shape=x.shape) for i in range(2)]
            try:
                overlap_process(x,out,rate,rate*2,lambda y:np.stack([.25*y,.75*y]))
                self.assertLess(np.max(np.abs(out[0]+out[1]-x)),1e-7)
                self.assertLess(np.max(np.abs(out[0]-.25*x)),1e-7)
                with self.assertRaises(ValueError):overlap_process(x,out,rate,rate*2,lambda y:np.zeros((1,1,1)))
            finally:
                for y in out:y._mmap.close()
    def test_real_onnx_execution(self):
        import onnx
        from onnx import helper,TensorProto,numpy_helper
        from intelligence.audio_intelligence.audio_neural_processing import waveform
        rate=8000;n=rate*2
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);model=root/"waveform.onnx"
            graph=helper.make_graph([
                helper.make_node("Mul",["x","gain"],["scaled"]),
                helper.make_node("Unsqueeze",["scaled","axis"],["y"])],
                "bounded-waveform-fixture",[helper.make_tensor_value_info("x",TensorProto.FLOAT,[1,1,n])],
                [helper.make_tensor_value_info("y",TensorProto.FLOAT,[1,1,1,n])],
                [numpy_helper.from_array(np.array(.5,dtype=np.float32),name="gain"),
                 numpy_helper.from_array(np.array([1],dtype=np.int64),name="axis")])
            onnx.save(helper.make_model(graph,opset_imports=[helper.make_opsetid("",17)],ir_version=9),model)
            names,block,predict=waveform(model,rate,1,{"rate":rate,"channels":1,"outputs":["fixture"],"block_samples":n})
            self.assertEqual(names,["fixture"]);self.assertEqual(block,n)
            x=np.random.default_rng(9).normal(0,.1,(n,1)).astype(np.float32)
            self.assertTrue(np.array_equal(predict(x),.5*x[None]))
if __name__=="__main__":unittest.main()
