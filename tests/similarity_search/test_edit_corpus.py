"""Portable oracle tests; not actual encoded media accuracy."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
from validation.video_precision.verify_edit_corpus import interval_iou, match_segments, validate_segments, summarize

def seg(a,b,c,d,reverse=False,mode=0):
    return dict(source_first=a,source_last=b,target_first=c,target_last=d,reverse=reverse,spatial_mode=mode,matched=min(b-a+1,d-c+1))

class EditOracle(unittest.TestCase):
    def test_reuse_and_reverse(self):
        expected=[seg(0,3,0,3),seg(0,3,4,7,True),seg(0,3,8,11)]
        validate_segments(expected,4,12,True)
        self.assertEqual(match_segments(expected,expected),3)
        wrong=[dict(x,reverse=False) for x in expected]
        self.assertEqual(match_segments(expected,wrong),2)
    def test_spatial_and_interval(self):
        self.assertEqual(interval_iou(0,3,2,5),1/3)
        self.assertEqual(match_segments([seg(0,3,0,3,mode=1)],[seg(0,3,0,3,mode=2)]),0)
        self.assertEqual(match_segments([seg(0,3,0,3)],[seg(0,3,0,7)]),1)
    def test_invalid_and_incomplete(self):
        with self.assertRaises(ValueError):validate_segments([seg(0,3,0,3),seg(0,3,3,6)],4,7)
        v=summarize([dict(source_content_id="x",positive=False,incomplete=True,tp=0,fp=0,fn=0)])
        self.assertEqual(v["negative_false_positive_rate"],1)
        self.assertEqual(v["incomplete"],1)

if __name__=="__main__":unittest.main()
