
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import numpy as np
from validation.audio_precision.verify_audio_production import edit_distance,tokens,macro_classification,si_sdr,group_summary
class MetricsTests(unittest.TestCase):
    def test_transcript(self):
        self.assertEqual(edit_distance(tokens("Hello, world!", "word"),tokens("hello there world","word")),1)
        self.assertEqual(edit_distance(tokens("\u4f60\u597d\u4e16\u754c","character"),tokens("\u4f60\u597d","character")),2)
    def test_classification(self):
        r=macro_classification([({"a"},{"a"}),({"b"},{"b"}),({"a"},{"a","b"})])
        self.assertAlmostEqual(r["per_class"]["b"]["f1"],2/3)
        self.assertAlmostEqual(r["macro_f1"],5/6)
    def test_si_sdr(self):
        rng=np.random.default_rng(83);a=rng.normal(size=16000);noise=rng.normal(size=16000)
        self.assertGreater(si_sdr(a,a+.05*noise),si_sdr(a,a+.5*noise)+15)
        self.assertAlmostEqual(si_sdr(a,a+.05*noise),si_sdr(a,2*(a+.05*noise)),places=8)
        with self.assertRaises(ValueError):si_sdr(a,np.zeros_like(a))
    def test_group_balance(self):
        r=group_summary([("a",1)]*100+[("b",3)])
        self.assertEqual(r["mean"],2)
        self.assertEqual(r["groups"],2)
if __name__=="__main__":unittest.main()
