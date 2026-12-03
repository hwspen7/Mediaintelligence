
import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import os
from pathlib import Path
import sys
import tempfile
import unittest
from infrastructure.system_services.system_job import run_job

@unittest.skipUnless(os.name=="nt","Windows Job Objects")
class JobTests(unittest.TestCase):
    def test_tree_success_and_timeout(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            a=run_job([sys.executable,"-c","print('ok')"],root/"success.log",30,512*1024**2,8)
            self.assertEqual(a["returncode"],0)
            self.assertFalse(a["timed_out"])
            self.assertEqual(a["orphaned_processes"],0)
            self.assertGreater(a["peak_job_commit_bytes"],0)
            self.assertLessEqual(a["peak_job_commit_bytes"],512*1024**2)
            # Both the bootstrap and sleeping descendant must die.
            b=run_job([sys.executable,"-c","import time;time.sleep(60)"],root/"timeout.log",2,512*1024**2,8)
            self.assertTrue(b["timed_out"])
            self.assertNotEqual(b["returncode"],0)
            self.assertEqual(b["final_active_processes"],0)
            self.assertTrue(b["log_handles_released"])
            (root/"timeout.log").unlink()
    def test_quick_exits_and_real_orphan(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            for i in range(20):
                r=run_job([sys.executable,"-c","pass"],root/f"quick-{i}.log",30,512*1024**2,8)
                self.assertEqual(r["returncode"],0)
                self.assertEqual(r["orphaned_processes"],0)
                self.assertEqual(r["final_active_processes"],0)
                self.assertTrue(r["log_handles_released"])
                (root/f"quick-{i}.log").unlink()
            # Intentionally leave a live descendant; the bounded accounting
            # grace must not allow it to pass.
            code="import subprocess,sys; subprocess.Popen([sys.executable,'-c','import time; time.sleep(60)'])"
            r=run_job([sys.executable,"-c",code],root/"orphan.log",30,512*1024**2,8)
            self.assertGreater(r["orphaned_processes"],0)
            self.assertEqual(r["final_active_processes"],0)
            self.assertTrue(r["log_handles_released"])
            # No retry or ignored PermissionError: run_job must have drained.
            (root/"orphan.log").unlink()

if __name__=="__main__":unittest.main()
