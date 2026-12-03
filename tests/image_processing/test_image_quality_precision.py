
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import cv2
import numpy as np
from intelligence.image_forensics.image_quality_precision import diagnose,reference_metrics,restoration_gate
class QualityTests(unittest.TestCase):
    def test_reference_and_false_enhancement(self):
        rng=np.random.default_rng(43)
        a=rng.integers(20,230,(192,192,3),dtype=np.uint8)
        b=cv2.GaussianBlur(a,(9,9),1.5)
        m=reference_metrics(a,a)
        self.assertEqual(m["linear_rgb_mse"],0.)
        self.assertEqual(m["delta_e76_mean"],0.)
        self.assertTrue(restoration_gate(a,b,a)["reference_improvement_supported"])
        self.assertFalse(restoration_gate(a,a,b)["reference_improvement_supported"])
        with self.assertRaises(ValueError):reference_metrics(a,a[:64])
    def test_grid_and_origin_abstention(self):
        rng=np.random.default_rng(19)
        a=np.repeat(np.repeat(rng.integers(30,220,(16,16,1),dtype=np.uint8),8,0),8,1)
        a=np.repeat(a,3,2)
        e=diagnose(a)
        self.assertTrue(all(x["phase"]==0 and x["excess"]>2 for x in e["block_grid"]))
        self.assertFalse(e["native_resolution_proven"]);self.assertFalse(e["ai_origin_proven"])
if __name__=="__main__":unittest.main()
