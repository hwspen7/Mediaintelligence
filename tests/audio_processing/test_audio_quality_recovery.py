
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import numpy as np
from intelligence.audio_intelligence.audio_quality_recovery import declip,dereverb

class RecoveryTests(unittest.TestCase):
    def test_clipping_constraints(self):
        rate=8000;t=np.arange(2*rate)/rate
        clean=(1.2*np.sin(2*np.pi*211*t))[:,None]
        clipped=np.clip(clean,-.98,.98)
        y,e=declip(clipped,rate)
        known=np.abs(clipped)<.98
        self.assertTrue(np.array_equal(y[known],clipped[known]))
        self.assertGreater(e["estimated_samples"],0)
        self.assertTrue(np.all(np.isfinite(y)))
        self.assertLessEqual(np.max(np.abs(y)),2)
        with self.assertRaises(ValueError):declip(clipped,rate,max_ms=100)
    def test_dereverb_contract(self):
        rate=8000;rng=np.random.default_rng(42)
        x=rng.normal(0,.05,(rate*2,1));x[1600:]+=.35*x[:-1600]
        y,e=dereverb(x,rate)
        self.assertEqual(y.shape,x.shape)
        self.assertTrue(np.isfinite(y).all())
        self.assertFalse(e["subjective_improvement_proven"])
        with self.assertRaises(ValueError):dereverb(x,rate,taps=100)
if __name__=="__main__":unittest.main()
