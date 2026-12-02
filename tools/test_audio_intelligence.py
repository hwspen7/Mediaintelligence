import hashlib
import sqlite3
import unittest
import numpy as np
from audio_edit_review import review,load_native,shifted_spectrum
from audio_edit_index import build,verify
from scale_audio_review import schema,store_feature
from audio_reference_quality import channel_metrics
from audio_visual_fusion import fuse

def fixture(peaks,rate=1.,pitch=1.,noise=0.,name="fixture"):
    # Independent time mapping and analytic spectral peaks. This tests
    # retrieval/verification mathematics, not a decoded real audio corpus.
    ids=np.minimum((np.arange(int(len(peaks)/rate))*rate).astype(int),len(peaks)-1)
    values=np.rint(np.asarray(peaks)[ids]*pitch).astype(int)
    centers=(np.arange(32)+.5)*16
    rng=np.random.default_rng(932)
    frames=[]
    for v in values:
        power=np.exp(-.5*((centers-v)/12.)**2)+noise*rng.random(32)
        vector=np.rint(255*np.sqrt(power/power.sum())).astype(np.uint8)
        frames.append([int(v),vector.tobytes().hex()])
    return {"schema":2,"hop_ms":16,"source_sha256":hashlib.sha256(name.encode()).hexdigest(),"frames":frames}

def sequence(seed=17):
    rng=np.random.default_rng(seed)
    notes=[42]
    for _ in range(31):
        pool=[x for x in range(40,350,17) if abs(x-notes[-1])>=24]
        notes.append(int(rng.choice(pool)))
    return np.repeat(notes,32)

class EditTests(unittest.TestCase):
    def test_separate_pitch_and_tempo(self):
        peaks=sequence()
        a=fixture(peaks,name="source")
        for rate,pitch in ((1.25,1.),(1.,1.122),(1.2,1.2),(.8,.89)):
            with self.subTest(rate=rate,pitch=pitch):
                b=fixture(peaks,rate,pitch,name="variant")
                r=review(a,b)
                self.assertTrue(r["verified"],r)
                self.assertGreater(r["target_interval_coverage"],.85)
                self.assertAlmostEqual(r["segments"][0]["rate"],rate,delta=.045)
                self.assertAlmostEqual(r["segments"][0]["pitch"],pitch,delta=.035)
    def test_reordered_and_noise(self):
        peaks=sequence()
        a=fixture(peaks,name="source")
        b=fixture(np.concatenate([peaks[512:768],peaks[:256],peaks[768:1024]]),noise=.004,name="mixed")
        r=review(a,b)
        self.assertTrue(r["verified"],r)
        self.assertGreater(r["target_interval_coverage"],.85)
        self.assertGreaterEqual(len(r["segments"]),3)
        self.assertGreater(r["segments"][0]["source_first"],r["segments"][1]["source_first"])
    def test_negative_and_budget(self):
        a=fixture(sequence(),name="source");b=fixture(sequence(99),name="negative")
        self.assertFalse(review(a,b)["verified"])
        with self.assertRaises(ValueError):review(a,fixture(sequence(),name="copy"),max_work=1)
        bad=fixture(sequence(),name="bad");bad["frames"][0][1]="00"*32
        with self.assertRaises(ValueError):load_native(bad)
    def test_index(self):
        db=sqlite3.connect(":memory:");schema(db)
        rows=[fixture(sequence(),name="source"),fixture(sequence(),1.2,1.12,name="variant"),fixture(sequence(99),name="negative")]
        for i,row in enumerate(rows,1):
            sha=row["source_sha256"];db.execute("INSERT INTO file VALUES(?,?,?,?)",(i,str(i),sha,"identity"))
            store_feature(db,sha,row["frames"])
        r=build(db,2000000,100)
        self.assertGreaterEqual(r["candidates"],1);verify(db)
        self.assertIsNotNone(db.execute("SELECT 1 FROM edit_edge WHERE a=1 AND b=2").fetchone())
        self.assertIsNone(db.execute("SELECT 1 FROM edit_edge WHERE b=3").fetchone())
        db.close()

class QualityFusionTests(unittest.TestCase):
    def test_audio_reference_degradation(self):
        rng=np.random.default_rng(4);a=rng.normal(0,.15,16000)
        b=a+.1*rng.normal(size=len(a))
        exact=channel_metrics(a,a,8000);degraded=channel_metrics(a,b,8000)
        self.assertEqual(exact["mse"],0)
        self.assertTrue(all(x["weighted_log_spectral_distance_db"]==0 for x in exact["spectral"]))
        self.assertGreater(degraded["mse"],0)
        self.assertTrue(all(x["weighted_log_spectral_distance_db"]>0 for x in degraded["spectral"]))
    def test_fusion_conflict_and_abstention(self):
        common={"review_only":True,"mutation_authorized":False,"search_incomplete":False}
        v=dict(common,source_period_ms=1000,target_period_ms=1000,source_ambiguous=False,segments=[
            {"source_first":5,"source_last":12,"target_first":0,"target_last":7,"reverse":False,"speed_ratio":1.,"mean_similarity":.99}])
        a=dict(common,ambiguous=False,segments=[
            {"source_first":313,"source_last":811,"target_first":0,"target_last":499,"rate":1.,"pitch":1.,"mean_similarity":.98}])
        self.assertEqual(fuse(v,a)["status"],"corroborated_excerpt")
        a["segments"][0]["source_first"]+=1000;a["segments"][0]["source_last"]+=1000
        self.assertEqual(fuse(v,a)["status"],"modality_conflict")
        self.assertEqual(fuse(v,dict(a,segments=[]))["status"],"visual_only")
        self.assertEqual(fuse(v,dict(a,ambiguous=True))["status"],"uncertain")

if __name__=="__main__":unittest.main()
