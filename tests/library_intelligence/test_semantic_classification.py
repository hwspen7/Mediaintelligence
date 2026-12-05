import io
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from intelligence.library_intelligence import semantic_classification as semantic


def row(path, media="image"):
    return {"kind": "file", "review_only": True, "mutation_authorized": False,
            "path": path, "media": media, "sha256": "a"*64, "bytes": 1}


def stream(rows):
    footer = {"kind": "footer", "complete": True, "review_only": True,
              "mutation_authorized": False, "files": len(rows)}
    return io.BytesIO(b"".join((json.dumps(v)+"\n").encode() for v in [*rows, footer]))


class SemanticTests(unittest.TestCase):
    def test_scores_and_abstention(self):
        scores = [0.91] + [0.01]*9
        self.assertEqual(semantic.choose(scores)[0], "People")
        self.assertEqual(semantic.choose([0.1]*10)[0], "Uncertain")
        with self.assertRaises(ValueError):
            semantic.choose([float("nan")]*10)

    def test_model_manifest_integrity(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            files = {}
            for name in semantic.ASSETS:
                target = root / name
                target.write_bytes(name.encode("utf-8"))
                files[name] = semantic.digest(target)
            manifest = root / "manifest.json"
            manifest.write_text(json.dumps({"schema": 1, "repo": semantic.REPO,
                "revision": semantic.REVISION, "files": files}), encoding="utf-8")
            expected = semantic.digest(manifest)
            self.assertEqual(semantic.verify_model(manifest, expected)["files"], files)
            with self.assertRaises(ValueError):
                semantic.verify_model(manifest, "0"*64)
            (root / semantic.ASSETS[0]).write_bytes(b"tampered")
            with self.assertRaises(ValueError):
                semantic.verify_model(manifest, expected)

    def test_default_device(self):
        from types import SimpleNamespace
        import sys
        for available, expected in ((True, "cuda"), (False, "cpu")):
            mock = SimpleNamespace(cuda=SimpleNamespace(is_available=lambda: available))
            with patch.dict(sys.modules, {"torch": mock}):
                self.assertEqual(semantic.resolve_device("auto"), expected)
                self.assertEqual(semantic.resolve_device("cpu"), "cpu")
                if not available:
                    with self.assertRaises(ValueError):
                        semantic.resolve_device("cuda")

    def test_inventory_fail_closed(self):
        self.assertEqual(len(list(semantic.inventory(stream([row("a.png")])))), 1)
        for name in ("../a", "a/../b", "/a", "a\\b", "C:/a", "a//b"):
            with self.assertRaises(ValueError):
                list(semantic.inventory(stream([row(name)])))
        with self.assertRaises(ValueError):
            list(semantic.inventory(io.BytesIO(b"")))
        malformed = row("a.png")
        malformed["mutation_authorized"] = True
        with self.assertRaises(ValueError):
            list(semantic.inventory(stream([malformed])))

    def test_cancellation_never_publishes_partial_rows(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root/"a.png").write_bytes(b"x")
            db = sqlite3.connect(":memory:")
            semantic.create_database(db, root, "b"*64, "cpu")
            def decode(*_):
                semantic.CANCELLED.set()
                return bytes(3), 1, 1
            try:
                with self.assertRaises(semantic.ScanCancelled):
                    semantic.classify_rows(db, iter([row("a.png")]), root,
                                           lambda *_: [0.91]+[0.01]*9, decode)
                self.assertEqual(db.execute("SELECT count(*) FROM classification").fetchone()[0], 0)
                self.assertEqual(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()[0], "incomplete")
            finally:
                semantic.CANCELLED.clear()
                db.close()

    def test_parallel_batch_matches_serial(self):
        import threading
        import time
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            rows = [row(f"{i}.png") for i in range(13)] + [row("audio.wav", "audio"), row("missing.png")]
            for item in rows[:13]:
                (root/item["path"]).write_bytes(b"x")
            lock = threading.Lock()
            active = peak = 0
            batch_calls = []
            progress = []
            def decode(*_):
                nonlocal active, peak
                with lock:
                    active += 1
                    peak = max(peak, active)
                try:
                    time.sleep(.02)
                    return bytes(3), 1, 1
                finally:
                    with lock:
                        active -= 1
            def predict(*_):
                return [0.91]+[0.01]*9
            def batch(previews):
                batch_calls.append(len(previews))
                return [predict(*item) for item in previews]
            predict.batch = batch
            db = sqlite3.connect(":memory:")
            semantic.create_database(db, root, "b"*64, "cpu")
            counts = semantic.classify_rows(db, iter(rows), root, predict, decode,
                                            workers=4, batch_size=8,
                                            progress=lambda done, stage: progress.append(done))
            self.assertEqual(dict(counts), {"People":13,"Unsupported":1,"Failed":1})
            self.assertGreater(peak, 1)
            self.assertLessEqual(peak, 4)
            self.assertEqual(batch_calls, [8,5])
            self.assertEqual(progress[-1], 15)
            self.assertEqual(progress, sorted(progress))
            actual = db.execute("SELECT path,category,score,evidence FROM classification ORDER BY id").fetchall()
            db.close()
            db = sqlite3.connect(":memory:")
            semantic.create_database(db, root, "b"*64, "cpu")
            semantic.classify_rows(db, iter(rows), root, lambda *_: predict(), decode)
            self.assertEqual(actual, db.execute("SELECT path,category,score,evidence FROM classification ORDER BY id").fetchall())
            db.close()

    def test_database_groups_coverage_and_failures(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name in ("a.png", "b.mp4"):
                (root/name).write_bytes(b"x")
            db = sqlite3.connect(":memory:")
            semantic.create_database(db, root, "b"*64, "cpu")
            counts = semantic.classify_rows(
                db, semantic.inventory(stream([row("a.png"), row("b.mp4", "video"),
                                               row("c.wav", "audio"), row("missing.png")])),
                root, lambda *_: [0.91]+[0.01]*9, lambda *_: (b"\x00\x00\x00", 1, 1))
            self.assertEqual(dict(counts), {"People": 2, "Unsupported": 1, "Failed": 1})
            self.assertEqual(db.execute("SELECT count(*) FROM classification").fetchone()[0], 4)
            self.assertEqual(db.execute("SELECT scope FROM classification WHERE path='b.mp4'").fetchone()[0],
                             "representative_frame")
            self.assertEqual(db.execute("SELECT value FROM metadata WHERE key='mutation_authorized'").fetchone()[0],
                             "false")
            db.close()


if __name__ == "__main__":
    unittest.main()
