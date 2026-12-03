"""Check tracked text and Python syntax without changing repository files."""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import ast
from pathlib import Path
import subprocess
import sys
import unicodedata

def han(character):
    name=unicodedata.name(character,"")
    return name.startswith(("CJK UNIFIED IDEOGRAPH","CJK COMPATIBILITY IDEOGRAPH"))

def main():
    root=Path(__file__).resolve().parents[2]
    entries=subprocess.check_output(["git","-C",str(root),"ls-files","-z"]).split(b"\0")
    # These are explicitly tracked binary assets, not documentation or code.
    binaries={".pth",".mp4"}
    scanned=0;python_files=0;issues=[]
    from collections import Counter
    paths=[Path(entry.decode("utf-8")) for entry in entries if entry]
    top={p.parts[0] for p in paths if len(p.parts)>1}
    expected={".github","applications","compatibility","compute","datasets","docs","infrastructure","intelligence","interfaces","models","tests","validation"}
    if top!=expected:issues.append(f"Unexpected top-level directories: {sorted(top^expected)}")
    for directory,count in Counter(str(p.parent) for p in paths).items():
        if count>20:issues.append(f"{directory}: {count} files exceeds directory capacity")

    for entry in entries:
        if not entry:continue
        name=entry.decode("utf-8");path=root/name
        parts=Path(name).parts
        desktop=parts[:2]==("applications","desktop")
        maximum_depth=3 if desktop else 2
        if len(parts)-1>maximum_depth:
            issues.append(f"{name}: directory depth exceeds {maximum_depth}")
        if any(han(c) for c in name):issues.append(f"{name}: nonstandard path name")
        if path.suffix.lower() in binaries:continue
        try:
            data=path.read_text(encoding="utf-8-sig")
        except (OSError,UnicodeError) as exc:
            issues.append(f"{name}: unreadable tracked text: {exc}");continue
        scanned+=1
        for number,line in enumerate(data.splitlines(),1):
            if any(han(c) for c in line):
                issues.append(f"{name}:{number}: nonstandard text")
        if path.suffix==".py":
            python_files+=1
            try:ast.parse(data,filename=name)
            except SyntaxError as exc:issues.append(f"{name}:{exc.lineno}: {exc.msg}")
    print(f"Checked {scanned} tracked text files and {python_files} Python syntax trees.")
    for issue in issues:print(issue)
    print(f"Repository conventions: {'FAIL' if issues else 'PASS'} ({len(issues)} issues)")
    return int(bool(issues))
if __name__=="__main__":sys.exit(main())
