
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import numpy as np
from intelligence.perceptual_quality.quality_reference_review import resize,spatial,detail_evidence,pq_nits,hdr_luminance,display_profile,display_luma,compare_media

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

    def test_encoded_reference_and_missing_pts(self):
        ffmpeg=shutil.which("ffmpeg");ffprobe=shutil.which("ffprobe")
        if not ffmpeg or not ffprobe:
            if os.environ.get("MEDIA_QUALITY_REQUIRE_FFMPEG")=="1":self.fail("Independent decoder required")
            self.skipTest("Independent FFmpeg unavailable")
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);original=root/"original.mkv";drop=root/"drop.mkv";compressed=root/"compressed.mp4"
            rng=np.random.default_rng(37)
            raw=rng.integers(0,256,(12,192,192,3),dtype=np.uint8).tobytes()
            common=[ffmpeg,"-v","error","-nostdin","-threads","1","-filter_threads","1"]
            tags=["-colorspace","bt709","-color_primaries","bt709","-color_trc","bt709","-color_range","tv"]
            subprocess.run(common+["-f","rawvideo","-pix_fmt","rgb24","-s","192x192","-r","25","-i","-",
                "-vf","scale=out_color_matrix=bt709,format=yuv420p,setparams=range=limited:color_primaries=bt709:color_trc=bt709:colorspace=bt709",
                "-pix_fmt","yuv420p","-c:v","ffv1",*tags,str(original)],input=raw,check=True,timeout=60)
            subprocess.run(common+["-i",str(original),"-vf","select=not(between(n\\,5\\,6))","-fps_mode","passthrough",
                "-c:v","ffv1","-pix_fmt","yuv420p",*tags,str(drop)],check=True,timeout=60)
            subprocess.run(common+["-i",str(original),"-c:v","libx264","-crf","38","-pix_fmt","yuv420p",
                *tags,str(compressed)],check=True,timeout=60)
            exact=compare_media(ffmpeg,ffprobe,original,original,32,120)
            missing=compare_media(ffmpeg,ffprobe,original,drop,32,120)
            degraded=compare_media(ffmpeg,ffprobe,original,compressed,32,120)
            self.assertEqual(exact["matched_frames"],12);self.assertEqual(exact["metrics"]["mse"]["mean"],0)
            self.assertEqual(exact["temporal_pairs"],11);self.assertEqual(exact["metrics"]["motion_mse"]["mean"],0)
            self.assertEqual(missing["missing_reference_frames"],2)
            self.assertEqual(missing["matched_frames"],10)
            self.assertEqual(missing["metrics"]["mse"]["mean"],0)
            self.assertEqual(degraded["candidate_codec"],"h264")
            self.assertGreater(degraded["metrics"]["mse"]["mean"],0)
            self.assertLess(degraded["metrics"]["ssim"]["mean"],.99)

if __name__=="__main__":unittest.main()
