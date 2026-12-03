
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
import cv2
import numpy as np
from tests.image_processing.test_image_precision_review import texture
from intelligence.image_forensics.image_version_review import compare_versions,select_group,resampling_hypotheses

class VersionTests(unittest.TestCase):
    def test_equal_and_crop(self):
        a=texture(9)
        e=compare_versions(a,a)
        self.assertTrue(e["same_content"]["full_field_supported"])
        self.assertIsNone(e["preferred"])
        e=compare_versions(a,a[190:490,290:650].copy())
        self.assertFalse(e["same_content"]["full_field_supported"])
        self.assertIsNone(e["preferred"])
    def test_upscale_never_wins_by_size(self):
        a=texture(9)
        b=cv2.resize(a,None,fx=2,fy=2,interpolation=cv2.INTER_CUBIC)
        e=compare_versions(a,b)
        self.assertIsNone(e["preferred"])
        self.assertEqual(e["source_order"],"undetermined")
    def test_transform_compatibility_not_chronology(self):
        a=texture(9);b=cv2.resize(a,(512,384),interpolation=cv2.INTER_AREA)
        f={"full_field_supported":True,"identical_pixels":False,"matrix":np.diag([.5,.5,1]).tolist()}
        h=resampling_hypotheses(a,b,f)
        self.assertTrue(h[0]["best"]["exact_decoded_pixel_fit"])
        self.assertFalse(h[0]["chronological_derivation_proven"])
        self.assertFalse(h[1]["best"]["exact_decoded_pixel_fit"])
    def test_non_clique_abstains(self):
        a=texture(9);b=texture(42)
        r=select_group([a,a,b])
        self.assertFalse(r["all_pairs_full_field_supported"])
        self.assertIsNone(r["preferred_index"])
        self.assertFalse(r["mutation_authorized"])
if __name__=="__main__":unittest.main()
