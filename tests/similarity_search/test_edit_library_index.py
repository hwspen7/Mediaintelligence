"""Independent SQLite candidate-channel oracle tests."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import random
import sqlite3
import unittest
from intelligence.library_intelligence.edit_library_index import create_index, add_keys, schedule

class CandidateTests(unittest.TestCase):
    def db(self):
        db=sqlite3.connect(":memory:")
        db.execute("CREATE TABLE candidate(a INTEGER,b INTEGER,PRIMARY KEY(a,b))")
        create_index(db)
        self.addCleanup(db.close)
        return db

    def test_clock_collision(self):
        db=self.db()
        for f in (1,2):
            add_keys(db,f,1000,1,[10,11])
            add_keys(db,f,250,4,[10,11])
        self.assertEqual(schedule(db,10,100)["added_pairs"],0)

    def test_join_cap(self):
        db=self.db()
        for f in range(4):
            add_keys(db,f,1000,0,[10])
            add_keys(db,f,1000,1,[10])
        with self.assertRaises(ValueError):
            schedule(db,10,5)

    def test_random_oracle(self):
        for seed in range(100):
            rng=random.Random(seed)
            db=self.db()
            positions={}
            for f in range(1,9):
                for t in range(5):
                    keys=sorted(rng.sample(range(12),rng.randrange(6)))
                    add_keys(db,f,1000,t,keys)
                    for k in keys:
                        positions.setdefault(k,{}).setdefault(f,set()).add(t)
            expected=set()
            for a in range(1,9):
                for b in range(a+1,9):
                    x,y=set(),set()
                    for v in positions.values():
                        if len(v)<=4 and a in v and b in v:
                            x.update(v[a]);y.update(v[b])
                    if len(x)>=2 and len(y)>=2:expected.add((a,b))
            result=schedule(db,100,10000,frequency=4)
            self.assertEqual(set(db.execute("SELECT a,b FROM candidate")),expected,seed)
            self.assertEqual(result["added_pairs"],len(expected))
if __name__=="__main__":
    unittest.main()
