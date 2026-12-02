import tempfile
from pathlib import Path
import unittest
import numpy as np
from audio_neural_processing import overlap_process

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
if __name__=="__main__":unittest.main()
