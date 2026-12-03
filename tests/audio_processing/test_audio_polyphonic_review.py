
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import sqlite3
import tempfile
from pathlib import Path
from intelligence.audio_intelligence.audio_enhancement import write_pcm24,digest
from intelligence.audio_intelligence.audio_polyphonic_review import build_library
import numpy as np
from intelligence.audio_intelligence.audio_polyphonic_review import compare,peaks,peaks_file,RATE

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
    def test_cd_rate(self):
        from scipy.signal import resample_poly
        source=music(4)
        cd=resample_poly(source,441,80,axis=0)
        result=compare(peaks(source,RATE),peaks(cd,44100))
        self.assertTrue(result["verified"],result)
        self.assertGreater(result["verified_target_fraction"],.8)
    def test_long_stream_geometry(self):
        import wave
        rate=8000
        x=np.tile(music(4),(16,1))
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"long.wav"
            with wave.open(str(path),"wb") as f:
                f.setnchannels(1);f.setsampwidth(2);f.setframerate(rate)
                f.writeframes(np.rint(x[:,0]*32767).astype("<i2").tobytes())
            frames=peaks_file(path)
            self.assertGreater(len(frames),7500)
            self.assertEqual(len(frames),(len(x)-512)//128+1)
            self.assertEqual(frames[:400],peaks(x[:rate*8],rate)[:400])
    def test_disk_library(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp);db=sqlite3.connect(":memory:")
            db.execute("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT)")
            a,b=music(4),music(19)
            for i,x in enumerate((a,a+.8*b,b),1):
                p=root/f"{i}.wav";write_pcm24(p,x,RATE)
                db.execute("INSERT INTO file VALUES(?,?,?)",(i,p.name,digest(p)))
            (root/"alias").mkdir()
            result=build_library(db,root/"alias"/"..")
            self.assertEqual(result["trusted_pcm_files"],3)
            self.assertIsNotNone(db.execute("SELECT 1 FROM poly_edge WHERE a=1 AND b=2").fetchone())
            self.assertIsNone(db.execute("SELECT 1 FROM poly_edge WHERE a=1 AND b=3").fetchone())
            db.close()
    def test_library_rejects_outside_path_and_changed_digest(self):
        with tempfile.TemporaryDirectory() as temp:
            parent=Path(temp)
            root=parent/"library"
            root.mkdir()
            outside=parent/"outside.wav"
            inside=root/"inside.wav"
            write_pcm24(outside,music(4),RATE)
            write_pcm24(inside,music(4),RATE)
            for path,sha in (("../outside.wav",digest(outside)),("inside.wav","0"*64)):
                with self.subTest(path=path):
                    db=sqlite3.connect(":memory:")
                    try:
                        db.execute("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT)")
                        db.execute("INSERT INTO file VALUES(?,?,?)",(1,path,sha))
                        with self.assertRaisesRegex(ValueError,"Polyphonic source changed"):
                            build_library(db,root)
                    finally:
                        db.close()
if __name__=="__main__":unittest.main()
