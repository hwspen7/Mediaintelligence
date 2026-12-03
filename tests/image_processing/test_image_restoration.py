
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import cv2
import numpy as np
from intelligence.image_forensics.image_restoration import restore,linear,srgb,fuse
class RestorationTests(unittest.TestCase):
    def test_noise(self):
        rng=np.random.default_rng(3)
        a=np.full((128,128,3),120,np.uint8);a[30:80,40:90]=180
        b=np.clip(a.astype(float)+rng.normal(0,9,a.shape),0,255).astype(np.uint8)
        y,e=restore(b,noise=10)
        mse=lambda v:np.mean((v.astype(float)-a)**2)
        self.assertLess(mse(y),mse(b)*.6)
        self.assertFalse(e["original_detail_recovered"])
    def test_deblur(self):
        a=np.zeros((128,128,3),np.uint8);a[25:95,35:90]=180
        b=srgb(cv2.GaussianBlur(linear(a),(9,9),1.4))
        y,_=restore(b,blur_sigma=1.4)
        self.assertLess(np.mean((linear(y)-linear(a))**2),np.mean((linear(b)-linear(a))**2))
    def test_controls_and_fusion(self):
        rng=np.random.default_rng(9);a=rng.integers(50,200,(96,96,3),dtype=np.uint8)
        b,e=restore(a,exposure=.5,white=(1.1,1.,.9),scale=2)
        self.assertEqual(b.shape,(192,192,3))
        self.assertTrue(np.array_equal(fuse([a,a,a]),a))
        with self.assertRaises(ValueError):restore(a,scale=9)
        with self.assertRaises(ValueError):restore(a)
        with self.assertRaises(ValueError):restore(a,mask=np.ones(a.shape[:2],np.uint8))
if __name__=="__main__":unittest.main()
