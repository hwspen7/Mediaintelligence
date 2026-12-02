import unittest
import numpy as np
from audio_polyphonic_review import compare,peaks,RATE

def music(seed):
    rng=np.random.default_rng(seed);out=[]
    t=np.arange(2048)/RATE
    for i in range(36):
        bins=rng.choice(np.arange(12,150,5),size=3,replace=False)
        out.append(sum(.09*np.sin(2*np.pi*b*RATE/512*t) for b in bins))
    return np.concatenate(out)[:,None]

class PolyphonicTests(unittest.TestCase):
    def test_mixture_and_negative(self):
        source=music(4);interference=music(19)
        target=source+.8*interference
        a=peaks(source,RATE)
        r=compare(a,peaks(target,RATE))
        self.assertTrue(r["verified"],r)
        self.assertGreater(r["verified_target_fraction"],.8)
        self.assertFalse(compare(a,peaks(interference,RATE))["verified"])
        with self.assertRaises(ValueError):compare(a,peaks(target,RATE),max_work=1)
    def test_shift(self):
        source=music(6);target=np.concatenate([np.zeros((2048,1)),source])
        r=compare(peaks(source,RATE),peaks(target,RATE))
        self.assertTrue(r["verified"],r)
        self.assertAlmostEqual(r["segments"][0]["offset_hops"],16,delta=4)
if __name__=="__main__":unittest.main()
