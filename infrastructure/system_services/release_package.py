"""Verified side-by-side portable Windows application installation.

Trust comes from an independently supplied manifest SHA256 (not a digest
downloaded beside an untrusted package). No elevation, execution, user-data
migration or deletion is performed. Older versions remain available for rollback.
A private user-owned installation root is required; this is not an MSI/MSIX
installer, Authenticode signer, or hostile same-user directory boundary.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import tempfile
from contextlib import contextmanager

def require(ok,message):
    if not ok:raise ValueError(message)

def digest(p):
    with p.open("rb") as stream:return hashlib.file_digest(stream,"sha256").hexdigest()

VERSION=re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}\Z")
REQUIRED={"media_cli.exe","media_bmp_worker.exe","media_video_worker.exe","media_library_review.exe","media_archive_review.exe"}
DESKTOP_REQUIRED={"media_desktop.exe","media_quick_scan_worker.exe"}
SCAN_REQUIRED={
    "runtime/python/python.exe",
    "intelligence/library_intelligence/semantic_classification.py",
    "intelligence/library_intelligence/exact_review.py",
    "intelligence/library_intelligence/scale_library_review.py",
    "intelligence/library_intelligence/edit_library_index.py",
    "models/semantic/manifest.sha256",
    "models/similarity/mobilenet_v3_large.onnx",
    "models/similarity/manifest.json",
    "qt.conf","qt-plugins/platforms/qwindows.dll","qt-plugins/sqldrivers/qsqlite.dll",
    "media_dashboard_scheduler.exe","onnxruntime.dll",
    *{"models/semantic/clip-vit-base-patch32/"+name for name in
      ("manifest.json","config.json","preprocessor_config.json","merges.txt","vocab.json",
       "tokenizer.json","tokenizer_config.json","special_tokens_map.json","model.safetensors")},
}
REQUIRED_LICENSES={"licenses/libwebp-COPYING": "5aec868f669e384a22372a4e8a1a6cd7d44c64cd451f960ca69cc170d1e13acf"}
DEVICES={"CON","PRN","AUX","NUL",*(f"COM{i}" for i in range(1,10)),*(f"LPT{i}" for i in range(1,10))}

def safe_name(name):
    require(isinstance(name,str) and len(name)<=240 and "\\" not in name and ":" not in name and
        all(p and p not in (".","..") and not p.endswith(("."," ")) and p.split(".")[0].upper() not in DEVICES
            and re.fullmatch(r"[A-Za-z0-9_. +@,-]+",p) for p in name.split("/")),"Unsafe package path")
    return PurePosixPath(name)

def ordinary(path):
    info=path.lstat()
    require(stat.S_ISREG(info.st_mode) and not path.is_symlink() and
        not getattr(info,"st_file_attributes",0)&0x400,"Package file is not ordinary")
    return info

def directory(path):
    info=path.lstat()
    require(stat.S_ISDIR(info.st_mode) and not path.is_symlink() and not getattr(info,"st_file_attributes",0)&0x400,
        "Unsafe package directory")
    return path

def load_manifest(path,expected):
    require(ordinary(path) and re.fullmatch("[0-9a-f]{64}",expected or "") and digest(path)==expected,
        "Untrusted package manifest digest")
    require(path.stat().st_size<=32*1024**2,"Manifest budget")
    m=json.loads(path.read_text(encoding="utf-8"))
    require(isinstance(m,dict) and m.get("profile","standard")=="standard" and
        m.get("release_authorized",True) is True,
        "Qualification-only candidates cannot be installed as a release")
    require(m["schema"]==1 and VERSION.fullmatch(m["version"]) and isinstance(m["files"],list) and
        1<=len(m["files"])<=100000,"Invalid package manifest")
    seen=set();total=0
    for row in m["files"]:
        pathkey=safe_name(row["path"]).as_posix().lower()
        require(pathkey!="qualification-only.txt","Qualification-only candidates cannot be installed as a release")
        require(pathkey not in seen and type(row["bytes"]) is int and 0<=row["bytes"]<=8*1024**3 and
            re.fullmatch("[0-9a-f]{64}",row["sha256"]),"Invalid package entry")
        seen.add(pathkey);total+=row["bytes"]
    require(not (seen & DESKTOP_REQUIRED) or DESKTOP_REQUIRED|SCAN_REQUIRED<=seen,
        "Incomplete desktop security, runtime or default model payload")
    require({name.lower() for name in REQUIRED|REQUIRED_LICENSES.keys()}<=seen and total<=32*1024**3,
        "Missing runtime files or codec license")
    for row in m["files"]:
        expected={name.lower():value for name,value in REQUIRED_LICENSES.items()}.get(row["path"].lower())
        if expected:
            require(row["sha256"]==expected,"Codec license digest mismatch")
    require(all(not any("/".join(k.split("/")[:i]) in seen for i in range(1,len(k.split("/")))) for k in seen),
        "File/directory collision")
    return m

def path_for(root,name):
    rel=safe_name(name)
    path=root
    for part in rel.parts[:-1]:path=directory(path/part)
    return path/rel.parts[-1]

def verify_tree(root,m):
    directory(root)
    expected={r["path"]:r for r in m["files"]};actual=set()
    for path in root.rglob("*"):
        if path.is_dir():directory(path);continue
        info=ordinary(path);rel=path.relative_to(root).as_posix()
        require(rel in expected,"Unlisted package file")
        row=expected[rel]
        require(info.st_size==row["bytes"] and digest(path)==row["sha256"],"Package byte mismatch: "+rel)
        actual.add(rel)
    require(actual==set(expected),"Missing package files")

def publish_pointer(root,version,manifest_sha):
    path=root/"active.json"
    if path.exists():ordinary(path)
    fd,name=tempfile.mkstemp(prefix="active-",dir=root)
    temp=Path(name)
    try:
        with os.fdopen(fd,"w",encoding="utf-8") as stream:
            json.dump({"schema":1,"version":version,"manifest_sha256":manifest_sha},stream)
            stream.flush();os.fsync(stream.fileno())
        os.replace(temp,path)
    finally:
        if temp.exists():temp.unlink()

@contextmanager
def locked(root):
    root.mkdir(exist_ok=True,parents=True);directory(root)
    lock=root/"install.lock"
    # Crash leaves a lock requiring explicit operator inspection; never
    # silently break a possibly live installer's lock.
    with lock.open("x",encoding="utf-8") as stream:
        stream.write(str(os.getpid()));stream.flush();os.fsync(stream.fileno())
        try:yield
        finally:
            stream.close();lock.unlink()

def install(root,source,manifest,expected):
    m=load_manifest(manifest,expected)
    root=root.absolute();source=source.resolve(strict=True)
    require(not root.resolve().is_relative_to(source) and not source.is_relative_to(root.resolve()),"Installation overlaps package")
    with locked(root):
        versions=root/"versions";versions.mkdir(exist_ok=True);directory(versions)
        manifests=root/"manifests";manifests.mkdir(exist_ok=True);directory(manifests)
        target=versions/m["version"];record=manifests/(m["version"]+".json")
        require(not target.exists() and not record.exists(),"Version already exists")
        verify_tree(source,m)
        temp=Path(tempfile.mkdtemp(prefix=".staging-",dir=versions))
        try:
            for row in m["files"]:
                src=path_for(source,row["path"]);ordinary(src)
                dst=temp.joinpath(*safe_name(row["path"]).parts);dst.parent.mkdir(parents=True,exist_ok=True)
                with src.open("rb") as a,dst.open("xb") as b:
                    shutil.copyfileobj(a,b,1024*1024);b.flush();os.fsync(b.fileno())
                require(dst.stat().st_size==row["bytes"] and digest(dst)==row["sha256"],"Staged package byte mismatch")
            verify_tree(temp,m)
            require(digest(manifest)==expected,"Manifest changed")
            # Publication of a version and its manifest precedes activation.
            # An interrupted publication cannot overwrite the active pointer.
            temp.rename(target)
            with record.open("xb") as stream:
                stream.write(manifest.read_bytes());stream.flush();os.fsync(stream.fileno())
            require(digest(record)==expected,"Installed manifest mismatch")
            publish_pointer(root,m["version"],expected)
        finally:
            if temp.exists():shutil.rmtree(temp)
    return {"installed":m["version"],"active":m["version"],"manifest_sha256":expected,"user_data_mutated":False}

def activate(root,version,expected):
    require(VERSION.fullmatch(version),"Invalid rollback version")
    with locked(root):
        manifests=directory(root/"manifests");versions=directory(root/"versions")
        m=load_manifest(manifests/(version+".json"),expected)
        require(m["version"]==version,"Version mismatch")
        verify_tree(versions/version,m)
        publish_pointer(root,version,expected)
    return {"active":version,"manifest_sha256":expected,"user_data_mutated":False}

def main():
    p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest="command",required=True)
    i=sub.add_parser("install")
    for k in ("root","source","manifest"):i.add_argument("--"+k,type=Path,required=True)
    i.add_argument("--manifest-sha256",required=True)
    a=sub.add_parser("activate");a.add_argument("--root",type=Path,required=True)
    a.add_argument("--version",required=True);a.add_argument("--manifest-sha256",required=True)
    args=p.parse_args()
    result=install(args.root,args.source,args.manifest,args.manifest_sha256) if args.command=="install" else activate(args.root,args.version,args.manifest_sha256)
    print(json.dumps(result))
if __name__=="__main__":main()
