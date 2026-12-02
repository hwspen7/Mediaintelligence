"""Reorganize the qualified repository into bounded functional domains."""
import ast
from collections import Counter
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import posixpath
import re
import subprocess

root=Path.cwd()
BASE="79b7b862e1a36f9b7af088326591fde9a3f94a82"
DOMAINS={".github","applications","engine","include","tests","analysis","qualification","docs","compatibility","models","fixtures","tooling"}
def git(*args):
    return subprocess.check_output(["git",*args],cwd=root)
assert git("rev-parse","HEAD").decode().strip()==BASE,"Unexpected migration baseline"
assert not git("status","--porcelain","--untracked-files=normal").strip(),"Migration requires a clean checkout"
files=git("ls-files","-z").decode().strip("\0").split("\0")
def groups(spec):
    result={}
    for category,names in spec.items():
        for name in names.split():
            assert name not in result,name
            result[name]=category
    return result
native=groups({
    "image":"bmp_decode bmp_worker_ipc image_detail image_intelligence image_preprocess image_registration local_geometry projective_geometry visual_features perceptual_image",
    "video":"frame_cadence hevc_mp4_color hevc_sps_color long_video_review temporal_diagnostics variable_speed_review video_candidates video_detail_review video_edit_keys video_geometry video_intelligence video_p010 video_review video_rgb_surface video_sampling_clock video_spatial_registration video_yuv_surface vp9_color_header edit_review",
    "audio":"audio_channel_quality audio_fingerprint audio_intelligence",
    "quality":"natural_statistics perceptual_diagnostics perceptual_reference quality_analysis representative_quality",
    "index":"ann_index duplicates feature_vector fingerprint_cache persistent_ann review_grouping sharded_ann workspace_index",
    "storage":"directory_watcher file_reader inventory linux_storage media_probe",
    "transaction":"batch_rename recovery_catalog recovery_request rename_plan transaction transfer",
    "security":"integrity io_faults journal_protection mutation_gate path_policy private_workspace worker_containment",
    "runtime":"binary_protocol bounded_queue io_scheduler parallel platform_resources resource_budget task_lifecycle worker_budget",
    "inference":"model_manifest onnx_inference",
})
ntest=groups({
    "image":"bmp_decode image_preprocess visual_features abnormal_bmp_worker",
    "video":"video_intelligence video_runtime",
    "index":"ann_index cache external_duplicates feature_job feature_search index persistent_ann review_grouping workspace_index",
    "storage":"database_concurrency database_crash filesystem_capacity inventory linux_storage schema_history sqlite_allocation watcher windows_capacity",
    "transaction":"batch recovery_catalog transaction transfer",
    "security":"allocation_fault containment decoder_isolation journal_protection metadata_audit process_gate release_boundary",
    "runtime":"budget controlled_runtime physical_scheduler pipeline_protocol platform_resources scheduler stream",
    "inference":"model_manifest",
    "integration":"foundation intelligence_foundation media_probe p1_algorithms",
    "performance":"media_benchmark media_fuzz resident_soak stress",
})
docs=groups({
    "architecture":"architecture configuration external-memory feature-checkpoints media-intelligence resource-pressure unified-library-review",
    "algorithms":"audio-intelligence image-precision-quality p1-media-workflows",
    "security":"cache-trust decoder-boundary dependency-policy fault-injection metadata-audit operation-approval reliability-contract",
    "qualification":"advanced-media-qualification foundation-acceptance local-qualification p0-release-gates performance-gates production-quality-evidence testing",
})
def test_domain(stem):
    if stem.startswith("test_audio_"):return "audio"
    if stem.startswith("test_image_"):
        return "forensics" if any(x in stem for x in ("forensic","provenance","compression","upscale","binary")) else "image"
    if stem.startswith("test_quality_"):return "quality"
    if stem in {"test_edit_corpus","test_edit_library_index"}:return "index"
    if stem=="test_p0_logic":return "integration"
    if stem in {"test_qualification_cleanup","test_qualification_dependencies","test_release_package","test_system_job"}:return "tooling"
    raise ValueError(stem)
def qual_domain(stem):
    if stem.startswith("verify_audio_"):return "audio"
    if stem.startswith("verify_image_") or stem in {"verify_visual_intelligence","verify_natural_media"}:return "image"
    if stem in {"verify_complex_video_gaps","verify_video_media","verify_native_media","verify_advanced_media","verify_edit_corpus"}:return "video"
    if stem in {"verify_hdr_reference","verify_perceptual_quality_gaps","verify_quality_corpus","verify_production_quality"}:return "quality"
    if stem in {"verify_cpu_inference","verify_native_onnx","qualification_dependencies"}:return "inference"
    if stem in {"verify_archived_database","verify_library_review","verify_p0_corpus","verify_p0_workflows","verify_p1_workflows"}:return "library"
    if stem in {"verify_system_safety","verify_repository_conventions","qualification_cleanup"}:return "system"
    if stem in {"check_performance","run_soak"}:return "performance"
    if stem in {"run_qualification","qualify_remaining_algorithms","verify_release_readiness"}:return "release"
    raise ValueError(stem)
def dest(p):
    q=PurePosixPath(p);f=q.parts;n=q.name;stem=q.stem
    if f[0]=="app":return "applications/"+"/".join(f[1:])
    if f[:2] in {("core","src"),("include","media")}:
        return ("engine" if f[0]=="core" else "include")+"/"+native[stem]+"/"+n
    if f[0]=="legacy":return "compatibility/"+"/".join(f[1:])
    if f[0]=="model":return "models/"+"/".join(f[1:])
    if f[0]=="docs":return "docs/"+docs[stem]+"/"+n
    if f[:2] in {("tests","fixtures"),("tests","native-video"),("tests","schema")}:
        category={"fixtures":"corpora","native-video":"native-video","schema":"schema"}[f[1]]
        return "fixtures/"+category+"/"+n
    if f[:2]==("tests","native"):return "tests/"+ntest[stem.removesuffix("_tests")]+"/"+n
    if f[:2]==("tests","python"):
        return "tests/"+("support" if n=="__init__.py" else test_domain(stem))+"/"+n
    if f[0]=="tools":
        if f[:2]==("tools","qualification"):
            return "qualification/__init__.py" if n=="__init__.py" else "qualification/"+qual_domain(stem)+"/"+n
        if len(f)==3 and f[1] in {"audio","image","quality","library"}:
            return "analysis/"+f[1]+"/"+n
        if len(f)==3 and f[1] in {"system","dependencies"}:
            return "tooling/"+f[1]+"/"+n
        if len(f)==2:return "tooling/"+n
        raise ValueError(p)
    return p
moves={p:dest(p) for p in files}
assert len(set(v.casefold() for v in moves.values()))==len(files)
assert all(len(PurePosixPath(v).parts)<=3 for v in moves.values())
assert {v.split("/")[0] for v in moves.values() if "/" in v}==DOMAINS
pairs={p:v for p,v in moves.items() if p!=v}
for p,v in moves.items():
    if p.startswith("include/media/"):pairs[p.removeprefix("include/")]=v.removeprefix("include/")
    if p.endswith(".py") and p!=v:
        op=p[:-3].replace("/",".");np=v[:-3].replace("/",".")
        if not op.endswith(".__init__"):pairs[op]=np
# Path prefixes that have a single destination. Split-domain references are
# handled explicitly, including CMake's generated test source paths.
prefixes={"app/cli":"applications/cli","app/gui":"applications/gui","app/worker":"applications/worker",
    "model/mobilenet":"models/mobilenet","tests/fixtures":"fixtures/corpora","tests/native-video":"fixtures/native-video",
    "tests/schema":"fixtures/schema","tools/audio":"analysis/audio","tools/image":"analysis/image",
    "tools/quality":"analysis/quality","tools/library":"analysis/library","tools/dependencies":"tooling/dependencies",
    "tools/system":"tooling/system","tools/qualification":"qualification","legacy/common":"compatibility/common",
    "legacy/feature":"compatibility/feature","legacy/service":"compatibility/service","legacy/util":"compatibility/util"}
pairs.update(prefixes)
pairs.update({"legacy.common":"compatibility.common","legacy.feature":"compatibility.feature",
    "legacy.service":"compatibility.service","legacy.util":"compatibility.util",
    "tools.audio":"analysis.audio","tools.image":"analysis.image","tools.quality":"analysis.quality",
    "tools.library":"analysis.library","tools.system":"tooling.system","tools.dependencies":"tooling.dependencies"})
pairs.update({p.replace("/","\\"):v.replace("/","\\") for p,v in list(pairs.items()) if "/" in p})
pattern=re.compile("|".join(re.escape(k) for k in sorted(pairs,key=len,reverse=True)))
def text_replace(s):return pattern.sub(lambda m:pairs[m.group()],s)
def markdown_links(s,p,v):
    def repl(m):
        link=m.group(2)
        if not link or link.startswith(("#","/")) or re.match(r"^[a-zA-Z][a-zA-Z0-9+.-]*:",link):return m.group()
        path,sep,fragment=link.partition("#")
        target=posixpath.normpath(posixpath.join(posixpath.dirname(p),path))
        if target not in moves:return m.group()
        # Mark the relative result temporarily to avoid a second path rewrite.
        new=posixpath.relpath(moves[target],posixpath.dirname(v) or ".")
        key=f"@@REPOSITORY_LINK_{len(protected)}@@"
        protected[key]=m.group(1)+new+sep+fragment+m.group(3)
        return key
    return re.sub(r"(\]\()([^\s()]+)(\))",repl,s)
source_map="\n".join(f"  set(media_test_source_{PurePosixPath(p).stem.removesuffix('_tests')} {v})" for p,v in sorted(moves.items()) if p.startswith("tests/native/") and p.endswith("_tests.cpp"))
def transform(s,p,v):
    global protected
    protected={}
    if p.endswith(".md"):s=markdown_links(s,p,v)
    s=text_replace(s)
    for key,value in protected.items():s=s.replace(key,value)
    if p=="CMakeLists.txt":
        old="  foreach(test IN ITEMS "
        assert s.count(old)==1
        s=s.replace(old,source_map+"\n"+old)
        old="tests/native/${test}_tests.cpp"
        assert s.count(old)==1
        s=s.replace(old,"${media_test_source_${test}}")
    if p=="legacy/common/constant.py":
        old="os.path.join(project_root, 'model')"
        assert s.count(old)==1
        s=s.replace(old,"os.path.join(project_root, 'models')")
    if p=="tools/qualification/verify_cpu_inference.py":
        old='root / "model" / "mobilenet"'
        assert s.count(old)==1
        s=s.replace(old,'root / "models" / "mobilenet"')
    if p.endswith(".py"):
        # Existing standalone entry points and their repository roots remain
        # exactly two directories deep. Top-level package initializers are inert.
        ast.parse(s,filename=v)
    # Discovery must recurse from the package root rather than the old flat folder.
    s=re.sub(r"(?<=-s )tests/python(?=[\s\"']|$)","tests -t .",s)
    s=re.sub(r"(?<=--start-directory )tests/python(?=[\s\"']|$)","tests --top-level-directory .",s)
    return s
data={}
original_bytes={}
for p,v in moves.items():
    old=(root/p).read_bytes()
    original_bytes[p]=hashlib.sha256(old).hexdigest()
    if PurePosixPath(p).suffix.lower() in {".pth",".mp4"}:continue
    s=old.decode("utf-8-sig")
    t=transform(s,p,v)
    if t!=s:
        if b"\r\n" in old:t=t.replace("\r\n","\n").replace("\n","\r\n")
        data[v]=(b"\xef\xbb\xbf" if old.startswith(b"\xef\xbb\xbf") else b"")+t.encode("utf-8")
for p,v in moves.items():
    if p!=v:
        (root/v).parent.mkdir(parents=True,exist_ok=True)
        git("mv","--",p,v)
for p,b in data.items():(root/p).write_bytes(b)
# Every module-bearing directory must be importable and discoverable.
packages=set()
for v in moves.values():
    if not v.endswith(".py") or "/" not in v:continue
    q=PurePosixPath(v).parent
    while q!=PurePosixPath("."):
        packages.add(str(q));q=q.parent
for p in sorted(packages):
    f=root/p/"__init__.py"
    if not f.exists():f.write_text('"""MediaIntelligence package."""\n',encoding="utf-8")
# Extend the existing convention gate without discarding its language checks.
check=root/moves["tools/qualification/verify_repository_conventions.py"]
s=check.read_text(encoding="utf-8")
marker="    scanned=0;python_files=0;issues=[]"
assert s.count(marker)==1
s=s.replace(marker,marker+"""
    from collections import Counter
    paths=[Path(entry.decode("utf-8")) for entry in entries if entry]
    top={p.parts[0] for p in paths if len(p.parts)>1}
    expected={".github","applications","engine","include","tests","analysis","qualification","docs","compatibility","models","fixtures","tooling"}
    if top!=expected:issues.append(f"Unexpected top-level directories: {sorted(top^expected)}")
    for directory,count in Counter(str(p.parent) for p in paths).items():
        if count>20:issues.append(f"{directory}: {count} files exceeds directory capacity")
""")
check.write_text(s,encoding="utf-8")
git("add","-A")
actual=set(git("ls-files","-z").decode().strip("\0").split("\0"))
assert set(moves.values())<=actual
assert not ({p for p,v in moves.items() if p!=v}&actual)
assert all(len(PurePosixPath(p).parts)<=3 for p in actual)
counts=Counter(str(PurePosixPath(p).parent) for p in actual)
assert max(counts.values())<=20,counts
errors=[]
for p in sorted(actual):
    if PurePosixPath(p).suffix.lower() in {".pth",".mp4"}:continue
    s=(root/p).read_text(encoding="utf-8-sig")
    for old,new in pairs.items():
        if old==new:continue
        if re.search(r"(?<![\w/\\.-])"+re.escape(old)+r"(?![\w.-])",s):errors.append((p,old))
    if p.endswith(".py"):
        tree=ast.parse(s,filename=p)
        for node in ast.walk(tree):
            imports=[node.module] if isinstance(node,ast.ImportFrom) and node.module and not node.level else [a.name for a in node.names] if isinstance(node,ast.Import) else []
            for m in imports:
                if m.split(".")[0] in DOMAINS:
                    q=root/m.replace(".","/")
                    if not (q.with_suffix(".py").is_file() or q.is_dir()):errors.append((p,node.lineno,m))
        if re.search(r"\b(?:tools|legacy)\.[a-zA-Z_]",s):errors.append((p,"old package reference"))
    if p.endswith((".cpp",".hpp")):
        for match in re.finditer(r'^\s*#\s*include\s*"([^"]+)"',s,re.M):
            h=match.group(1)
            if h.startswith("media/"):errors.append((p,"old include",h))
            if not ((root/p).parent/h).is_file() and not (root/"include"/h).is_file():errors.append((p,"missing local include",h))
if errors:raise RuntimeError("\n".join(map(str,errors)))
for p,v in moves.items():
    if v not in data and p not in {"tools/qualification/verify_repository_conventions.py"}:
        assert hashlib.sha256((root/v).read_bytes()).hexdigest()==original_bytes[p],p
print(json.dumps({"original_files":len(files),"tracked_files":len(actual),"mapped":len(moves),"moved":sum(p!=v for p,v in moves.items()),"root_directories":sorted(DOMAINS),"max_depth":2,"directory_counts":dict(sorted(counts.items()))},indent=2))
print("Functional architecture mapping and static references PASS")
