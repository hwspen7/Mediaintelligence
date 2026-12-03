
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
from intelligence.image_forensics.image_provenance import summarize
class ProvenanceTests(unittest.TestCase):
    def test_states_not_origin(self):
        base={"active_manifest":"m","manifests":{"m":{}}}
        for state,expected in (("Trusted",True),("Valid",False),("Invalid",False),(None,False)):
            r=summarize(base|{"validation_state":state})
            self.assertEqual(r["trusted_manifest"],expected)
            self.assertFalse(r["ai_origin_proven"]);self.assertFalse(r["human_origin_proven"])
        self.assertFalse(summarize({"validation_state":"Trusted"})["trusted_manifest"])
if __name__=="__main__":unittest.main()
