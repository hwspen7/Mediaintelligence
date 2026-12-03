
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import unittest
from types import SimpleNamespace
from validation.model_inference.qualification_dependencies import MODULES, inspect_dependencies

class DependencyTests(unittest.TestCase):
    def test_all_imports(self):
        report = inspect_dependencies(lambda name: SimpleNamespace(__version__="fixture"))
        self.assertTrue(report["passed"])
        self.assertEqual(set(report["versions"]), {n for n in MODULES if "." not in n})
    def test_missing_and_broken_imports_are_reported_together(self):
        def importer(name):
            if name == "torch":
                raise ModuleNotFoundError("fixture missing")
            if name == "skimage.metrics":
                raise RuntimeError("fixture ABI mismatch")
            return SimpleNamespace(__version__="fixture")
        report = inspect_dependencies(importer)
        self.assertFalse(report["passed"])
        self.assertEqual(set(report["errors"]), {"torch", "skimage.metrics"})

if __name__ == "__main__":
    unittest.main()
