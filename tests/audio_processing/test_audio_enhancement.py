
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from intelligence.audio_intelligence.audio_enhancement import enhance,read_pcm,write_pcm24,digest,loudness_gain

class EnhancementTests(unittest.TestCase):
    def test_denoise_and_hum(self):
        rate=16000;t=np.arange(rate*4)/rate
        clean=np.where(t>=.5,.23*np.sin(2*np.pi*437*t)+.13*np.sin(2*np.pi*893*t),0)
        clean=np.column_stack([clean,.7*clean])
        rng=np.random.default_rng(921)
        noisy=clean+.035*rng.normal(size=clean.shape)+.08*np.sin(2*np.pi*60*t)[:,None]+.025
        y,e=enhance(noisy,rate,dc=True,hum=60,noise_interval=(0,.45))
        a=np.mean((noisy[rate:]-clean[rate:])**2);b=np.mean((y[rate:]-clean[rate:])**2)
        self.assertLess(b,a/3)
        self.assertGreater(np.corrcoef(y[rate:,0],clean[rate:,0])[0,1],.97)
        self.assertFalse(e["subjective_improvement_proven"])
        self.assertEqual(y.shape,noisy.shape)
    def test_pcm24_and_boundaries(self):
        rate=8000;t=np.arange(rate*2)/rate
        x=(.2*np.sin(2*np.pi*331*t))[:,None];x[100:103]=1.
        x[300:350]=1.
        y,e=enhance(x,rate,repair=True,peak_db=-3.)
        self.assertEqual(e["short_clip_samples_repaired"],3)
        self.assertLessEqual(np.max(np.abs(y)),10**(-3/20)+1e-10)
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/"output.wav"
            write_pcm24(p,y,rate);before=digest(p);z,r=read_pcm(p)
            self.assertEqual(r,rate);self.assertLessEqual(np.max(np.abs(y-z)),1/8388608)
            with self.assertRaises(FileExistsError):write_pcm24(p,y,rate)
            self.assertEqual(digest(p),before)
        with self.assertRaises(ValueError):enhance(x,rate,noise_interval=(0,.01))
        with self.assertRaises(ValueError):enhance(x,rate)
        with self.assertRaises(ValueError):enhance(x*float("nan"),rate,dc=True)
    def test_isolated_clicks(self):
        rate=16000;t=np.arange(rate*2)/rate
        clean=(.1*np.sin(2*np.pi*120*t))[:,None];x=clean.copy()
        x[1000]=.9;x[12000]=-.9
        y,e=enhance(x,rate,declick=True)
        self.assertEqual(e["click_samples_repaired"],2)
        self.assertLess(np.mean((y-clean)**2),np.mean((x-clean)**2)/100)
        untouched,info=enhance(clean,rate,declick=True)
        self.assertEqual(info["click_samples_repaired"],0)
        self.assertTrue(np.array_equal(untouched,clean))
    def test_loudness_gain_bound(self):
        g,db=loudness_gain({"integrated_lufs":-28.,"true_peak_dbtp":-12.},-20.,-1.)
        self.assertAlmostEqual(db,8.)
        self.assertAlmostEqual(g,10**(.4))
        _,db=loudness_gain({"integrated_lufs":-28.,"true_peak_dbtp":-3.},-20.,-1.)
        self.assertAlmostEqual(db,1.9)
        with self.assertRaises(ValueError):loudness_gain({"integrated_lufs":None,"true_peak_dbtp":None},-20.,-1.)
if __name__=="__main__":unittest.main()
