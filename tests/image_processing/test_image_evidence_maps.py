
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import tempfile
from pathlib import Path
import unittest
import numpy as np
from intelligence.image_forensics.image_evidence_maps import quality_maps,registered_maps,export_group
class MapsTests(unittest.TestCase):
    def test_local_distortion(self):
        rng=np.random.default_rng(13);x=rng.integers(30,220,(256,256,3),dtype=np.uint8)
        y=x.copy();y[64:128,64:128]=0
        ys,xs,l=registered_maps(x,y,np.eye(3))
        self.assertEqual(l["difference"]["values"][0,0],0)
        self.assertGreater(l["difference"]["values"][1,1],.3)
        self.assertTrue(l["difference"]["valid"][1,1])
        self.assertFalse(l["match"]["valid"][1,1])
        with tempfile.TemporaryDirectory() as tmp:
            e=export_group(Path(tmp),"pair",y,ys,xs,l)
            with np.load(Path(tmp)/e["difference"]["numeric"],allow_pickle=False) as a:
                self.assertTrue(np.array_equal(a["valid"],l["difference"]["valid"]))
                self.assertEqual(a["x_edges"][-1],256)
    def test_hypothesis_mask(self):
        x=np.random.default_rng(31).integers(20,230,(256,256,3),dtype=np.uint8)
        _,_,r=registered_maps(x,x,np.eye(3),[[0,0],[127,0],[127,127],[0,127]])
        self.assertTrue(r["difference"]["valid"][0,0])
        self.assertFalse(r["difference"]["valid"][2:,:].any())
        self.assertFalse(r["difference"]["valid"][:,2:].any())
    def test_unknown_flat_and_outside(self):
        x=np.full((256,256,3),120,np.uint8)
        _,_,q=quality_maps(x)
        self.assertFalse(q["edge_width"]["valid"].any())
        _,_,r=registered_maps(x,x,np.array([[1,0,128],[0,1,0],[0,0,1.]]))
        self.assertFalse(r["difference"]["valid"][:,:2].any())
        self.assertFalse(r["match"]["valid"].any())
if __name__=="__main__":unittest.main()
