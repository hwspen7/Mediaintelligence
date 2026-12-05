"""Check bounded read-only duplicate grouping and failure without publication."""
import json
from pathlib import Path
import io
import sqlite3
import tempfile
import unittest
from unittest.mock import patch
from contextlib import redirect_stdout, redirect_stderr

from intelligence.library_intelligence.exact_review import run


class ExactReviewTest(unittest.TestCase):
    @staticmethod
    def fake_process(rows):
        class Process:
            def __enter__(self):
                return self

            def __exit__(self, *_):
                return False

            stdout = io.BytesIO(b"".join((json.dumps(row) + "\n").encode() for row in rows))

            def wait(self):
                return 0

            def poll(self):
                return 0

            def kill(self):
                pass

        return Process()

    def test_groups_unicode_paths_and_cleans_workspace(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "source"
            workspace = Path(temporary) / "workspace"
            root.mkdir()
            workspace.mkdir()
            rows = [
                {"kind": "file", "path": "风景/a.webp", "sha256": "a" * 64, "media": "image", "bytes": 9, "review_only": True, "mutation_authorized": False},
                {"kind": "file", "path": "城市/b.webp", "sha256": "a" * 64, "media": "image", "bytes": 9, "review_only": True, "mutation_authorized": False},
                {"kind": "file", "path": "c.webp", "sha256": "b" * 64, "media": "image", "bytes": 7, "review_only": True, "mutation_authorized": False},
                {"kind": "footer", "complete": True, "files": 3, "review_only": True, "mutation_authorized": False},
            ]
            output = io.StringIO()
            with patch("intelligence.library_intelligence.exact_review.subprocess.Popen", return_value=self.fake_process(rows)), redirect_stdout(output), redirect_stderr(io.StringIO()):
                run(Path(temporary) / "cli", root, workspace)
            result = output.getvalue().splitlines()
            self.assertEqual(result[:2], ["Verified groups: 1", "Members: 2"])
            self.assertEqual(len(result), 4)
            self.assertTrue(all(line.startswith("a" * 64 + "  ") for line in result[2:]))
            self.assertTrue(any("风景" in line for line in result[2:]))
            self.assertEqual(list(workspace.iterdir()), [])

    def test_incomplete_native_inventory_fails(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "source"
            workspace = Path(temporary) / "workspace"
            root.mkdir()
            workspace.mkdir()
            with patch("intelligence.library_intelligence.exact_review.subprocess.Popen", return_value=self.fake_process([{"kind":"footer","complete":True,"files":1,"review_only":True,"mutation_authorized":False}])), redirect_stderr(io.StringIO()):
                with self.assertRaisesRegex(ValueError, "Incomplete native inventory"):
                    run(Path(temporary) / "cli", root, workspace)
            self.assertEqual(list(workspace.iterdir()), [])

    def test_database_is_closed_before_windows_cleanup(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "source"
            workspace = Path(temporary) / "workspace"
            root.mkdir()
            workspace.mkdir()
            connections = []
            real_connect, real_unlink = sqlite3.connect, Path.unlink

            def connect(*args, **kwargs):
                db = real_connect(*args, **kwargs)
                connections.append(db)
                return db

            def unlink(path, *args, **kwargs):
                self.assertEqual(len(connections), 1)
                with self.assertRaises(sqlite3.ProgrammingError):
                    connections[0].execute("SELECT 1")
                return real_unlink(path, *args, **kwargs)

            rows = [{"kind": "footer", "complete": True, "files": 0,
                     "review_only": True, "mutation_authorized": False}]
            with patch("intelligence.library_intelligence.exact_review.sqlite3.connect", side_effect=connect), \
                 patch("intelligence.library_intelligence.exact_review.Path.unlink", new=unlink), \
                 patch("intelligence.library_intelligence.exact_review.subprocess.Popen", return_value=self.fake_process(rows)), \
                 redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
                run(Path(temporary) / "cli", root, workspace)
            self.assertEqual(list(workspace.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
