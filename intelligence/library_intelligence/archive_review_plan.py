"""Create review-only archive proposals from a completed mixed-media database.

Apply requires the exact plan digest and explicitly selected request IDs.
No deletion, no automatic near-duplicate approval, and no automatic replay.
Each operation has an independently recorded native receipt and undo.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import json
from pathlib import Path
import secrets
import sqlite3
from intelligence.library_intelligence.scale_library_review import digest, require, run

def native(archive, args):
    return json.loads(run(archive,args))
def outside(root,p):
    return not p.is_relative_to(root) and not root.is_relative_to(p)
def make_plan(a):
    db_path=a.database.resolve(strict=True)
    workspace=a.workspace.resolve(strict=True)
    target=a.quarantine.resolve(strict=True)
    out=a.output.resolve()
    require(not out.exists(),"Proposal already exists")
    before=digest(db_path)
    with closing(sqlite3.connect(db_path.as_uri()+"?mode=ro",uri=True)) as db:
        require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete review database")
        root=Path(db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()[0]).resolve(strict=True)
        require(outside(root,workspace) and outside(root,target) and not out.is_relative_to(root),"Unsafe proposal location")
        rows=db.execute("""SELECT g.member,g.representative,f.path,k.path,f.sha,k.sha
            FROM grouped g JOIN file f ON g.member=f.id JOIN file k ON g.representative=k.id
            WHERE category=? AND member<>representative AND (? IS NULL OR representative=?)
            ORDER BY representative,member LIMIT 1001""",(a.category,a.group,a.group)).fetchall()
        require(0<len(rows)<=1000,"Select a nonempty group or at most 1000 operations")
        entries=[]
        mode="exact" if a.category=="exact" else "visual-review"
        for member,rep,source,keeper,sha,keep_sha in rows:
            src=(root/source).resolve(strict=True)
            keep=(root/keeper).resolve(strict=True)
            require(src.is_relative_to(root) and keep.is_relative_to(root) and digest(src)==sha and digest(keep)==keep_sha,
                    "Review evidence stale")
            rid=secrets.token_hex(16)
            preview=native(a.archive,["preview",workspace,src,keep,target,rid,mode])
            require(not preview["mutation_authorized"] and preview["source_sha256"]==sha and
                    preview["keeper_sha256"]==keep_sha and (mode!="exact" or preview["exact"]),"Invalid native archive preview")
            entries.append({"member":member,"representative":rep,"source":str(src),"keeper":str(keep),
                            "id":rid,"mode":mode,"approval_sha256":preview["approval_sha256"],
                            "source_sha256":sha,"keeper_sha256":keep_sha})
    require(digest(db_path)==before,"Review database changed")
    plan={"schema":1,"review_only":True,"mutation_authorized":False,"category":a.category,
          "root":str(root),"workspace":str(workspace),"quarantine":str(target),
          "review_sha256":before,"entries":entries}
    with out.open("x",encoding="utf-8") as stream:
        json.dump(plan,stream,indent=2,ensure_ascii=False)
    print(json.dumps({"proposals":len(entries),"plan_sha256":digest(out),"mutation_authorized":False}))
def apply_plan(a):
    plan_path=a.plan.resolve(strict=True)
    import hashlib
    with plan_path.open("rb") as stream:
        raw=stream.read(8*1024*1024+1)
    require(len(raw)<=8*1024*1024 and hashlib.sha256(raw).hexdigest()==a.approve_plan_sha256,
            "Proposal digest mismatch")
    plan=json.loads(raw)
    require(plan["schema"]==1 and plan["review_only"] and not plan["mutation_authorized"] and
            plan["category"] in ("exact","near"),"Invalid proposal")
    require(plan["category"]!="near" or a.allow_visual_review,"Visual archive requires separate explicit acknowledgement")
    root=Path(plan["root"]).resolve(strict=True)
    workspace=Path(plan["workspace"]).resolve(strict=True)
    target=Path(plan["quarantine"]).resolve(strict=True)
    progress=a.progress.resolve()
    require(not progress.exists() and not progress.is_relative_to(root) and outside(root,target) and outside(root,workspace),
            "Unsafe progress location")
    require(0<len(plan["entries"])<=1000,"Proposal capacity")
    entries={e["id"]:e for e in plan["entries"]}
    chosen=set(a.approve_id)
    require(len(entries)==len(plan["entries"]) and len(chosen)==len(a.approve_id) and chosen and chosen<=entries.keys(),
            "Approve explicit distinct request IDs")
    # No file selected for archival can also be a selected keeper.
    selected=[e for e in plan["entries"] if e["id"] in chosen]
    sources={e["source"] for e in selected}
    require(len(sources)==len(selected) and not sources.intersection(e["keeper"] for e in selected),"Conflicting selections")
    count,tip=a.anchor_count,a.anchor_tip
    mode="exact" if plan["category"]=="exact" else "visual-review"
    with progress.open("x",encoding="utf-8") as stream:
        def emit(row):
            stream.write(json.dumps(row,ensure_ascii=False)+"\n")
            stream.flush()
            # Each completed native receipt can be independently inspected.
            import os
            os.fsync(stream.fileno())
        emit({"kind":"header","plan_sha256":a.approve_plan_sha256,"anchor_count":count,"anchor_tip":tip})
        for e in selected:
            src=Path(e["source"]).resolve(strict=True)
            keep=Path(e["keeper"]).resolve(strict=True)
            require(src.is_relative_to(root) and keep.is_relative_to(root) and e["mode"]==mode and
                    digest(src)==e["source_sha256"] and digest(keep)==e["keeper_sha256"],"Selected evidence stale")
            emit({"kind":"intent","id":e["id"],"anchor_count":count,"anchor_tip":tip})
            result=native(a.archive,["apply",workspace,src,keep,target,e["id"],mode,e["approval_sha256"],count,tip])
            require(result["enrolled"] and result["anchor_count"]==count+1,"Operation enrollment ambiguous; reconcile before retry")
            count,tip=result["anchor_count"],result["anchor_tip"]
            emit({"kind":"completed","id":e["id"],"anchor_count":count,"anchor_tip":tip})
        emit({"kind":"footer","complete":True,"anchor_count":count,"anchor_tip":tip})
    print(json.dumps({"complete":True,"operations":len(selected),"anchor_count":count,"anchor_tip":tip}))
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--archive",type=Path,required=True)
    sub=p.add_subparsers(dest="command",required=True)
    preview=sub.add_parser("preview")
    for name in ("database","workspace","quarantine","output"):
        preview.add_argument("--"+name,type=Path,required=True)
    preview.add_argument("--category",choices=("exact","near"),default="exact")
    preview.add_argument("--group",type=int)
    apply=sub.add_parser("apply")
    apply.add_argument("--plan",type=Path,required=True)
    apply.add_argument("--approve-plan-sha256",required=True)
    apply.add_argument("--approve-id",action="append",required=True)
    apply.add_argument("--anchor-count",type=int,required=True)
    apply.add_argument("--anchor-tip",required=True)
    apply.add_argument("--progress",type=Path,required=True)
    apply.add_argument("--allow-visual-review",action="store_true")
    a=p.parse_args()
    a.archive=a.archive.resolve(strict=True)
    (make_plan if a.command=="preview" else apply_plan)(a)
if __name__=="__main__":
    main()
