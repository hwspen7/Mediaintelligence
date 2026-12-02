import unittest
from image_provenance import summarize
class ProvenanceTests(unittest.TestCase):
    def test_states_not_origin(self):
        base={"active_manifest":"m","manifests":{"m":{}}}
        for state,expected in (("Trusted",True),("Valid",False),("Invalid",False),(None,False)):
            r=summarize(base|{"validation_state":state})
            self.assertEqual(r["trusted_manifest"],expected)
            self.assertFalse(r["ai_origin_proven"]);self.assertFalse(r["human_origin_proven"])
        self.assertFalse(summarize({"validation_state":"Trusted"})["trusted_manifest"])
if __name__=="__main__":unittest.main()
