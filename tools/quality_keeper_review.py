"""Read-only, content-bound keeper recommendations; no perceptual MOS claim.

Only directly verified duplicate groups are considered. Higher resolution
alone is not proof of better quality (upscaling is possible). Recommendations
are withheld unless one member dominates under explicit conservative rules.
"""
import argparse
from contextlib import closing
import json
import math
from pathlib import Path
import sqlite3
import subprocess
from scale_library_review import digest, require, FULL

def assess(report, media):
    require(report["review_only"] is True,"Invalid quality report")
    w,h=report["width"],report["height"]
    require(type(w) is int and type(h) is int and 0<w<=8192 and 0<h<=8192,"Invalid geometry")
    q=report["quality"] if media=="image" else report
    values={k:q[k] for k in ("clipped_fraction","laplacian_energy","edge_energy","flat_noise_proxy","block_excess_normalized")}
    require(all(math.isfinite(v) and v>=0 for v in values.values()),"Invalid quality measurements")
    require(values["clipped_fraction"]<=1 and values["block_excess_normalized"]<=1,"Invalid normalized metric")
    if media=="video":
        require(report["quality_scope"]=="sampled_full_visible_frames" and report["sample_count"]>0,"Invalid video scope")
    return dict(width=w,height=h,**values)

def dominates(a,b):
    # Only comparable geometry. No ranking based on noise, block phase,
    # brightness, or sharpness alone. Real upscaling can still fool this
    # heuristic, therefore the output is recommendation-only.
    if abs(a["width"]*b["height"]/(a["height"]*b["width"])-1)>.02:
        return False
    if a["width"]<b["width"] or a["height"]<b["height"]:
        return False
    if a["clipped_fraction"]>b["clipped_fraction"]+.005:
        return False
    if a["flat_noise_proxy"]>b["flat_noise_proxy"]+.005:
        return False
    if a["block_excess_normalized"]>b["block_excess_normalized"]+.05:
        return False
    if a["edge_energy"]<.95*b["edge_energy"]:
        return False
    # No preference when all measured benefits are marginal.
    return (a["width"]*a["height"]>=1.25*b["width"]*b["height"] or
            a["clipped_fraction"]+.02<b["clipped_fraction"])

def choose(rows):
    winners=[x for x in rows if all(x is y or dominates(x["quality"],y["quality"]) for y in rows)]
    return winners[0]["id"] if len(rows)>1 and len(winners)==1 else None

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("database","workspace","cli","image-worker","video-worker","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--max-files",type=int,default=1000)
    a=p.parse_args()
    require(1<=a.max_files<=10000,"Invalid quality work budget")
    dbpath=a.database.resolve(strict=True)
    ws=a.workspace.resolve(strict=True)
    out=a.output.resolve()
    require(not out.exists(),"Evidence exists")
    before=digest(dbpath)
    workers={m:(x.resolve(strict=True),digest(x)) for m,x in
             (("image",a.image_worker),("video",a.video_worker))}
    with closing(sqlite3.connect(dbpath.as_uri()+"?mode=ro",uri=True)) as db:
        require(db.execute("SELECT value FROM metadata WHERE key='status'").fetchone()==("complete",),"Incomplete review")
        root=Path(db.execute("SELECT value FROM metadata WHERE key='library'").fetchone()[0]).resolve(strict=True)
        require(not out.is_relative_to(root) and not ws.is_relative_to(root) and not root.is_relative_to(ws),"Unsafe output")
        groups=db.execute("SELECT representative FROM grouped WHERE category='near' GROUP BY representative ORDER BY representative").fetchall()
        total=db.execute("SELECT count(*) FROM grouped WHERE category='near'").fetchone()[0]
        require(total<=a.max_files,"Quality work budget exceeded")
        results=[]
        for (rep,) in groups:
            members=db.execute("""SELECT f.id,f.path,f.media,f.sha FROM grouped g JOIN file f ON f.id=g.member
                WHERE g.category='near' AND g.representative=? ORDER BY f.id""",(rep,)).fetchall()
            require(len(members)>=2 and len({x[2] for x in members})==1,"Invalid duplicate group")
            for i,x in enumerate(members):
                for y in members[i+1:]:
                    edge=db.execute("SELECT kind FROM edge WHERE a=? AND b=?",(x[0],y[0])).fetchone()
                    require(edge and edge[0] in FULL,"No direct full-copy evidence")
            rows=[]
            for ident,rel,media,sha in members:
                source=(root/rel).resolve(strict=True)
                require(source.is_relative_to(root) and digest(source)==sha,"Stale media evidence")
                worker,worker_sha=workers[media]
                proc=subprocess.run([str(a.cli),media+"-quality-appcontainer",str(ws),str(worker),
                    str(worker.stat().st_size),worker_sha,str(source)],capture_output=True,timeout=600)
                require(proc.returncode==0,proc.stderr.decode("utf-8",errors="replace")[-4000:])
                q=assess(json.loads(proc.stdout),media)
                require(digest(source)==sha,"Media changed during quality measurement")
                rows.append({"id":ident,"path":rel,"sha256":sha,"quality":q})
            results.append({"representative":rep,"suggested_keeper":choose(rows),"members":rows})
        for group in results:
            for row in group["members"]:
                require(digest(root/row["path"])==row["sha256"],"Media changed before publication")
    require(digest(dbpath)==before and all(digest(w)==s for w,s in workers.values()),"Evidence or worker changed")
    result={"complete":True,"review_only":True,"mutation_authorized":False,
            "calibrated_perceptual_score":False,"review_sha256":before,"groups":results}
    with out.open("x",encoding="utf-8") as stream:
        json.dump(result,stream,indent=2,allow_nan=False)
    print(json.dumps({"complete":True,"groups":len(results),"recommended":sum(x["suggested_keeper"] is not None for x in results)}))
if __name__=="__main__":
    main()
