
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
from intelligence.image_forensics.image_forensic_calibration import fit,decision,CLASSES
class CalibrationTests(unittest.TestCase):
    def fixture(self):
        rows=[]
        for split in ("calibration","test"):
            for i,name in enumerate(CLASSES):
                for j in range(80):
                    score=[.01]*4;score[i]=.97
                    rows.append({"split":split,"label":name,"group":f"{split}-{i}-{j}","sha256":f"{len(rows):064x}",
                        "scores":score,"view_disagreement":False})
        return rows
    def test_disjoint_calibration(self):
        r=self.fixture();out=fit(r)
        self.assertTrue(out["qualified"])
        self.assertEqual(decision(r[0],out["thresholds"]),"camera")
        self.assertIsNone(decision(r[0]|{"view_disagreement":True},out["thresholds"]))
        r[-1]["group"]=r[0]["group"]
        with self.assertRaises(ValueError):fit(r)
    def test_heldout_failure(self):
        r=self.fixture()
        for row in r:
            if row["split"]=="test":row["scores"]=row["scores"][1:]+row["scores"][:1]
        self.assertFalse(fit(r)["qualified"])
if __name__=="__main__":unittest.main()
