"""Two-stage cross-volume archival. No permanent deletion or implicit retry.

Run plan -> copy -> relocate-preview -> relocate. Each mutation requires
an explicit digest and the latest independently retained native anchor.
The original is moved to a source-volume private quarantine only after
the destination copy has been independently verified. Undo uses the
native archive controller and leaves the verified destination copy intact.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess

def require(ok,message):
    if not ok:
        raise ValueError(message)
def native(exe,args):
    p=subprocess.run([str(exe),*map(str,args)],capture_output=True,timeout=600)
    require(p.returncode==0,p.stderr.decode("utf-8",errors="replace"))
    return json.loads(p.stdout)
def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()
def write_new(path,obj):
    with path.open("x",encoding="utf-8") as f:
        json.dump(obj,f,indent=2,ensure_ascii=False,allow_nan=False)
        f.flush()
        os.fsync(f.fileno())
def load_plan(path,expected):
    with path.open("rb") as f:
        data=f.read(1024*1024+1)
    require(len(data)<=1024*1024 and hashlib.sha256(data).hexdigest()==expected,"Plan digest mismatch")
    plan=json.loads(data)
    require(plan["schema"]==1 and plan["mutation_authorized"] is False,"Invalid plan")
    return plan
def anchored(a):
    require(a.anchor_count>=0 and len(a.anchor_tip)==64 and
            not set(a.anchor_tip)-set("0123456789abcdef"),"Invalid independent anchor")
    return [a.anchor_count,a.anchor_tip]
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--archive",type=Path,required=True)
    sub=p.add_subparsers(dest="command",required=True)
    plan=sub.add_parser("plan")
    for name in ("workspace","source","destination","quarantine","output"):
        plan.add_argument("--"+name,type=Path,required=True)
    for command in ("copy","relocate-preview","relocate","status"):
        s=sub.add_parser(command)
        s.add_argument("--plan",type=Path,required=True)
        s.add_argument("--plan-sha256",required=True)
        if command!="relocate-preview":
            s.add_argument("--anchor-count",type=int,required=True)
            s.add_argument("--anchor-tip",required=True)
        if command in ("copy","relocate"):
            s.add_argument("--receipt",type=Path,required=True)
        if command=="relocate":
            s.add_argument("--approval-sha256",required=True)
    a=p.parse_args()
    a.archive=a.archive.resolve(strict=True)
    if a.command=="plan":
        src=a.source.resolve(strict=True)
        dest=a.destination.resolve()
        quarantine=a.quarantine.resolve(strict=True)
        ws=a.workspace.resolve(strict=True)
        require(not dest.exists() and dest.parent.is_dir() and src.is_file() and
                src.stat().st_dev!=dest.parent.stat().st_dev and src.stat().st_dev==quarantine.stat().st_dev,
                "Require a different destination volume and source-volume quarantine")
        require(not src.is_relative_to(quarantine) and not src.is_relative_to(ws) and
                not dest.is_relative_to(ws) and not ws.is_relative_to(quarantine) and not quarantine.is_relative_to(ws),
                "Overlapping source or target")
        copy_id,move_id=secrets.token_hex(16),secrets.token_hex(16)
        pre=native(a.archive,["copy-preview",ws,src,dest,copy_id])
        require(pre["source_sha256"]==sha(src) and pre["mutation_authorized"] is False,"Invalid copy preview")
        data={"schema":1,"mutation_authorized":False,"workspace":str(ws),"source":str(src),"destination":str(dest),
              "quarantine":str(quarantine),"copy_id":copy_id,"move_id":move_id,"source_sha256":pre["source_sha256"],
              "copy_approval":pre["approval_sha256"]}
        write_new(a.output,data)
        print(json.dumps({"plan_sha256":sha(a.output),"copy_id":copy_id,"move_id":move_id}))
        return
    data=load_plan(a.plan,a.plan_sha256)
    src=Path(data["source"]);dest=Path(data["destination"]);ws=Path(data["workspace"]);quarantine=Path(data["quarantine"])
    if a.command=="status":
        anchor=anchored(a)
        archived=quarantine/(data["move_id"]+src.suffix)
        def state(path):
            if not path.exists():
                return "absent"
            if not path.is_file() or path.is_symlink():
                return "unexpected"
            return "matching" if sha(path)==data["source_sha256"] else "changed"
        status={"source":state(src),"destination":state(dest),"quarantine":state(archived),
                "copy":native(a.archive,["operation-status",ws,data["copy_id"],*anchor]),
                "relocate":native(a.archive,["operation-status",ws,data["move_id"],*anchor]),
                "mutation_authorized":False}
        print(json.dumps(status))
        return
    require(src.is_file() and sha(src)==data["source_sha256"],"Original content changed or already relocated")
    if a.command=="copy":
        require(not a.receipt.exists() and not dest.exists(),"Copy evidence or destination already exists; reconcile")
        anchor=anchored(a)
        # Native receipts are authoritative. Save intent before execution.
        write_new(a.receipt,{"status":"intent","id":data["copy_id"],"anchor":anchor})
        result=native(a.archive,["copy-apply",ws,src,dest,data["copy_id"],data["copy_approval"],*anchor])
        require(result["enrolled"] and result["anchor_count"]==anchor[0]+1,"Copy enrollment ambiguous")
        require(native(a.archive,["copy-status",ws,data["copy_id"]])["matching_copy"] and sha(dest)==sha(src),"Copy verification failed")
        write_new(a.receipt.with_suffix(a.receipt.suffix+".completed"),result)
        print(json.dumps(result))
        return
    require(dest.is_file() and sha(dest)==data["source_sha256"] and
            native(a.archive,["copy-status",ws,data["copy_id"]])["matching_copy"],"No verified recorded destination copy")
    common=[ws,src,dest,quarantine,data["move_id"],"exact"]
    pre=native(a.archive,["preview",*common])
    require(pre["exact"] and pre["source_sha256"]==data["source_sha256"] and
            pre["keeper_sha256"]==data["source_sha256"],"Invalid relocation preview")
    if a.command=="relocate-preview":
        print(json.dumps(pre))
        return
    anchor=anchored(a)
    require(not a.receipt.exists() and pre["approval_sha256"]==a.approval_sha256,"Relocation approval changed")
    write_new(a.receipt,{"status":"intent","id":data["move_id"],"anchor":anchor})
    result=native(a.archive,["apply",*common,a.approval_sha256,*anchor])
    require(result["enrolled"] and result["anchor_count"]==anchor[0]+1 and not src.exists() and
            sha(dest)==data["source_sha256"],"Relocation state ambiguous; reconcile native receipt")
    write_new(a.receipt.with_suffix(a.receipt.suffix+".completed"),result)
    print(json.dumps(result))
if __name__=="__main__":
    main()
