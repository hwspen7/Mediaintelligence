"""Bounded RGB bridge from the digest-pinned native AppContainer decoder.

Only raw RGB pixels cross into Python; no compressed image is parsed by
Python in this path. Native RGB8 is not a certified ICC/HDR representation.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import json
from pathlib import Path
import subprocess
import tempfile
import numpy as np
from intelligence.perceptual_quality.quality_reference_review import digest,require

def parse(stream,expected):
    header=stream.readline(4097)
    require(len(header)<=4096 and header.endswith(b"\n"),"Invalid RGB header")
    data=json.loads(header)
    w,h,n=data["width"],data["height"],data["bytes"]
    require(data["schema"]==1 and data["encoding"]=="native_rgb8" and data["source_sha256"]==expected and
        data["review_only"] is True and type(w) is int and type(h) is int and type(n) is int and
        32<=w and 32<=h and w*h<=24_000_000 and n==w*h*3,"RGB geometry or identity")
    payload=stream.read(n)
    require(len(payload)==n and not stream.read(1),"Truncated or trailing RGB data")
    return np.frombuffer(payload,dtype=np.uint8).reshape(h,w,3).copy()

def decode(source,expected,cli,cli_sha,worker,worker_sha,workspace):
    require(digest(source)==expected and digest(cli)==cli_sha and digest(worker)==worker_sha,"Native input identity")
    with tempfile.TemporaryFile() as output,tempfile.TemporaryFile() as err:
        # The native command bounds dimensions and emits at most 72 MB.
        # It owns the AppContainer worker and its job/timeout lifetime.
        p=subprocess.run([str(cli),"image-rgb-appcontainer",str(workspace),str(worker),str(worker.stat().st_size),
            worker_sha,str(source)],stdout=output,stderr=err,timeout=150)
        if p.returncode:
            err.seek(0,2);err.seek(max(0,err.tell()-4096))
            raise ValueError(f"Native RGB exit {p.returncode}: "+err.read(4096).decode(errors="replace"))
        require(output.tell()<=72_004_096,"Native RGB budget")
        output.seek(0);x=parse(output,expected)
    require(digest(source)==expected and digest(cli)==cli_sha and digest(worker)==worker_sha,"Native dependency changed")
    return x
