"""Deterministic mechanism tests, not production quality accuracy evidence."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import copy
import unittest
import numpy as np
from intelligence.perceptual_quality.quality_calibration import LabelIdentity, fit, preference, preference_evidence, comparable, direction_allowed, evaluate
from intelligence.perceptual_quality.quality_keeper_review import choose

def quality(media,good):
    q={"width":512,"height":512,"clipped_fraction":.01 if good else .05,
       "edge_energy":.03 if good else .015,"luma_stddev":.2,
       "natural_statistics":[.1,.1,.5,.1,.1,.5] if good else [.05,.2,.4,.05,.2,.4],
       "perceptual":{"blur_reblur":.2 if good else .8,"blur_support":.04,
                     "haar_noise_mad":.005 if good else .04,"weak_grid":.01 if good else .35,
                     "grid_support":.6,"ringing_proxy":.01 if good else .3,"noise_samples":10000}}
    if media=="video":
        p=q["perceptual"]
        q.update(color_profile=0,duration_estimate_seconds=12,
                 temporal_quality={"p90_blur":p["blur_reblur"],"p90_noise":p["haar_noise_mad"],"p90_weak_grid":p["weak_grid"]})
    return q

def labels(media,n,ties):
    a,b=quality(media,True),quality(media,False)
    out=[]
    for i in range(n):
        left,right=(a,b) if i%2 else (b,a)
        out.append({"media":media,"left":left,"right":right,"preferred":"left" if i%2 else "right"})
    for _ in range(ties):out.append({"media":media,"left":a,"right":a,"preferred":"tie"})
    return out

class CalibrationTests(unittest.TestCase):
    def test_fit_and_swap(self):
        model={"media":{m:fit(labels(m,200,0),labels(m,200,50)) for m in ("image","video")}}
        for m in model["media"]:
            a,b=quality(m,True),quality(m,False)
            self.assertEqual(preference(a,b,model,m),1)
            self.assertEqual(preference(b,a,model,m),-1)
            self.assertEqual(preference(a,a,model,m),0)
            evidence=preference_evidence(a,b,model,m)
            self.assertEqual(evidence["decision"],1)
            self.assertGreaterEqual(evidence["cluster_standard_error"],0)
            outlier=copy.deepcopy(a);outlier["natural_statistics"]=[1.]*6
            self.assertEqual(preference_evidence(outlier,b,model,m)["reason"],"outside_training_support")
            rows=[{"id":"a","quality":a},{"id":"b","quality":b}]
            self.assertEqual(choose(rows,model,m),"a")
            self.assertEqual(choose(rows,None,m),"a")
            self.assertEqual(model["media"][m]["calibration"]["coverage"],1)
    def test_ambiguity(self):
        a=quality("image",True);b=copy.deepcopy(a);b["width"]=b["height"]=1024
        self.assertFalse(direction_allowed(b,a,"image"))
        self.assertIsNone(choose([{"id":1,"quality":a},{"id":2,"quality":b}]))
        a=quality("video",True);b=quality("video",False);b["color_profile"]=2
        self.assertFalse(comparable(a,b))
    def test_failure_gate(self):
        train=labels("image",200,0)
        calibration=labels("image",200,50)
        for row in calibration:
            if row["preferred"]!="tie":row["preferred"]="left" if row["preferred"]=="right" else "right"
        with self.assertRaises(ValueError):fit(train,calibration)
    def test_byte_identity_and_group_integrity(self):
        a,b,c=("a"*64,"b"*64,"c"*64)
        identity=LabelIdentity()
        identity.add(a,b,"scene-1","left")
        with self.assertRaises(ValueError):identity.add(b,a,"scene-1","right")
        with self.assertRaises(ValueError):identity.add(a,c,"scene-2","left")
        with self.assertRaises(ValueError):identity.add(c,c,"scene-3","left")
        with self.assertRaises(ValueError):identity.add(c,b," scene-1","left")
        identity.add(a,c,"scene-1","right")
        identity.add(c,c,"scene-1","tie")
        self.assertEqual(len(identity.pairs),3)
    def test_threshold(self):
        r=evaluate(np.array([2.,-2.,0.,.5]),np.array([1,-1,0,0]),1)
        self.assertEqual(r["precision"],1)
        self.assertEqual(r["tie_false_preference"],0)

if __name__=="__main__":unittest.main()
