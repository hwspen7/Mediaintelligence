"""Migrate repository paths atomically in a disposable checkout."""
import ast
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys
import json

root=Path.cwd()
def git(*args):
    return subprocess.check_output(["git",*args],cwd=root)
files=git("ls-files","-z").decode().strip("\0").split("\0")
def category(stem):
    if stem.startswith(("verify_","qualify_")) or stem in {"run_qualification","run_soak","qualification_cleanup","qualification_dependencies","check_performance"}:return "qualification"
    if "audio" in stem:return "audio"
    if "image" in stem:return "image"
    if stem.startswith("quality_") or stem=="hdr_display_color":return "quality"
    if "video" in stem:return "video"
    if stem in {"provision_onnx_sdk","dependency_report","compare_inference_evidence","export_extra_embedding"}:return "dependencies"
    if stem in {"system_job","release_package","cross_volume_archive"}:return "system"
    return "library"
def dest(p):
    q=PurePosixPath(p);n=q.name
    if p.startswith("core/include/media/"):return "include/media/"+n
    if p.startswith("tests/fixtures/native-video/"):return "tests/native-video/"+n
    if p.startswith("tests/fixtures/schema/"):return "tests/schema/"+n
    if q.parent==PurePosixPath("tests") and q.suffix==".cpp":return "tests/native/"+n
    if q.parent==PurePosixPath("tools"):
        if n.startswith("test_") and q.suffix==".py":return "tests/python/"+n
        if q.suffix==".py":return "tools/"+category(q.stem)+"/"+n
        if n.startswith("requirements-"):return "tools/dependencies/"+n
    if q.parts[0] in {"common","feature","service","util"}:return "legacy/"+p
    return p
moves={p:dest(p) for p in files}
assert len(set(v.casefold() for v in moves.values()))==len(files)
assert all(len(PurePosixPath(v).parts)<=3 for v in moves.values())
toolmap={PurePosixPath(p).name:v for p,v in moves.items() if p.startswith("tools/") and p.endswith(".py")}
names={PurePosixPath(p).name:v for p,v in moves.items() if p.startswith("tools/")}
mods={PurePosixPath(p).stem:v[:-3].replace("/",".") for p,v in moves.items() if p.startswith("tools/") and p.endswith(".py")}
mods.update({"tools."+k:v for k,v in list(mods.items())})
pairs={p:v for p,v in moves.items() if p!=v}
pairs.update({"core/include/media/testing":"include/media","core/include/media":"include/media","core/include":"include","media/testing/io_faults.hpp":"media/io_faults.hpp","tests/fixtures/native-video":"tests/native-video","tests/fixtures/schema":"tests/schema","tests/${test}_tests.cpp":"tests/native/${test}_tests.cpp"})
pairs.update({p.replace("/","\\"):v.replace("/","\\") for p,v in list(pairs.items())})
pattern=re.compile("|".join(re.escape(k) for k in sorted(pairs,key=len,reverse=True)))
def resolve(n):
    if n in mods:return mods[n]
    if n.split(".")[0] in {"common","feature","service","util"}:return "legacy."+n
    return n
def resolve_mock(n):
    for key in sorted(mods,key=len,reverse=True):
        if n==key or n.startswith(key+"."):return mods[key]+n[len(key):]
    return resolve(n)
def rewrite_imports(s,p):
    tree=ast.parse(s,filename=p)
    lines=s.splitlines(keepends=True);starts=[0]
    for line in lines:starts.append(starts[-1]+len(line))
    def at(l,c):return starts[l-1]+len(lines[l-1].encode()[:c].decode())
    edits=[]
    def replace(node,value):
        edits.append((at(node.lineno,node.col_offset),at(node.end_lineno,node.end_col_offset),value))
    for node in ast.walk(tree):
        if isinstance(node,ast.ImportFrom) and node.level==0 and node.module:
            if node.module=="tools":
                for a in node.names:
                    if a.name not in mods:raise ValueError((p,node.lineno,a.name))
                replace(node,"\n".join("from "+mods[a.name].rsplit(".",1)[0]+" import "+a.name+(" as "+a.asname if a.asname else "") for a in node.names))
            else:
                target=resolve(node.module)
                if target!=node.module:
                    a,b=at(node.lineno,node.col_offset),at(node.end_lineno,node.end_col_offset)
                    segment=s[a:b]
                    rewritten=re.sub(r"(?<=\bfrom\s)"+re.escape(node.module)+r"\b",target,segment,count=1)
                    if segment==rewritten:raise ValueError((p,node.lineno))
                    edits.append((a,b,rewritten))
        elif isinstance(node,ast.Import):
            for a in node.names:
                target=resolve(a.name)
                if target!=a.name:
                    if "." in a.name and not a.asname:raise ValueError((p,node.lineno,a.name))
                    replace(a,target+" as "+(a.asname or a.name))
        elif isinstance(node,ast.Call) and node.args:
            f=node.func
            n=f.attr if isinstance(f,ast.Attribute) else f.id if isinstance(f,ast.Name) else ""
            a=node.args[0]
            mock_call=n=="patch" or (isinstance(f,ast.Attribute) and isinstance(f.value,ast.Name) and f.value.id=="patch" and n in {"multiple","dict"})
            if (n in {"import_module","__import__"} or mock_call) and isinstance(a,ast.Constant) and isinstance(a.value,str):
                target=resolve_mock(a.value) if mock_call else resolve(a.value)
                if target!=a.value:replace(a,repr(target))
    for a,b,v in sorted(edits,reverse=True):s=s[:a]+v+s[b:]
    return s
def transform(s,p,v):
    s=pattern.sub(lambda m:pairs[m.group()],s)
    s=re.sub(r"(?<=-s )tools(?=[\s\"']|$)","tests/python",s)
    s=re.sub(r"(?<=--start-directory )tools(?=[\s\"']|$)","tests/python",s)
    s=re.sub(r"(?<=PYTHONPATH=)tools(?=[\s\"']|$)",".",s)
    if not p.endswith(".py"):return s
    s=re.sub(r"(['\"])tools\1\s*/\s*(['\"])([\w.-]+)\2",lambda m:repr(names[m.group(3)]) if m.group(3) in names else m.group(),s)
    s,n=re.subn(r"(['\"])tools\1\s*/\s*(script|name|filename|tool)(?![\w.])",lambda m:"TOOL_PATHS["+m.group(2)+"]",s)
    delta=len(PurePosixPath(v).parts)-len(PurePosixPath(p).parts)
    if delta:
        def adjust(m):
            k=int(m.group(2))
            if k==0:raise ValueError((p,"sibling path"))
            return m.group(1)+str(k+delta)+m.group(3)
        s=re.sub(r"(Path\(__file__\)(?:\.resolve\(\))?\.parents\[)(\d+)(\])",adjust,s)
        s=re.sub(r"Path\(__file__\)(?:\.resolve\(\))?(?:\.parent){2,}",lambda m:m.group()+".parent"*delta,s)
        for line in s.splitlines():
            if "__file__" in line and (re.search(r"\.with_name\(",line) or re.search(r"Path\(__file__\)(?:\.resolve\(\))?\.parent\b(?!\.parent)",line)):raise ValueError((p,line))
    if p=="common/constant.py":
        old="os.path.join(current_directory, '..')"
        assert old in s
        s=s.replace(old,"os.path.join(current_directory, '..', '..')")
    s=rewrite_imports(s,p)
    if v.startswith(("tools/","tests/python/")):
        tree=ast.parse(s,filename=v)
        lines=s.splitlines(keepends=True);i=0
        if lines and lines[0].startswith("#!"):i=1
        for j in range(min(2,len(lines))):
            if re.search(r"coding[:=]\s*[-\w.]+",lines[j]):i=max(i,j+1)
        for j,node in enumerate(tree.body):
            if (j==0 and isinstance(node,ast.Expr) and isinstance(node.value,ast.Constant) and isinstance(node.value.value,str)) or (isinstance(node,ast.ImportFrom) and node.module=="__future__"):i=max(i,node.end_lineno)
            else:break
        depth=len(PurePosixPath(v).parts)-1
        block="\nimport sys as _repository_sys\nfrom pathlib import Path as _RepositoryPath\nif __package__ in (None, \"\"):\n    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents["+str(depth)+"]))\n"
        if n:block+="from tools.repository_paths import TOOL_PATHS\n"
        lines[i:i]=[block+"\n"];s="".join(lines)
    ast.parse(s,filename=v)
    return s
rewritten={}
for p,v in moves.items():
    if Path(p).suffix.lower() in {".pth",".mp4"}:continue
    data=(root/p).read_bytes()
    s=data.decode("utf-8-sig")
    t=transform(s,p,v)
    if t!=s:
        if b"\r\n" in data:t=t.replace("\r\n","\n").replace("\n","\r\n")
        rewritten[v]=(b"\xef\xbb\xbf" if data.startswith(b"\xef\xbb\xbf") else b"")+t.encode()
for p,v in moves.items():
    if p!=v:
        (root/v).parent.mkdir(parents=True,exist_ok=True)
        git("mv","--",p,v)
for p,data in rewritten.items():(root/p).write_bytes(data)
# The Windows native mutation gate is global across processes. Serialize only
# CTest jobs that exercise it; preserve contention inside process_gate.
cmake=root/"CMakeLists.txt"
cmake_text=cmake.read_text(encoding="utf-8")
anchor="    set_tests_properties(${test} PROPERTIES TIMEOUT 90)\n  endforeach()\n"
assert cmake_text.count(anchor)==1
cmake_text=cmake_text.replace(anchor,anchor+"""  if(WIN32)
    set_tests_properties(transaction batch transfer recovery_catalog process_gate
      PROPERTIES RESOURCE_LOCK media_native_mutation)
  endif()
""")
cmake.write_text(cmake_text,encoding="utf-8")
packages={"tools","tests","tests/python","legacy"}
packages.update(str(PurePosixPath(p).parent) for p in moves.values() if p.endswith(".py") and p.startswith(("tools/","legacy/","tests/python/")))
for p in packages:
    f=root/p/"__init__.py"
    if not f.exists():f.write_text('"""MediaIntelligence package."""\n')
(root/"tools/repository_paths.py").write_text('"""Canonical repository-relative tool entry points."""\nTOOL_PATHS = '+json.dumps(toolmap,indent=4,sort_keys=True)+"\n")
check=root/moves["tools/verify_repository_conventions.py"]
s=check.read_text()
marker='name=entry.decode("utf-8");path=root/name'
assert marker in s
check.write_text(s.replace(marker,marker+'\n        if len(Path(name).parts)>3:issues.append(f"{name}: directory depth exceeds two")'))
git("add","-A")
actual=set(git("ls-files","-z").decode().strip("\0").split("\0"))
assert set(moves.values())<=actual
assert not ({p for p,v in moves.items() if p!=v}&actual)
assert all(len(PurePosixPath(p).parts)<=3 for p in actual)
errors=[]
for p in sorted(actual):
    if Path(p).suffix.lower() in {".pth",".mp4"}:continue
    s=(root/p).read_text(encoding="utf-8-sig")
    for old,new in moves.items():
        if old!=new and (re.search(r"(?<![\w/])"+re.escape(old),s) or re.search(r"(?<![\w\\])"+re.escape(old.replace("/","\\")),s)):errors.append((p,old))
    if any(old in s for old in ["core/include","tests/fixtures/native-video","tests/fixtures/schema","media/testing/io_faults.hpp"]):errors.append((p,"old directory"))
    if p.endswith(".py"):
        tree=ast.parse(s,filename=p)
        for node in ast.walk(tree):
            imports=[node.module] if isinstance(node,ast.ImportFrom) and node.module and not node.level else [a.name for a in node.names] if isinstance(node,ast.Import) else []
            for m in imports:
                if m.startswith(("tools.","legacy.","tests.python.")):
                    q=root/m.replace(".","/")
                    if not (q.with_suffix(".py").is_file() or q.is_dir()):errors.append((p,node.lineno,m))
            if isinstance(node,ast.Call) and node.args:
                f=node.func
                name=f.attr if isinstance(f,ast.Attribute) else f.id if isinstance(f,ast.Name) else ""
                arg=node.args[0]
                mock_call=name=="patch" or (isinstance(f,ast.Attribute) and isinstance(f.value,ast.Name) and f.value.id=="patch" and name in {"multiple","dict"})
                if mock_call and isinstance(arg,ast.Constant) and isinstance(arg.value,str):
                    if resolve_mock(arg.value)!=arg.value:errors.append((p,node.lineno,"stale mock target",arg.value))
        if re.search(r"(['\"])tools\1\s*/",s):errors.append((p,"unresolved split tool path"))
if errors:raise RuntimeError("\n".join(map(str,errors)))
print("Layout and static references PASS:",len(actual),"tracked files;",sum(p!=v for p,v in moves.items()),"moves")
