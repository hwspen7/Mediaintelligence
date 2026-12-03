
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import numpy as np
from intelligence.audio_intelligence.audio_source_separation import harmonic_percussive

class SeparationTests(unittest.TestCase):
    def test_harmonic_percussive(self):
        rate=16000;t=np.arange(4*rate)/rate
        h=.2*np.sin(2*np.pi*440*t)+.1*np.sin(2*np.pi*880*t)
        p=np.zeros(len(t));rng=np.random.default_rng(42)
        for i in range(rate//2,len(t)-512,rate//2):
            p[i:i+384]=rng.normal(0,.15,384)*np.exp(-np.arange(384)/64)
        x=np.column_stack([h+p,.6*(h+p)])
        out,e=harmonic_percussive(x,rate)
        self.assertLess(np.max(np.abs(out.sum(0)-x)),1e-12)
        self.assertLess(np.mean((out[0,:,0]-h)**2),np.mean(p*p)*.5)
        self.assertLess(np.mean((out[1,:,0]-p)**2),np.mean(h*h)*.1)
        self.assertLess(np.max(np.abs(out[:,:,1]-.6*out[:,:,0])),1e-12)
        self.assertFalse(e["independent_source_identity_proven"])
    def test_invalid(self):
        with self.assertRaises(ValueError):harmonic_percussive(np.zeros((100,1)),16000)
if __name__=="__main__":unittest.main()
