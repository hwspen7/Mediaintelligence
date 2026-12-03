
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import numpy as np
from intelligence.image_forensics.image_compression_forensics import coefficient_evidence,displaced_grid_evidence
class CompressionTests(unittest.TestCase):
    def test_aligned_quantization_pattern(self):
        rng=np.random.default_rng(19);y=np.zeros((64,64,8,8),np.int16);qt=np.full((8,8),3,np.int16)
        k=rng.integers(1,13,(64,64));y[:,:,0,1]=4*k
        e=coefficient_evidence(y,qt)
        self.assertEqual(e["frequencies"][0]["frequency"],[0,1])
        candidates=e["frequencies"][0]["top_hypotheses"]
        self.assertTrue(any(v["previous_step_candidate"]==12 for v in candidates),candidates)
        self.assertGreater(candidates[0]["hole_excess"],.3)
        self.assertFalse(e["compression_history_proven"])
        self.assertEqual(coefficient_evidence(np.zeros_like(y),qt)["frequencies"],[])
    def test_displaced_grid(self):
        rng=np.random.default_rng(31)
        x=np.repeat(np.repeat(rng.integers(20,235,(40,40,1),dtype=np.uint8),8,0),8,1)
        x=np.repeat(x,3,2)[3:259,5:261].copy()
        e=displaced_grid_evidence(x)
        self.assertEqual(e["axes"][0]["phases"][0]["phase"],3)
        self.assertEqual(e["axes"][1]["phases"][0]["phase"],5)
        self.assertFalse(e["nonaligned_double_jpeg_proven"])
    def test_invalid(self):
        with self.assertRaises(ValueError):coefficient_evidence(np.zeros((4,4)),np.ones((8,8)))
if __name__=="__main__":unittest.main()
