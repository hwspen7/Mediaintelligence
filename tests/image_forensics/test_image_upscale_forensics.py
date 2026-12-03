
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import cv2
import numpy as np
from intelligence.image_forensics.image_upscale_forensics import phase_evidence,analyze
class UpscaleTests(unittest.TestCase):
    def test_phase_and_abstention(self):
        x=np.random.default_rng(64).integers(20,235,(128,128,3),dtype=np.uint8)
        z=cv2.resize(x,None,fx=2,fy=2,interpolation=cv2.INTER_NEAREST)
        a=phase_evidence(z);b=phase_evidence(x)
        self.assertTrue(all(r["supported"] for r in a))
        self.assertTrue(all(r["periods"][0]["phase_modulation"]>.8 for r in a))
        self.assertTrue(all(r["periods"][0]["phase_modulation"]<.2 for r in b))
        self.assertFalse(analyze(z)["ai_upscale_proven"])
        self.assertTrue(all(not r["supported"] for r in phase_evidence(np.full((128,128,3),120,np.uint8))))
if __name__=="__main__":unittest.main()
