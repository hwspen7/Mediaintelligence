"""Disk-backed tiled native review reference path.

No source copies, links or modifications. All block pairs are scheduled;
the native candidate filters remain active. This is quadratic in block count
and is an accuracy/reference path, not a million-media throughput claim.
"""
import argparse
import hashlib
import itertools
import json
import math
from pathlib import Path
import sqlite3
import subprocess
import tempfile

FULL = {"image_full_candidate", "video_full_candidate"}
IMAGE_COPY = FULL | {"image_photometric_candidate", "image_registered_region_candidate",
                     "image_local_geometry_candidate", "image_projective_candidate", "image_region_candidate"}
VIDEO_COPY = FULL | {"video_segment_candidate"}
def require(ok, message):
    if not ok:
        raise ValueError(message)
def digest(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()
def identity(p):
    return [p, p.stat().st_size, digest(p)]
def run(exe, args, timeout=1800):
    result = subprocess.run([str(exe), *map(str,args)], capture_output=True, timeout=timeout)
    require(result.returncode == 0, result.stderr.decode("utf-8",errors="replace")[-4000:])
    return result.stdout.decode("utf-8")
def inventory(cli, root, log):
    with log.open("ab") as error, subprocess.Popen([str(cli),"inventory-jsonl",str(root)],
            stdout=subprocess.PIPE,stderr=error) as proc:
        count=0
        footer=False
        try:
            for raw in proc.stdout:
                require(not footer and len(raw)<=262144,"Invalid native inventory framing")
                row=json.loads(raw)
                if row["kind"]=="footer":
                    require(row["complete"] and row["files"]==count,"Incomplete native inventory")
                    footer=True
                else:
                    require(row["kind"]=="file" and row["media"] in ("image","video"),"Invalid native inventory")
                    count+=1
                    yield row
            require(proc.wait()==0 and footer,"Native inventory failed")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()

def build_catalog(db, rows):
    db.executescript("""
        CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT UNIQUE NOT NULL,media TEXT NOT NULL,sha TEXT NOT NULL,identity TEXT NOT NULL);
        CREATE TABLE edge(a INTEGER NOT NULL,b INTEGER NOT NULL,kind TEXT NOT NULL,score REAL NOT NULL,evidence TEXT NOT NULL,
            PRIMARY KEY(a,b),CHECK(a<b));
        CREATE TABLE tile(i INTEGER,j INTEGER,PRIMARY KEY(i,j));
        CREATE TABLE grouped(category TEXT NOT NULL,member INTEGER NOT NULL,representative INTEGER NOT NULL,PRIMARY KEY(category,member));
        CREATE INDEX grouped_rep ON grouped(category,representative);
        CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL);
    """)
    for row in rows:
        db.execute("INSERT INTO file(path,media,sha,identity) VALUES(?,?,?,?)",
                   (row["path"],row["media"],row["sha256"],row["identity"]))
    db.commit()

def groups(db, category, types):
    # Bounded disjoint clique merge. The complete direct cross-product
    # is required. Overlapping cliques never become connected components.
    marks=",".join("?" for _ in types)
    query=f"SELECT a,b FROM edge WHERE kind IN ({marks}) ORDER BY score DESC,a,b"
    for a,b in db.execute(query,tuple(types)):
        def members(i):
            r=db.execute("SELECT representative FROM grouped WHERE category=? AND member=?",(category,i)).fetchone()
            if not r:
                return [i]
            return [x[0] for x in db.execute("SELECT member FROM grouped WHERE category=? AND representative=? ORDER BY member",
                                             (category,r[0]))]
        left,right=members(a),members(b)
        if left==right or len(left)+len(right)>256:
            continue
        if any(x in right for x in left):
            raise ValueError("Overlapping groups")
        if any(db.execute(f"SELECT 1 FROM edge WHERE a=? AND b=? AND kind IN ({marks})",
                (min(x,y),max(x,y),*types)).fetchone() is None for x in left for y in right):
            continue
        representative=min(left+right)
        db.executemany("INSERT OR REPLACE INTO grouped VALUES(?,?,?)",
                       ((category,x,representative) for x in left+right))
    return db.execute("SELECT count(DISTINCT representative) FROM grouped WHERE category=?",(category,)).fetchone()[0]

def ingest(db, report, expected, root, tile_i, tile_j, block):
    require(report["complete"] and report["subset_only"] and report["review_only"] and
            not report["mutation_authorized"],"Native subset is incomplete or unsafe")
    paths=[Path(x["path"]).resolve().relative_to(root).as_posix() for x in report["files"]]
    require(len(paths)==len(expected) and set(paths)==set(expected),"Native subset membership mismatch")
    ids=[expected[p][0] for p in paths]
    # Process each pair in exactly one tile, even though within-block
    # comparisons also occur in the native cross-block invocation.
    def key(a,b):
        require(type(a) is int and type(b) is int and 0<=a<len(ids) and 0<=b<len(ids) and a!=b,
                "Invalid native pair")
        x,y=sorted((ids[a],ids[b]))
        return (x,y) if ((x-1)//block,(y-1)//block)==(tile_i,tile_j) else None
    def edge(a,b,kind,score,evidence):
        k=key(a,b)
        if k:
            require(math.isfinite(score) and 0<=score<=1,"Invalid pair score")
            db.execute("INSERT INTO edge VALUES(?,?,?,?,?)",(*k,kind,score,json.dumps(evidence,allow_nan=False)))
    for g in report["exact_groups"]:
        for a,b in itertools.combinations(g,2):
            edge(a,b,"exact",1,{"kind":"exact"})
    for p in report["pairs"]:
        evidence=dict(p,catalog_left=ids[p["left"]],catalog_right=ids[p["right"]])
        edge(p["left"],p["right"],p["kind"],p["visual"],evidence)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","review","image-worker","video-worker","workspace","library","model","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--model-sha256",required=True)
    p.add_argument("--dimensions",type=int,default=576)
    p.add_argument("--secondary",type=Path)
    p.add_argument("--secondary-sha256")
    p.add_argument("--secondary-dimensions",type=int)
    p.add_argument("--block",type=int,default=8,choices=range(1,17))
    p.add_argument("--max-tiles",type=int,default=100000)
    a=p.parse_args()
    for name in ("cli","review","image_worker","video_worker","workspace","library","model"):
        setattr(a,name,getattr(a,name).resolve(strict=True))
    a.output=a.output.resolve()
    require(not a.output.exists() and not a.output.is_relative_to(a.library) and not a.workspace.is_relative_to(a.library)
            and not a.library.is_relative_to(a.workspace),"Output/workspace must be new and outside library")
    require(digest(a.model)==a.model_sha256,"Primary model identity mismatch")
    require(1<=a.max_tiles<=1000000,"Invalid tile budget")
    common=[a.workspace,a.library,*identity(a.model),a.dimensions,1,*identity(a.image_worker),*identity(a.video_worker)]
    if any((a.secondary,a.secondary_sha256,a.secondary_dimensions)):
        require(all((a.secondary,a.secondary_sha256,a.secondary_dimensions)) and digest(a.secondary)==a.secondary_sha256,
                "Secondary model identity mismatch")
        common.extend([*identity(a.secondary),a.secondary_dimensions])
    # Reserve exclusively; never connect to an existing arbitrary DB.
    with a.output.open("xb"):
        pass
    with sqlite3.connect(a.output) as db:
        db.execute("PRAGMA temp_store=FILE")
        db.execute("PRAGMA journal_mode=DELETE")
        db.execute("PRAGMA synchronous=FULL")
        log=a.output.with_suffix(".inventory.log")
        build_catalog(db,inventory(a.cli,a.library,log))
        n=db.execute("SELECT count(*) FROM file").fetchone()[0]
        blocks=(n+a.block-1)//a.block
        total=blocks*(blocks+1)//2
        require(total<=a.max_tiles,"Tile budget exceeded; no complete report published")
        db.execute("INSERT INTO metadata VALUES('status','incomplete')")
        db.execute("INSERT INTO metadata VALUES('library',?)",(str(a.library),))
        db.execute("INSERT INTO metadata VALUES('primary_model_sha256',?)",(a.model_sha256,))
        db.commit()
        with tempfile.TemporaryDirectory(prefix="tile-review-",dir=a.workspace/"temporary") as temp:
            manifest=Path(temp)/"subset.txt"
            for i in range(blocks):
                for j in range(i,blocks):
                    rows=db.execute("SELECT id,path,sha FROM file WHERE id BETWEEN ? AND ? OR id BETWEEN ? AND ? ORDER BY id",
                        (i*a.block+1,(i+1)*a.block,j*a.block+1,(j+1)*a.block)).fetchall()
                    expected={path:(k,sha) for k,path,sha in rows}
                    for path,(_,sha) in expected.items():
                        require(digest(a.library/path)==sha,"Source changed before native tile")
                    manifest.write_text("".join(path+"\n" for path in expected),encoding="utf-8",newline="\n")
                    report=json.loads(run(a.review,[*common,"--subset",manifest]))
                    for path,(_,sha) in expected.items():
                        require(digest(a.library/path)==sha,"Source changed during native tile")
                    with db:
                        ingest(db,report,expected,a.library,i,j,a.block)
                        db.execute("INSERT INTO tile VALUES(?,?)",(i,j))
        # Verify the full namespace again, with the same native inventory.
        observed=0
        db.execute("CREATE TEMP TABLE observed(path TEXT PRIMARY KEY)")
        for row in inventory(a.cli,a.library,log):
            db.execute("INSERT INTO observed VALUES(?)",(row["path"],))
            require(db.execute("SELECT 1 FROM file WHERE path=? AND media=? AND sha=? AND identity=?",
                (row["path"],row["media"],row["sha256"],row["identity"])).fetchone() is not None,
                "Library changed between tiles")
            observed+=1
        require(observed==n and db.execute("SELECT count(*) FROM tile").fetchone()[0]==total,"Incomplete tile coverage")
        exact=groups(db,"exact",("exact",))
        near=groups(db,"near",tuple(sorted(FULL)))
        result={"complete":True,"review_only":True,"mutation_authorized":False,"exhaustive_near_search":False,
                "files":n,"tiles":total,"block":a.block,"exact_groups":exact,"review_groups":near,
                "edges":db.execute("SELECT count(*) FROM edge").fetchone()[0]}
        db.execute("UPDATE metadata SET value='complete' WHERE key='status'")
        db.execute("INSERT INTO metadata VALUES('summary',?)",(json.dumps(result),))
        db.commit()
        print(json.dumps(result))

if __name__=="__main__":
    main()
