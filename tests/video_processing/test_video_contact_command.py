"""End-to-end AppContainer contact pages against the independent six-color fixture."""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main(cli, worker, fixture):
    before = sha(fixture)
    expected = [(220, 30, 30), (30, 220, 30), (30, 30, 220),
                (210, 210, 30), (210, 30, 210), (30, 210, 210)]
    parent = Path(os.environ["MEDIA_CI_WORKSPACE_PARENT"])
    with tempfile.TemporaryDirectory(dir=parent, prefix="media-contact-") as temporary:
        workspace = Path(temporary) / "workspace"
        subprocess.run([str(cli), "workspace-init", str(workspace)], check=True, timeout=20)
        stem = [str(cli), "video-contact-page-appcontainer", str(workspace),
                str(worker), str(worker.stat().st_size), sha(worker), str(fixture), "1000"]
        for first, count, more in ((0, 2, True), (2, 2, True), (4, 2, False), (5, 1, False)):
            run = subprocess.run(stem + [str(first), "2"], capture_output=True,
                                 check=True, timeout=150)
            page = json.loads(run.stdout)
            assert page["review_only"] is True and page["source_sha256"] == before
            assert page["first"] == first and page["period_ms"] == 1000
            assert page["width"] == page["height"] == 32 and page["more"] is more
            assert len(page["frames"]) == count
            for offset, frame in enumerate(page["frames"]):
                index = first + offset
                assert frame["sample"] == index and frame["time_ms"] == index * 1000
                pixels = bytes.fromhex(frame["rgb_hex"])
                assert len(pixels) == 32 * 32 * 3
                center = pixels[(16 * 32 + 16) * 3:(16 * 32 + 16) * 3 + 3]
                assert all(abs(actual - reference) <= 22 for actual, reference in zip(center, expected[index]))
        invalid = subprocess.run(stem + ["0", "13"], capture_output=True, timeout=20)
        assert invalid.returncode != 0 and not invalid.stdout.strip()
    assert sha(fixture) == before
    print("Video contact pages: PASS")


if __name__ == "__main__":
    main(*(Path(argument).resolve(strict=True) for argument in sys.argv[1:4]))
