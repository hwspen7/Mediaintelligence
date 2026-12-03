
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from validation.system_reliability.qualification_cleanup import cleanup_fixture,filesystem_path

class CleanupTests(unittest.TestCase):
    def test_deep_fixture_and_sibling(self):
        with tempfile.TemporaryDirectory() as tmp:
            scratch=Path(tmp).resolve()
            base=scratch/"p0-native-regression"
            base.mkdir()
            sibling=scratch/"keep.txt"
            sibling.write_bytes(b"not fixture")
            deep=base/"sparse-workspace"/"cache"
            while len(str(deep))<290:
                deep/= "nested-qualification-0123456789"
            filesystem_path(deep).mkdir(parents=True)
            database=deep/("stream-ann-"+"a"*64+".sqlite")
            filesystem_path(database).write_bytes(b"fixture")
            filesystem_path(database.with_name(database.name+"-wal")).write_bytes(b"sidecar")
            self.assertGreater(len(str(database)),260)
            self.assertTrue(filesystem_path(database).is_file())
            cleanup_fixture(base,scratch)
            self.assertFalse(filesystem_path(base).exists())
            self.assertEqual(sibling.read_bytes(),b"not fixture")

    def test_scope_and_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            scratch=Path(tmp).resolve()
            other=scratch/"not-generated";other.mkdir()
            with self.assertRaises(ValueError):cleanup_fixture(other,scratch)
            self.assertTrue(other.is_dir())
            base=scratch/"p0-native-failure";base.mkdir()
            with patch("validation.system_reliability.qualification_cleanup.shutil.rmtree",side_effect=PermissionError("fixture locked")):
                with self.assertRaises(PermissionError):cleanup_fixture(base,scratch)
            self.assertTrue(base.is_dir())
            cleanup_fixture(base,scratch)

if __name__=="__main__":unittest.main()
