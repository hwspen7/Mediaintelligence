
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
from validation.image_precision.verify_image_production import pairs_metrics,group_count,STAGES,OTHER
class ProductionTests(unittest.TestCase):
    def test_pair_counts_and_abstention(self):
        e=pairs_metrics([(True,True),(True,False),(False,True),(False,False)])
        self.assertEqual((e["tp"],e["fn"],e["fp"],e["tn"]),(1,1,1,1))
        self.assertAlmostEqual(e["f1"],.5)
        self.assertEqual(group_count([{"group":"a"},{"group":"a"},{"group":"b"}]),2)
        self.assertIn("million_index",STAGES);self.assertIn("ai_upscale",OTHER)
        with self.assertRaises(ValueError):group_count([{"group":""}])
if __name__=="__main__":unittest.main()
