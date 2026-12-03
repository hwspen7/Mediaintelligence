
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import wave
import sqlite3
import unittest
import numpy as np
from intelligence.audio_intelligence.audio_edit_review import review,load_native,shifted_spectrum
from intelligence.audio_intelligence.audio_edit_index import build,verify
from intelligence.audio_intelligence.scale_audio_review import schema,store_feature,reuse_feature
from intelligence.audio_intelligence.audio_reference_quality import channel_metrics
from intelligence.audio_intelligence.audio_visual_fusion import fuse
from intelligence.perceptual_quality.hdr_display_color import XYZ_RGB,delta_itp,qualify_profile,interpolate
from validation.audio_precision.verify_audio_edit_corpus import match_segments
from intelligence.audio_intelligence.audio_source_separation import separate
from intelligence.audio_intelligence.audio_channel_review import compare_channels
from intelligence.audio_intelligence.audio_mos_calibration import FEATURES as AUDIO_FEATURES,fit as fit_audio_mos,predict as predict_audio_mos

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
    def test_incremental_feature_integrity(self):
        a,b=sqlite3.connect(":memory:"),sqlite3.connect(":memory:")
        schema(a);schema(b)
        row=fixture(sequence(),name="incremental")
        sha=row["source_sha256"]
        count=store_feature(a,sha,row["frames"])
        self.assertEqual(reuse_feature(b,a,sha),count)
        self.assertEqual(a.execute("SELECT * FROM feature").fetchall(),b.execute("SELECT * FROM feature").fetchall())
        self.assertEqual(a.execute("SELECT * FROM posting").fetchall(),b.execute("SELECT * FROM posting").fetchall())
        self.assertIsNone(reuse_feature(b,a,"0"*64))
        a.execute("UPDATE feature SET payload=zeroblob(length(payload))")
        with self.assertRaises(ValueError):reuse_feature(b,a,sha)
        a.close();b.close()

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

class EncodedTests(unittest.TestCase):
    def test_waveform_pitch_rate_and_noise(self):
        ffmpeg=shutil.which("ffmpeg")
        if not ffmpeg:
            if os.environ.get("MEDIA_QUALITY_REQUIRE_FFMPEG")=="1":self.fail("FFmpeg required")
            self.skipTest("FFmpeg unavailable")
        rate=48000;n=24576;time=np.arange(n)/rate;notes=sequence()[::32]
        parts=[]
        for peak in notes:
            f=peak*8000/1024
            x=.45*np.sin(2*np.pi*f*time)+.06*np.sin(4*np.pi*f*time+.4)
            x[:384]*=np.linspace(0,1,384);x[-384:]*=np.linspace(1,0,384)
            parts.append(x)
        data=np.concatenate(parts)
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            def write(name,x):
                p=root/(name+".wav")
                with wave.open(str(p),"wb") as stream:
                    stream.setnchannels(1);stream.setsampwidth(2);stream.setframerate(rate)
                    stream.writeframes(np.rint(np.clip(x,-1,32767/32768)*32768).astype("<i2").tobytes())
                return p
            def extract(path):
                # Independent NumPy FFT implementation of the declared
                # native box-resample, Hann and spectral quantization contract.
                with wave.open(str(path),"rb") as stream:
                    x=np.frombuffer(stream.readframes(stream.getnframes()),dtype="<i2").astype(np.float64)/32768
                x=x[:len(x)//6*6].reshape(-1,6).mean(1)
                windows=np.lib.stride_tricks.sliding_window_view(x,1024)[::128]
                power=np.abs(np.fft.rfft(windows*np.hanning(1024)))[:,:512]**2;power[:,0]=0
                peaks=power.argmax(1);band=power.reshape(-1,32,16).sum(2)
                band=np.rint(255*np.sqrt(band/band.sum(1,keepdims=True))).astype(np.uint8)
                return {"schema":2,"hop_ms":16,"source_sha256":hashlib.sha256(path.read_bytes()).hexdigest(),
                        "frames":[[int(v),b.tobytes().hex()] for v,b in zip(peaks,band)]}
            original=write("source",data);source=extract(original)
            for name,filter_,tempo,pitch in (("tempo","atempo=1.25",1.25,1.),
                    ("pitch","asetrate=53856,aresample=48000,atempo=0.891265597",1.,1.122),
                    ("linked","asetrate=57600,aresample=48000",1.2,1.2)):
                target=root/(name+".wav")
                subprocess.run([ffmpeg,"-v","error","-i",str(original),"-af",filter_,"-ar","48000",
                    "-c:a","pcm_s16le",str(target)],check=True,timeout=60)
                result=review(source,extract(target))
                self.assertTrue(result["verified"],result)
                self.assertGreaterEqual(result["target_interval_coverage"],.8)
                self.assertAlmostEqual(result["segments"][0]["rate"],tempo,delta=.06)
                self.assertAlmostEqual(result["segments"][0]["pitch"],pitch,delta=.04)
            mixed=write("mix",data+.035*np.random.default_rng(437).normal(size=len(data))+.05*np.sin(2*np.pi*310*np.arange(len(data))/rate))
            unrelated=write("unrelated",np.concatenate([parts[i] for i in np.random.default_rng(99).permutation(len(parts))]))
            self.assertGreaterEqual(review(source,extract(mixed))["target_interval_coverage"],.85)
            self.assertFalse(review(source,extract(unrelated))["verified"])

class IndependentEvidenceTests(unittest.TestCase):
    def test_color_math_and_offgrid_validation(self):
        matrix=np.linalg.inv(XYZ_RGB)
        axis=np.linspace(0,1,5)
        drive=np.stack(np.meshgrid(axis,axis,axis,indexing="ij"),axis=-1)
        # Linear synthetic device used only for numerical interpolation tests.
        table=(drive*500)@matrix.T
        rng=np.random.default_rng(77);validation=rng.uniform(.02,.98,(80,3))
        actual=(validation*500)@matrix.T
        profile={"schema":1,"transfer":"smpte2084","display_id":"synthetic","instrument":"fixture",
            "measured_at":"fixture","picture_mode":"fixture","measurement_protocol":"fixture","provenance":"synthetic",
            "axis":axis.tolist(),"xyz_nits":table.tolist(),"validation_rgb":validation.tolist(),"validation_xyz_nits":actual.tolist()}
        aa,bb,metrics=qualify_profile(profile)
        self.assertLess(metrics["max_delta_e_itp"],1e-8)
        np.testing.assert_allclose(interpolate(validation,aa,bb),actual,atol=1e-10)
        self.assertGreater(float(delta_itp(actual[0],actual[1])),0)
        profile["validation_xyz_nits"]=(actual*.5).tolist()
        with self.assertRaises(ValueError):qualify_profile(profile)
    def test_localization_rejects_wrong_interval(self):
        truth=[{"source":[0,4],"target":[0,4],"rate":1.,"pitch":1.}]
        pred=[{"source_first":0,"source_last":249,"target_first":0,"target_last":249,"rate":1.,"pitch":1.}]
        self.assertEqual(match_segments(truth,pred),1)
        pred[0]["source_first"]=250;pred[0]["source_last"]=499
        self.assertEqual(match_segments(truth,pred),0)

class AdvancedAudioTests(unittest.TestCase):
    def test_reverse_orientation(self):
        a=fixture(sequence(),name="source")
        b=fixture(sequence()[::-1],name="reversed")
        r=compare_channels(a,b)
        self.assertTrue(r["reverse"]["verified"],r)
        self.assertFalse(r["orientation_ambiguous"])
        self.assertGreater(r["reverse"]["target_interval_coverage"],.85)
        self.assertTrue(all(x["reverse"] for x in r["reverse"]["segments"]))
    def test_full_rank_ica(self):
        rng=np.random.default_rng(55)
        source=np.column_stack([rng.laplace(size=32000),rng.uniform(-1,1,size=32000)])
        source/=np.max(np.abs(source),axis=0)
        mixture=source@np.array([[.6,.8],[.7,-.3]])
        out,evidence=separate(mixture)
        similarity=np.abs(np.corrcoef(source.T,out.T)[:2,2:])
        self.assertTrue(evidence["converged"])
        self.assertTrue(np.all(similarity.max(1)>.98))
        self.assertEqual(len(set(similarity.argmax(1))),2)
        with self.assertRaises(ValueError):separate(np.column_stack([source[:,0],source[:,0]]))
    def test_audio_mos_mechanism(self):
        rows=[]
        for split,n,g in (("train",240,40),("calibration",240,48),("test",240,40)):
            for i in range(n):
                x=np.zeros(len(AUDIO_FEATURES))
                x[0]=.05+.9*((i*37)%n)/(n-1)
                x[1]=.1+.02*((i*17)%7)
                rows.append({"sha256":hashlib.sha256(f"audio-{split}-{i}".encode()).hexdigest(),
                    "content_id":f"{split}-{i%g}","split":split,"domain":"audio_speech",
                    "stratum":"a" if i%2 else "b","rating_count":25,
                    "mos":10+80*x[0]+.3*np.sin(i),"features":x.tolist()})
        models=fit_audio_mos(rows)
        self.assertTrue(models["audio_speech"]["qualified"])
        model={"features":list(AUDIO_FEATURES),"evidence_kind":"subjective_audio_corpus_user_attested","domains":models}
        self.assertIsNotNone(predict_audio_mos(rows[0]["features"],"audio_speech",model)["score"])
        self.assertIsNone(predict_audio_mos(rows[0]["features"],"audio_music",model)["score"])

if __name__=="__main__":unittest.main()


