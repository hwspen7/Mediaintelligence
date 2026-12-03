
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import json
from pathlib import Path
import tempfile
import unittest
from infrastructure.system_services.release_package import REQUIRED,digest,install,activate,load_manifest

class PackageTests(unittest.TestCase):
    def make(self,base,version):
        src=base/("source-"+version);src.mkdir()
        rows=[]
        for name in sorted(REQUIRED):
            p=src/name;p.write_bytes((version+name).encode())
            rows.append({"path":name,"bytes":p.stat().st_size,"sha256":digest(p)})
        manifest=base/(version+".json")
        manifest.write_text(json.dumps({"schema":1,"version":version,"files":rows}),encoding="utf-8")
        return src,manifest,digest(manifest)
    def test_upgrade_rollback_and_tamper(self):
        with tempfile.TemporaryDirectory() as tmp:
            base=Path(tmp);root=base/"install"
            x,m,h=self.make(base,"1.0");install(root,x,m,h)
            y,n,j=self.make(base,"2.0");install(root,y,n,j)
            self.assertEqual(json.loads((root/"active.json").read_text())["version"],"2.0")
            activate(root,"1.0",h)
            self.assertEqual(json.loads((root/"active.json").read_text())["version"],"1.0")
            (root/"versions/2.0/media_cli.exe").write_bytes(b"tamper")
            with self.assertRaises(ValueError):activate(root,"2.0",j)
            self.assertEqual(json.loads((root/"active.json").read_text())["version"],"1.0")
            with self.assertRaises(ValueError):install(root,y,n,"0"*64)
    def test_path_traversal(self):
        with tempfile.TemporaryDirectory() as tmp:
            x,m,h=self.make(Path(tmp),"1.0")
            v=json.loads(m.read_text());v["files"][0]["path"]="../escape.exe"
            m.write_text(json.dumps(v))
            with self.assertRaises(ValueError):load_manifest(m,digest(m))
if __name__=="__main__":unittest.main()
