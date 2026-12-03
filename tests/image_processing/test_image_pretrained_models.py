
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import numpy as np
from intelligence.image_forensics.image_pretrained_models import local_features,iqa_score
class PretrainedAdapterTests(unittest.TestCase):
    def test_coordinate_and_descriptor_contract(self):
        x=np.full((128,128,3),128,np.uint8)
        def predictor(v):
            p=np.array([[20,20],[80,80],[200,200]],float);d=np.ones((3,256),np.float32);s=np.array([.8,.7,.9])
            return p,d,s
        p,d=local_features(x,predictor)
        self.assertEqual(p.shape,(2,2));self.assertEqual(d.shape,(2,256))
        self.assertTrue(np.allclose(np.linalg.norm(d,axis=1),1))
    def test_fixed_iqa_preprocessing(self):
        from types import SimpleNamespace as N
        class Session:
            def get_inputs(self):return [N(name="x",type="tensor(float)",shape=[1,3,224,224])]
            def get_outputs(self):return [N(name="y")]
            def run(self,names,inputs):return [np.array([inputs["x"].mean()])]
        r=iqa_score(np.full((224,224,3),255,np.uint8),Session(),"maniqa")
        self.assertEqual(r["mean"],1.);self.assertFalse(r["calibrated_mos"])
if __name__=="__main__":unittest.main()
