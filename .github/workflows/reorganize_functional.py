"""Apply functional directory names without changing algorithms or file inventory."""
import ast
from collections import Counter
import hashlib
import json
from pathlib import Path, PurePosixPath
import posixpath
import re
import subprocess

root=Path.cwd()
BASE="70669d55cc673bab2bed700cdd2c6997d882bf6c"
def git(*args):
    return subprocess.check_output(["git",*args],cwd=root)
assert git("rev-parse","HEAD").decode().strip()==BASE,"Unexpected naming baseline"
assert not git("status","--porcelain","--untracked-files=normal").strip(),"Migration requires a clean checkout"
files=git("ls-files","-z").decode().strip("\0").split("\0")
domains={"image":"image_processing","video":"video_processing","audio":"audio_processing","quality":"perceptual_quality","index":"similarity_search","storage":"storage_engine","transaction":"file_transactions","security":"system_security","runtime":"execution_runtime","inference":"model_inference"}
top={"engine":"compute","include":"interfaces","analysis":"intelligence","qualification":"validation","fixtures":"datasets","tooling":"infrastructure"}
categories={
    "engine":domains,
    "include":domains,
    "tests":{**domains,"forensics":"image_forensics","tooling":"infrastructure","integration":"integration","performance":"performance","support":"support"},
    "analysis":{"image":"image_forensics","audio":"audio_intelligence","quality":"perceptual_quality","library":"library_intelligence"},
    "qualification":{"image":"image_precision","video":"video_precision","audio":"audio_precision","quality":"quality_calibration","inference":"model_inference","library":"library_integrity","system":"system_reliability","performance":"performance","release":"release_readiness"},
    "fixtures":{"corpora":"reference_corpora","native-video":"video_fixtures","schema":"database_schemas"},
    "applications":{"cli":"command_line","gui":"desktop","worker":"media_workers"},
    "tooling":{"system":"system_services","dependencies":"dependencies"},
    "compatibility":{"common":"configuration","feature":"feature_extraction","service":"media_services","util":"utilities"},
    "docs":{"architecture":"system_architecture","algorithms":"algorithm_design","security":"security_contracts","qualification":"verification"},
}
def dest(p):
    parts=list(PurePosixPath(p).parts)
    if len(parts)==1:return p
    old=parts[0]
    parts[0]=top.get(old,old)
    if len(parts)==3 and old in categories:
        parts[1]=categories[old][parts[1]]
    return "/".join(parts)
moves={p:dest(p) for p in files}
assert len(files)==402 and len(set(v.casefold() for v in moves.values()))==len(files)
assert all(len(PurePosixPath(v).parts)<=3 for v in moves.values())
expected_top={".github","applications","compute","interfaces","intelligence","validation","tests","datasets","models","compatibility","infrastructure","docs"}
assert {v.split("/")[0] for v in moves.values() if "/" in v}==expected_top
counts=Counter(str(PurePosixPath(v).parent) for v in moves.values())
assert max(counts.values())<=20
pairs={p:v for p,v in moves.items() if p!=v}
dirpairs={}
for parent,children in categories.items():
    for old,new in children.items():
        a=parent+"/"+old;b=top.get(parent,parent)+"/"+new
        if a!=b:dirpairs[a]=b
pairs.update(dirpairs)
for p,v in moves.items():
    if p.startswith("include/"):
        old=p.removeprefix("include/");new=v.removeprefix("interfaces/")
        if old!=new:pairs[old]=new
    if p.endswith(".py") and p!=v:
        a=p[:-3].replace("/",".");b=v[:-3].replace("/",".")
        if not a.endswith(".__init__"):pairs[a]=b
        elif "." in a.removesuffix(".__init__"):pairs[a.removesuffix(".__init__")]=b.removesuffix(".__init__")
# Dotted package references and path prefixes; never change generic words in prose.
for a,b in dirpairs.items():
    if a.split("/")[0] in {"analysis","qualification","tooling","compatibility","tests"}:
        pairs[a.replace("/",".")]=b.replace("/",".")
for a,b in top.items():
    pairs[a+"/"]=b+"/"
    if a in {"analysis","qualification","tooling"}:pairs[a+"."]=b+"."
pairs.update({a.replace("/","\\"):b.replace("/","\\") for a,b in list(pairs.items()) if "/" in a})
pattern=re.compile(r"(?<![\w.])(?:"+ "|".join(re.escape(k) for k in sorted(pairs,key=len,reverse=True))+r")")
def text_replace(s):
    return pattern.sub(lambda m:pairs[m.group()],s)
def markdown_links(s,p,v):
    protected={}
    def repl(m):
        link=m.group(2)
        if not link or link.startswith(("#","/")) or re.match(r"^[a-zA-Z][a-zA-Z0-9+.-]*:",link):return m.group()
        path,sep,fragment=link.partition("#")
        target=posixpath.normpath(posixpath.join(posixpath.dirname(p),path))
        if target not in moves:return m.group()
        new=posixpath.relpath(moves[target],posixpath.dirname(v) or ".")
        key=f"@@REPOSITORY_LINK_{len(protected)}@@"
        protected[key]=m.group(1)+new+sep+fragment+m.group(3)
        return key
    return re.sub(r"(\]\()([^\s()]+)(\))",repl,s),protected
def transform(s,p,v):
    protected={}
    if p.endswith(".md"):s,protected=markdown_links(s,p,v)
    s=text_replace(s)
    for key,value in protected.items():s=s.replace(key,value)
    if p=="CMakeLists.txt":
        s,n=re.subn(r"(?m)(target_include_directories\([^\n]*?\s)(include)(?=\s*\))",r"\1interfaces",s)
        assert n==6,("native include roots",n)
    # Path components stored separately in expressions.
    if p.endswith(".py"):
        for old,new in dirpairs.items():
            a,b=old.split("/");c,d=new.split("/")
            s=re.sub(r"(['\"])"+re.escape(a)+r"\1(\s*/\s*)(['\"])"+re.escape(b)+r"\3",lambda m:m.group(1)+c+m.group(1)+m.group(2)+m.group(3)+d+m.group(3),s)
        # Bare package names occur in import statements and AST import targets.
        s=re.sub(r"(?m)(\bfrom\s+)(analysis|qualification|tooling)(?=\s+import\b)",lambda m:m.group(1)+top[m.group(2)],s)
        ast.parse(s,filename=v)
    if p=="qualification/system/verify_repository_conventions.py":
        old='expected={".github","applications","engine","include","tests","analysis","qualification","docs","compatibility","models","fixtures","tooling"}'
        assert s.count(old)==1
        s=s.replace(old,"expected="+repr(expected_top),1)
        # Deterministic source ordering rather than set iteration.
        s=re.sub(r"(?m)^    expected=.*$", "    expected={"+",".join(json.dumps(x) for x in sorted(expected_top))+"}",s)
    return s
rewritten={}
original={}
for p,v in moves.items():
    data=(root/p).read_bytes()
    original[p]=hashlib.sha256(data).hexdigest()
    if PurePosixPath(p).suffix.lower() in {".pth",".mp4"}:continue
    s=data.decode("utf-8-sig")
    t=transform(s,p,v)
    if t!=s:
        if b"\r\n" in data:t=t.replace("\r\n","\n").replace("\n","\r\n")
        rewritten[v]=(b"\xef\xbb\xbf" if data.startswith(b"\xef\xbb\xbf") else b"")+t.encode("utf-8")
for p,v in moves.items():
    if p!=v:
        (root/v).parent.mkdir(parents=True,exist_ok=True)
        git("mv","--",p,v)
for p,b in rewritten.items():(root/p).write_bytes(b)
git("add","-A")
actual=set(git("ls-files","-z").decode().strip("\0").split("\0"))
assert actual==set(moves.values()),"File inventory differs"
assert {p.split("/")[0] for p in actual if "/" in p}==expected_top
errors=[]
for p in sorted(actual):
    if PurePosixPath(p).suffix.lower() in {".pth",".mp4"}:continue
    s=(root/p).read_text(encoding="utf-8-sig")
    for a,b in dirpairs.items():
        if a in b:continue
        if re.search(r"(?<![\w/\\.-])"+re.escape(a)+r"(?=$|[/\\\s\"')])",s):errors.append((p,"stale path",a))
    if p.endswith(".py"):
        tree=ast.parse(s,filename=p)
        for node in ast.walk(tree):
            imports=[node.module] if isinstance(node,ast.ImportFrom) and node.module and not node.level else [a.name for a in node.names] if isinstance(node,ast.Import) else []
            for name in imports:
                if name.split(".")[0] in {"analysis","qualification","tooling"}:errors.append((p,node.lineno,"old package",name))
                if name.split(".")[0] in expected_top:
                    q=root/name.replace(".","/")
                    if not (q.with_suffix(".py").is_file() or q.is_dir()):errors.append((p,node.lineno,"missing import",name))
            if isinstance(node,ast.Call) and node.args:
                f=node.func
                name=f.attr if isinstance(f,ast.Attribute) else f.id if isinstance(f,ast.Name) else ""
                arg=node.args[0]
                if name in {"patch","multiple","dict","import_module","__import__"} and isinstance(arg,ast.Constant) and isinstance(arg.value,str):
                    if arg.value.startswith(("analysis.","qualification.","tooling.")):errors.append((p,node.lineno,"old dynamic target",arg.value))
    if p.endswith((".cpp",".hpp")):
        for m in re.finditer(r'^\s*#\s*include\s*"([^"]+)"',s,re.M):
            h=m.group(1)
            if not ((root/p).parent/h).is_file() and not (root/"interfaces"/h).is_file():errors.append((p,"missing local include",h))
if errors:raise RuntimeError("\n".join(map(str,errors)))
for p,v in moves.items():
    if v not in rewritten:
        assert hashlib.sha256((root/v).read_bytes()).hexdigest()==original[p],p
print(json.dumps({"baseline":BASE,"original_files":len(files),"tracked_files":len(actual),"moved":sum(p!=v for p,v in moves.items()),"rewritten":len(rewritten),"root_directories":sorted(expected_top),"max_depth":2,"directory_counts":dict(sorted(counts.items()))},indent=2))
print("Functional naming and complete file mapping PASS")
