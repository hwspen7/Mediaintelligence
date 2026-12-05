"""Portable tests for disk catalog, clique grouping and independent label semantics."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import json
import sqlite3
import unittest
from pathlib import Path
from intelligence.library_intelligence.scale_library_review import build_catalog, groups, ingest, exact_candidate_summary, FULL
from validation.library_integrity.verify_p0_corpus import intervals, iou

def rows():
    for i in (3,1,4,2):
        yield dict(path=f"{i}.png",media="image",sha256=str(i)*64,identity=str(i))

class P0Logic(unittest.TestCase):
    def setUp(self):
        self.db=sqlite3.connect(":memory:")
        build_catalog(self.db,rows())
    def tearDown(self):
        self.db.close()
    def add(self,a,b,kind,score):
        self.db.execute("INSERT INTO edge VALUES(?,?,?,?,?)",(a,b,kind,score,"{}"))
    def test_catalog_order(self):
        self.assertEqual(self.db.execute("SELECT id,path FROM file ORDER BY id").fetchall(),
                         [(i,f"{i}.png") for i in range(1,5)])
    def test_strong_nontransitive_groups(self):
        self.add(1,2,"image_full_candidate",.98)
        self.add(2,3,"image_full_candidate",.99)
        self.assertEqual(groups(self.db,"near",tuple(FULL)),1)
        self.assertEqual(self.db.execute("SELECT member FROM grouped ORDER BY member").fetchall(),[(2,),(3,)])
    def test_clique(self):
        for a,b in ((1,2),(1,3),(2,3)):
            self.add(a,b,"exact",1.)
        self.assertEqual(groups(self.db,"exact",("exact",)),1)
        self.assertEqual(self.db.execute("SELECT count(*) FROM grouped").fetchone(),(3,))
    def test_exact_candidate_summary(self):
        for i in range(1,5):
            self.db.execute("UPDATE file SET sha=?,identity=? WHERE id=?",
                            ("a"*64,f"7:{i:032x}:123:0:0:0:0",i))
        self.add(1,2,"exact",1.)
        self.add(1,3,"exact",1.)
        self.add(2,3,"exact",1.)
        self.add(3,4,"image_full_candidate",.99)
        self.assertEqual(groups(self.db,"exact",("exact",)),1)
        groups(self.db,"near",tuple(FULL))
        self.assertEqual(exact_candidate_summary(self.db),
                         {"exact_candidate_count":2,"exact_candidate_logical_bytes":246})
        self.db.execute("UPDATE file SET identity='invalid' WHERE id=2")
        with self.assertRaises(ValueError):
            exact_candidate_summary(self.db)
    def test_sparse_verification_not_retrieval(self):
        self.db.execute("CREATE TABLE candidate(a INTEGER,b INTEGER,PRIMARY KEY(a,b))")
        self.db.execute("INSERT INTO candidate VALUES(1,3)")
        root=Path.cwd()
        report=dict(complete=True,subset_only=True,review_only=True,mutation_authorized=False,
                    verification_only=True,files=[{"path":str(root/f"{i}.png")} for i in (1,2,3,4)],
                    exact_groups=[],pairs=[dict(left=0,right=2,kind="image_full_candidate",visual=.99),
                                          dict(left=1,right=3,kind="image_full_candidate",visual=.99)])
        expected={f"{i}.png":(i,str(i)*64) for i in range(1,5)}
        ingest(self.db,report,expected,root,0,1,2,True)
        self.assertEqual(self.db.execute("SELECT a,b FROM edge").fetchall(),[(1,3)])
        self.assertEqual(json.loads(self.db.execute("SELECT evidence FROM edge").fetchone()[0])["catalog_left"],1)
    def test_deferred_rejected(self):
        with self.assertRaises(ValueError):
            ingest(self.db,dict(complete=True,subset_only=True,review_only=True,mutation_authorized=False,
                                verification_only=True,local_deferred=1),{},Path.cwd(),0,0,2,True)
    def test_interval_semantics(self):
        row=dict(media="video",relation="partial",left_start_ms="0",left_end_ms="1000",
                 right_start_ms="100",right_end_ms="1100")
        self.assertEqual(intervals(row),((0,1000),(100,1100)))
        self.assertAlmostEqual(iou((0,1000),(500,1500)),1/3)
        row["relation"]="full"
        with self.assertRaises(ValueError):
            intervals(row)

if __name__=="__main__":
    unittest.main()
