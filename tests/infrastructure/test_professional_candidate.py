import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import json
from pathlib import Path
import tempfile
import unittest
from infrastructure.system_services import professional_candidate as candidate
from infrastructure.system_services import release_package as release


class CandidateTests(unittest.TestCase):
    def stage(self,base):
        stage=base/"stage"
        stage.mkdir()
        reports=base/"reports"
        reports.mkdir()
        names=release.REQUIRED|{"media_desktop.exe","onnxruntime.dll","platforms/qwindows.dll",
            "sqldrivers/qsqlite.dll","QUALIFICATION-ONLY.txt"}
        for name in names:
            p=stage/name
            p.parent.mkdir(parents=True,exist_ok=True)
            p.write_text(name,encoding="utf-8")
        for name in release.REQUIRED_LICENSES:
            p=stage/name
            p.parent.mkdir(parents=True,exist_ok=True)
            p.write_bytes((Path(__file__).resolve().parents[2]/"docs"/name).read_bytes().replace(b"\r\n",b"\n"))
        status=[]
        for name in sorted(candidate.BACKENDS):
            status.append(f"Package: {name}\nVersion: 1.0\nArchitecture: {candidate.STATIC}\nStatus: install ok installed")
            p=stage/f"licenses/professional/{name}-copyright"
            p.parent.mkdir(parents=True,exist_ok=True)
            p.write_text("Fixture license "+name,encoding="utf-8")
        (stage/"vcpkg-status.txt").write_text("\n\n".join(status)+"\n",encoding="utf-8")
        return stage,reports

    def test_candidate_never_authorizes_release(self):
        with tempfile.TemporaryDirectory() as tmp:
            base=Path(tmp)
            stage,reports=self.stage(base)
            first=candidate.inventory(stage,reports)
            self.assertFalse(first["same_worker_evidence_complete"])
            for name in candidate.REPORTS:
                (reports/name).write_text(json.dumps({"passed":True,"worker_sha256":first["worker_sha256"]}))
            second=candidate.inventory(stage,reports)
            self.assertTrue(second["same_worker_evidence_complete"])
            self.assertFalse(second["release_authorized"])
            manifest=base/"candidate.json"
            second["version"]="candidate"
            manifest.write_text(json.dumps(second),encoding="utf-8")
            with self.assertRaises(ValueError):
                release.load_manifest(manifest,release.digest(manifest))
            # Even relabeling the candidate as standard does not remove its
            # qualification marker from the content-bound inventory.
            second["profile"]="standard"
            manifest.write_text(json.dumps(second),encoding="utf-8")
            with self.assertRaises(ValueError):
                release.load_manifest(manifest,release.digest(manifest))
            # A Windows case-insensitive alias or a false authorization
            # flag must not let a qualification candidate reach installation.
            second.pop("release_authorized")
            for row in second["files"]:
                if row["path"]=="QUALIFICATION-ONLY.txt":
                    row["path"]="qualification-only.txt"
            manifest.write_text(json.dumps(second),encoding="utf-8")
            with self.assertRaises(ValueError):
                release.load_manifest(manifest,release.digest(manifest))
            second["files"]=[r for r in second["files"] if r["path"]!="qualification-only.txt"]
            second["release_authorized"]=False
            manifest.write_text(json.dumps(second),encoding="utf-8")
            with self.assertRaises(ValueError):
                release.load_manifest(manifest,release.digest(manifest))
            (stage/"media_bmp_worker.exe").write_text("different build",encoding="utf-8")
            self.assertFalse(candidate.inventory(stage,reports)["same_worker_evidence_complete"])

    def test_license_case_alias_cannot_bypass_digest(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            rows=[{"path":name,"bytes":1,"sha256":"a"*64} for name in sorted(release.REQUIRED)]
            rows.append({"path":"LICENSES/LIBWEBP-COPYING","bytes":1,"sha256":"b"*64})
            manifest=root/"manifest.json"
            manifest.write_text(json.dumps({"schema":1,"version":"fixture","files":rows}),encoding="utf-8")
            with self.assertRaises(ValueError):
                release.load_manifest(manifest,release.digest(manifest))

    def test_missing_transitive_license(self):
        with tempfile.TemporaryDirectory() as tmp:
            stage,reports=self.stage(Path(tmp))
            (stage/"licenses/professional/libraw-copyright").unlink()
            with self.assertRaises(ValueError):
                candidate.inventory(stage,reports)


if __name__=="__main__":
    unittest.main()
