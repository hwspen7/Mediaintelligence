
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import sqlite3
import tempfile
from pathlib import Path
from PIL import Image
from intelligence.perceptual_quality.quality_reference_review import digest
import cv2
import numpy as np
from intelligence.image_forensics.image_precision_review import compare,features,dense_registration,build_precision_index

def texture(seed):
    rng=np.random.default_rng(seed)
    a=np.full((768,1024,3),100,np.uint8)
    for i in range(420):
        x,y=map(int,rng.integers([0,0],[1024,768]));c=tuple(map(int,rng.integers(0,256,3)))
        cv2.circle(a,(x,y),int(rng.integers(3,20)),c,-1)
        if i%9==0:cv2.putText(a,str(i),(x,y),cv2.FONT_HERSHEY_SIMPLEX,.6,c,2)
    return a

class PrecisionTests(unittest.TestCase):
    def test_crop_and_negative(self):
        a=texture(9);b=a[190:490,290:650].copy()
        r=compare(a,b);self.assertTrue(r["verified_containment"],r)
        self.assertFalse(r["whole_image_equivalence_proven"])
        self.assertFalse(compare(a,texture(42))["verified_containment"])
    def test_projective(self):
        a=texture(12);H=cv2.getPerspectiveTransform(np.float32([[0,0],[1023,0],[1023,767],[0,767]]),np.float32([[50,28],[970,0],[1010,740],[14,700]]))
        b=cv2.warpPerspective(a,H,(1024,768))
        r=compare(a,b);self.assertTrue(r["verified_containment"],r)
    def test_dense_local_deformation(self):
        a=texture(23);h,w=a.shape[:2]
        xx,yy=np.meshgrid(np.arange(w,dtype=np.float32),np.arange(h,dtype=np.float32))
        b=cv2.remap(a,xx+3*np.sin(yy/40),yy+2*np.sin(xx/50),cv2.INTER_LINEAR)
        e=dense_registration(a,b,np.eye(3))
        self.assertTrue(e["supported"],e)
        self.assertLess(e["after_mae"],e["before_mae"])
    def test_regional_disk_candidates(self):
        a=texture(9);b=a[190:490,290:650].copy()
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);db=sqlite3.connect(":memory:")
            try:
                db.execute("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT,media TEXT)")
                db.execute("CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT)")
                for i,x in enumerate((a,b,texture(42)),1):
                    path=root/f"{i}.png";Image.fromarray(x).save(path)
                    db.execute("INSERT INTO file VALUES(?,?,?,'image')",(i,path.name,digest(path)))
                result=build_precision_index(db,root)
                self.assertEqual(result["files"],3)
                self.assertIsNotNone(db.execute("SELECT 1 FROM image_precision_edge WHERE a=1 AND b=2").fetchone())
                self.assertIsNone(db.execute("SELECT 1 FROM image_precision_edge WHERE a=1 AND b=3").fetchone())
            finally:db.close()
    def test_sparse_key_entropy_and_repeatability(self):
        from intelligence.image_forensics.image_precision_review import sparse_feature_keys
        rng=np.random.default_rng(18);d=rng.random((1024,128),dtype=np.float32)
        d/=np.linalg.norm(d,axis=1,keepdims=True)
        keys=sparse_feature_keys(d)
        self.assertEqual(keys,sparse_feature_keys(d))
        self.assertGreater(len(keys),4000)
        self.assertTrue(all(0<=k<8*(1<<30) for k in keys))
        unrelated=rng.random((1024,128),dtype=np.float32)
        unrelated/=np.linalg.norm(unrelated,axis=1,keepdims=True)
        self.assertLess(len(keys & sparse_feature_keys(unrelated)),20)
    def test_incremental_snapshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            base=Path(tmp);root=base/"library";root.mkdir()
            path=root/"a.png";Image.fromarray(texture(9)).save(path)
            prior=base/"prior.sqlite";db=sqlite3.connect(prior)
            def setup(conn,name):
                conn.execute("CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT,sha TEXT,media TEXT)")
                conn.execute("CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT)")
                conn.executemany("INSERT INTO metadata VALUES(?,?)",[("status","complete"),("library",str(root))])
                conn.execute("INSERT INTO file VALUES(1,?,?,'image')",(name,digest(root/name)))
            try:
                setup(db,path.name);first=build_precision_index(db,root);self.assertEqual(first["feature_decoded"],1)
            finally:db.close()
            path.rename(root/"renamed.png");new=sqlite3.connect(":memory:")
            try:
                setup(new,"renamed.png");r=build_precision_index(new,root,prior=prior,prior_sha=digest(prior))
                self.assertEqual(r["feature_reused_prior"],1);self.assertEqual(r["feature_decoded"],0)
            finally:new.close()
    def test_reflection_and_overlay(self):
        a=texture(9);b=np.ascontiguousarray(a[:,::-1])
        self.assertTrue(compare(a,b)["verified_containment"])
        overlay=a.copy();overlay[:240,:320]=texture(42)[:240,:320]
        self.assertTrue(compare(a,overlay)["verified_containment"])
    def test_blank_and_repeat(self):
        a=np.zeros((128,128,3),np.uint8);self.assertEqual(len(features(a)[0]),0)
        self.assertFalse(compare(a,a)["verified_containment"])
if __name__=="__main__":unittest.main()
