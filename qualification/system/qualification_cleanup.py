"""Strict cleanup of newly generated P0 qualification fixtures.

Windows filesystem calls must use extended-length absolute paths throughout
recursive removal. Keep the ordinary path for provenance and native commands.
This helper is not a general media-library deletion API.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import os
from pathlib import Path
import shutil
import stat

def filesystem_path(path):
    path=Path(os.path.abspath(path))
    if os.name!="nt":return path
    name=str(path)
    if name.startswith("\\\\?\\") or name.startswith("\\\\.\\"):
        raise ValueError("Expected ordinary absolute fixture path")
    if name.startswith("\\\\"):
        return Path("\\\\?\\UNC\\"+name[2:])
    return Path("\\\\?\\"+name)

def cleanup_fixture(base,scratch):
    base=Path(os.path.abspath(base))
    scratch=Path(scratch).resolve(strict=True)
    if base.parent!=scratch or not base.name.startswith("p0-native-") or len(base.name)<=len("p0-native-"):
        raise ValueError("Cleanup requires a newly generated direct P0 scratch child")
    target=filesystem_path(base)
    info=target.lstat()
    if not stat.S_ISDIR(info.st_mode) or stat.S_ISLNK(info.st_mode) or getattr(info,"st_file_attributes",0)&0x400:
        raise ValueError("Fixture root must be an ordinary directory")
    # Do not suppress errors. shutil.rmtree on Windows does not traverse
    # directory junctions. Prefixing the root also prefixes all descendants.
    shutil.rmtree(target)
    try:
        target.lstat()
    except FileNotFoundError:
        return
    raise RuntimeError("Fixture cleanup did not remove the directory")
