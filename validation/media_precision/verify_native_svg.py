"""Require actual SVG raster pixels and fail-closed malicious XML behavior."""
import argparse
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path


def run(*command, good=True):
    p = subprocess.run(list(map(str, command)), capture_output=True, timeout=180)
    if good:
        if p.returncode:
            raise RuntimeError(f"SVG command failed: {p.stderr[-2000:]!r}")
    elif p.returncode == 0 or p.stdout:
        raise RuntimeError("Unsupported SVG produced a result")
    return p.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("cli", "worker", "output"):
        p.add_argument("--" + key, type=Path, required=True)
    a = p.parse_args()
    if a.output.exists():
        raise RuntimeError("Existing acceptance output")
    cli, worker = a.cli.resolve(strict=True), a.worker.resolve(strict=True)
    digest = hashlib.sha256(worker.read_bytes()).hexdigest()
    root = '<svg xmlns="http://www.w3.org/2000/svg" width="64" height="32">'
    good = root + '<rect width="32" height="32" fill="#ff0000"/><rect x="32" width="32" height="32" fill="#0000ff"/></svg>'
    expected = (bytes([255, 0, 0]) * 32 + bytes([0, 0, 255]) * 32) * 32
    bad = {
        "doctype": '<!DOCTYPE svg [<!ENTITY x SYSTEM "file:///C:/Windows/win.ini">]>' + root + "&x;</svg>",
        "script": root + "<script>1</script></svg>",
        "event": root + '<rect width="64" height="32" onload="x"/></svg>',
        "image": root + '<image href="https://example.invalid/a.png"/></svg>',
        "external_paint": root + '<rect width="64" height="32" fill="url(https://example.invalid/a)"/></svg>',
        "mixed_paint": root + '<rect width="64" height="32" fill="Url(foo)"/></svg>',
        "escaped_paint": root + '<rect width="64" height="32" fill="&#117;rl(foo)"/></svg>',
        "external_stylesheet": '<?xml-stylesheet href="https://example.invalid/a.css"?>' + root + "</svg>",
        "use_cycle": root + '<g id="x"><use href="#x"/></g></svg>',
        "filter": root + '<filter id="x"><feGaussianBlur stdDeviation="100000"/></filter></svg>',
        "huge_extent": root.replace('width="64"', 'width="999999"') + "</svg>",
        "numeric_overflow": root + '<path d="M1e999 0L1 1"/></svg>',
        "deep": root + "<g>" * 40 + "</g>" * 40 + "</svg>",
        "missing_paint": root + '<rect width="64" height="32" fill="url(#missing)"/></svg>',
        "duplicate_id": root + '<g id="a"/><g id="a"/></svg>',
        "recursive_clip": root + '<defs><clipPath id="a"><rect clip-path="url(#a)"/></clipPath></defs></svg>',
        "foreign_namespace": root + '<g xmlns="https://example.invalid/svg"/></svg>',
        "truncated": good[:-4],
    }
    with tempfile.TemporaryDirectory(prefix="media-svg-") as d:
        base = Path(d)
        workspace = base / "workspace"
        run(cli, "workspace-init", workspace)
        common = (cli, "image-rgb-appcontainer", workspace, worker, worker.stat().st_size, digest)
        path = base / "fixture.svg"
        path.write_text(good, encoding="utf-8")
        result = run(*common, path)
        head, rgb = result.split(b"\n", 1)
        meta = json.loads(head)
        if meta["width"] != 64 or meta["height"] != 32 or rgb != expected:
            raise RuntimeError("SVG raster disagrees with exact independent pixel oracle")
        if run(*common, path) != result or path.read_text(encoding="utf-8") != good:
            raise RuntimeError("SVG raster repeatability or source integrity")
        for key, value in bad.items():
            path.write_text(value, encoding="utf-8")
            run(*common, path, good=False)
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps({"passed": True, "worker_sha256": digest,
        "rgb_sha256": hashlib.sha256(expected).hexdigest(), "rejected": sorted(bad)}, indent=2) + "\n",
        encoding="utf-8")
    print("Passive SVG pixel and malicious XML oracles passed")


if __name__ == "__main__":
    main()
