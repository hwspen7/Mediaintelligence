
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import hashlib
import unittest
import numpy as np
from intelligence.perceptual_quality.quality_mos_calibration import FEATURES,fit_domain,labels,scores,feature_vector
from intelligence.perceptual_quality.quality_joint_recommendation import joint_choose
from intelligence.perceptual_quality.quality_playback_trace import analyze

class MosTests(unittest.TestCase):
    def test_content_split_and_regression_mechanism(self):
        # Synthetic labels validate fit/calibration mechanics only.
        rows=[]
        for split,n,groups in (("train",240,40),("calibration",240,48),("test",240,40)):
            for i in range(n):
                x=np.zeros(len(FEATURES));x[0]=.05+.9*((i*37)%n)/(n-1)
                x[1]=.1+.02*((i*17)%7)
                rows.append({"sha256":hashlib.sha256(f"{split}-{i}".encode()).hexdigest(),
                    "content_id":f"{split}-{i%groups}","split":split,"domain":"image",
                    "stratum":"a" if i%2 else "b","rating_count":25,
                    "mos":10+80*x[0]+.3*np.sin(i),"features":x.tolist()})
        m=fit_domain(rows)
        self.assertTrue(m["qualified"],m["heldout_metrics"])
        self.assertFalse(set(m["curve_content_groups"]) & set(m["interval_content_groups"]))
        self.assertGreaterEqual(m["heldout_metrics"]["interval_coverage"],.85)
        self.assertGreater(m["heldout_metrics"]["srcc"],.95)
        probe=np.array([rows[0]["features"],rows[0]["features"]])
        probe[1,0]=2
        _,valid=scores(probe,m);self.assertEqual(valid.tolist(),[True,False])
        bad=[dict(x) for x in rows]
        bad[-1]["content_id"]=bad[0]["content_id"]
        with self.assertRaises(ValueError):labels(bad)
        bad=[dict(x) for x in rows];bad[-1]["sha256"]=bad[0]["sha256"]
        with self.assertRaises(ValueError):labels(bad)
    def test_feature_contract(self):
        r={"review_only":True,"width":193,"height":177,"quality":{"clipped_fraction":.02,"luma_stddev":.2,
            "edge_energy":.03,"perceptual":{"blur_reblur":.3,"blur_support":.05,"haar_noise_mad":.01,
            "weak_grid":.1,"ringing_proxy":.02,"noise_samples":100}},"natural_statistics":[.1]*6,
            "quality_pyramid":[{"factor":s,"width":(193+s-1)//s,"height":(177+s-1)//s,
            "blur":.3,"blur_support":.05,"noise":.01,"weak_grid":.1,"ringing":.02,"edge":.03} for s in (2,4)]}
        domain,x=feature_vector(r,"image")
        self.assertEqual(domain,"image");self.assertEqual(len(x),len(FEATURES))
        r["quality_pyramid"][0]["width"]-=1
        with self.assertRaises(ValueError):feature_vector(r,"image")

class JointTests(unittest.TestCase):
    def fixture(self):
        video={"type":"video","language":None,"disposition":{},"side_data":[],"tags":{},
               "color_primaries":"bt709","color_transfer":"bt709","color_space":"bt709","color_range":"tv"}
        audio={"type":"audio","language":"eng","disposition":{},"side_data":[],"tags":{},"channels":2,
               "sample_rate":48000,"channel_layout":"stereo"}
        import copy
        meta={x:{"streams":[copy.deepcopy(video),copy.deepcopy(audio)],"chapters":[],"tags":{"title":"Scene"},
                 "duration_seconds":10.} for x in ("a","b")}
        rows=[]
        for i,key in enumerate(("a","b")):
            rows.append({"id":key,"sha256":key,"mos":{"score":80-30*i,"lower":75-30*i,"upper":85-30*i,"domain":"video_sdr"},
                "native_quality":{"width":192,"height":192,"quality_scope":"all_decoded_visible_frames",
                    "frame_cadence":{"regular_cadence_supported":True,"nominal_fps":25,"frames":250,
                    "missing_nominal_slots":0,"long_gap_candidates":0,"bracketed_hold_transitions":0}},
                "audio_quality":{"decoded_seconds":10.,"channels":2,"rate":48000,"pcm_clipped_fraction":0.,
                    "informative_fraction":.9,"pcm_peak":.4,"pcm_rms":.1}})
        match={"review_only":True,"verified":True,"left_coverage":1.,"right_coverage":1.,"mean_similarity":.99,
            "left_start_ms":0,"right_start_ms":0}
        return rows,meta,match
    def test_joint_preserves_audio_and_metadata(self):
        rows,meta,match=self.fixture()
        self.assertEqual(joint_choose(rows,meta,{},lambda a,b:match)[0],"a")
        self.assertIsNone(joint_choose(rows,meta,{},lambda a,b:dict(match,verified=False))[0])
        self.assertIsNone(joint_choose(rows,meta,{},lambda a,b:dict(match,right_coverage=.6))[0])
        meta["a"]["streams"].pop()
        self.assertIsNone(joint_choose(rows,meta,{},lambda a,b:match)[0])
    def test_abstention_and_resolution(self):
        rows,meta,match=self.fixture()
        rows[0]["native_quality"]["width"]=384;rows[0]["native_quality"]["height"]=384
        self.assertIsNone(joint_choose(rows,meta,{},lambda a,b:match)[0])
        refs={}
        for row,ssim in zip(rows,(.99,.8)):
            q=row["native_quality"]
            refs[row["sha256"]]={"source_sha256":"ref","reference_size":[384,384],
                "candidate_size":[q["width"],q["height"]],"reference_coverage":1,"candidate_coverage":1,
                "metrics":{"ssim":{"mean":ssim},"highband_correlation":{"mean":ssim},"mse":{"mean":1-ssim}}}
        self.assertEqual(joint_choose(rows,meta,refs,lambda a,b:match)[0],"a")
        rows[0]["mos"]["lower"]=50
        self.assertIsNone(joint_choose(rows,meta,refs,lambda a,b:match)[0])
        rows[0]["mos"]["lower"]=75;rows[0]["native_quality"]["frame_cadence"]["missing_nominal_slots"]=1
        self.assertIsNone(joint_choose(rows,meta,refs,lambda a,b:match)[0])

class PlaybackTests(unittest.TestCase):
    def test_stall_and_drop(self):
        rows=[{"kind":"header","schema":1,"session_id":"fixture","source_sha256":"0"*64,
               "playback_rate":1,"expected_frames":4,"start_ns":0},
              {"kind":"presented","wall_ns":0,"frame_index":0,"pts_ns":0},
              {"kind":"presented","wall_ns":40000000,"frame_index":1,"pts_ns":40000000},
              {"kind":"stall_begin","wall_ns":50000000},
              {"kind":"stall_end","wall_ns":150000000},
              {"kind":"dropped","wall_ns":180000000,"frame_index":2,"pts_ns":80000000},
              {"kind":"presented","wall_ns":220000000,"frame_index":3,"pts_ns":120000000},
              {"kind":"footer","session_id":"fixture","complete":True,"end_ns":260000000,
               "presented_frames":3,"dropped_frames":1}]
        r=analyze(rows)
        self.assertEqual(r["stall_count"],1);self.assertAlmostEqual(r["stall_seconds"],.1)
        self.assertEqual(r["drop_fraction"],.25);self.assertEqual(r["presentation_jitter_p95_ms"],0)
        with self.assertRaises(ValueError):analyze(rows[:4]+rows[5:])
        with self.assertRaises(ValueError):analyze(rows[:5]+rows[6:])

if __name__=="__main__":unittest.main()

