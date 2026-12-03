
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import json
from pathlib import Path
import tempfile
import unittest
from intelligence.audio_intelligence.audio_enhancement import digest
from intelligence.audio_intelligence.audio_semantics import verify_model,build_index,search

class SemanticTests(unittest.TestCase):
    def test_manifest_and_search(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);model=root/"model";model.mkdir()
            (model/"config.json").write_text("{}");(model/"model.safetensors").write_bytes(b"fixture only")
            manifest=root/"model.json";manifest.write_text(json.dumps({"schema":1,"task":"asr","files":{x.name:digest(x) for x in model.iterdir()}}))
            self.assertEqual(verify_model(model,manifest,digest(manifest))["task"],"asr")
            (model/"unsafe.py").write_text("raise Exception()")
            with self.assertRaises(ValueError):verify_model(model,manifest,digest(manifest))
            library=root/"library";library.mkdir();source=library/"sample.wav";source.write_bytes(b"fixture")
            report=root/"report.json";report.write_text(json.dumps({"complete":True,"review_only":True,"mutation_authorized":False,
                "source_sha256":digest(source),"task":"asr","windows":[{"status":"candidate","start":0,"end":5,"text":"engineering signal analysis"}]}))
            db=root/"search.sqlite"
            build_index(library,[{"path":source.name,"report":str(report),"report_sha256":digest(report)}],db)
            self.assertEqual(search(db,"signal analysis")[0]["path"],source.name)
            self.assertEqual(search(db,"nonexistent"),[])
            self.assertEqual(search(db,"signal OR nonexistent"),[])
            with self.assertRaises(ValueError):build_index(library,[],db)
if __name__=="__main__":unittest.main()
