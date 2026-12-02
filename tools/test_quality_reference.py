import unittest
import numpy as np
from quality_reference_review import resize,spatial,detail_evidence,pq_nits,hdr_luminance,display_profile,display_luma

class QualityReferenceTests(unittest.TestCase):
    def test_identity_and_degraded(self):
        rng=np.random.default_rng(6)
        a=rng.random((177,193),dtype=np.float32)
        exact=spatial(a,a)
        self.assertEqual(exact["mse"],0)
        self.assertIsNone(exact["psnr_db"])
        self.assertAlmostEqual(exact["ssim"],1,places=6)
        self.assertAlmostEqual(exact["ms_ssim"],1,places=6)
        degraded=spatial(a,np.clip(a*.7+.1,0,1))
        self.assertGreater(degraded["mse"],0)
        self.assertLess(degraded["ssim"],exact["ssim"])
        self.assertLess(degraded["ms_ssim"],exact["ms_ssim"])
    def test_fractional_area(self):
        x=np.array([[0.,1.,0.],[0.,1.,0.]],dtype=np.float32)
        np.testing.assert_allclose(resize(x,(1,2)),[[1/3,1/3]],atol=1e-7)
        np.testing.assert_allclose(resize(np.ones((5,7)),(3,11)),1)
    def test_resolution_provenance(self):
        rng=np.random.default_rng(1)
        a=rng.random((160,192),dtype=np.float32)
        up=resize(resize(a,(80,96)),a.shape)
        original=detail_evidence(a,a);distorted=detail_evidence(a,up)
        self.assertAlmostEqual(original["highband_correlation"],1)
        self.assertLess(distorted["highband_energy_ratio"],.5)
        self.assertFalse(distorted["native_origin_proven"])
    def test_hdr_anchors(self):
        self.assertAlmostEqual(float(pq_nits(np.array([1.]))[0]),10000,places=5)
        self.assertAlmostEqual(float(pq_nits(np.array([.5080784215]))[0]),100,places=4)
        self.assertAlmostEqual(float(hdr_luminance(np.ones((1,1,3)),"arib-std-b67")[0,0]),1000,places=3)
        data={"schema":1,"display_id":"synthetic","instrument":"synthetic","measured_at":"fixture",
            "provenance":"synthetic not measured","peak_nits":1000,"black_nits":0,
            "drive_nits":[0,10,100,500,1000,10000],"measured_nits":[0,10,100,500,1000,1000],
            "validation":[[5,5],[50,50],[750,750]]}
        p=display_profile(data)
        np.testing.assert_allclose(display_luma(np.array([0,1000,10000]),p),[0,1,1])
        data["validation"]=[[5,5],[50,50],[750,100]]
        with self.assertRaises(ValueError):display_profile(data)

if __name__=="__main__":unittest.main()
