"""Disk-backed tiled native review reference path.

No source copies, links or modifications. The sparse path schedules block
pairs from persistent image and video CNN retrieval plus exact-hash hints.
The reference path schedules every block pair with native candidate filters.
Neither is a measured million-media throughput result.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import argparse
from contextlib import closing
import hashlib
import itertools
import json
import math
from pathlib import Path
import sqlite3
import subprocess
import tempfile
import time
from intelligence.library_intelligence.edit_library_index import stream_index

FULL = {"image_full_candidate", "video_full_candidate"}
IMAGE_COPY = FULL | {"image_photometric_candidate", "image_registered_region_candidate",
                     "image_local_geometry_candidate", "image_projective_candidate", "image_region_candidate"}
VIDEO_COPY = FULL | {"video_segment_candidate","video_complex_edit_candidate"}
def require(ok, message):
    if not ok:
        raise ValueError(message)
def digest(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()
def identity(p):
    return [p, p.stat().st_size, digest(p)]
def emit_scan_progress(stage, done, total=None):
    print("MI_SCAN_PROGRESS " + json.dumps({"stage":stage,"done":done,"total":total}),
          file=_repository_sys.stderr, flush=True)
def run(exe, args, timeout=1800):
    result = subprocess.run([str(exe), *map(str,args)], capture_output=True, timeout=timeout)
    require(result.returncode == 0, f"Native exit {result.returncode} (0x{result.returncode & 0xffffffff:08x}): " + result.stderr.decode("utf-8",errors="replace")[-4000:])
    return result.stdout.decode("utf-8")
def inventory(cli, root, log, stage="Discovering media"):
    with log.open("ab") as error, subprocess.Popen([str(cli),"inventory-jsonl",str(root)],
            stdout=subprocess.PIPE,stderr=error) as proc:
        count=0
        footer=False
        last_progress=time.monotonic()
        emit_scan_progress(stage,0)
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
                    now=time.monotonic()
                    if now-last_progress>=1:
                        emit_scan_progress(stage,count)
                        last_progress=now
                    yield row
            code=proc.wait()
            if(code!=0 or not footer):
                error.flush()
                with log.open("rb") as diagnostics:
                    diagnostics.seek(max(0,diagnostics.seek(0,2)-2048))
                    detail=diagnostics.read().decode("utf-8",errors="replace").strip()
                raise RuntimeError(f"Native inventory failed (exit {code}): {detail or 'completion record missing'}")
            emit_scan_progress(stage,count)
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
    db.execute("CREATE TEMP TABLE discovery(path TEXT PRIMARY KEY,media TEXT NOT NULL,sha TEXT NOT NULL,identity TEXT NOT NULL)")
    for row in rows:
        db.execute("INSERT INTO discovery VALUES(?,?,?,?)",
                   (row["path"],row["media"],row["sha256"],row["identity"]))
    db.execute("INSERT INTO file(path,media,sha,identity) SELECT path,media,sha,identity FROM discovery ORDER BY path")
    db.execute("DROP TABLE discovery")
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

def exact_candidate_summary(db):
    """Logical sizes of non-keeper exact candidates, not reclaimed disk bytes.

    The source inventory is the already verified review snapshot. A hard link
    or shared allocation may not release any space, and current source
    identities must still be checked by the existing transaction workflow.
    Never include near-match groups or use this estimate as mutation authority.
    """
    count=0
    logical_bytes=0
    for identity,keeper,sha,keeper_sha in db.execute("""
        SELECT f.identity,k.identity,f.sha,k.sha
        FROM grouped g JOIN file f ON f.id=g.member
        JOIN file k ON k.id=g.representative
        WHERE g.category='exact' AND g.member<>g.representative
        ORDER BY g.representative,g.member
    """):
        member_parts=identity.split(":")
        keeper_parts=keeper.split(":")
        require(len(member_parts)==7 and len(keeper_parts)==7 and
                len(member_parts[1])==32 and len(keeper_parts[1])==32 and
                member_parts[2].isdigit() and keeper_parts[2].isdigit(),
                "Invalid exact review inventory identity")
        size=int(member_parts[2])
        require(sha==keeper_sha and size==int(keeper_parts[2]) and 0<=size<2**63,
                "Exact candidate evidence mismatch")
        count+=1
        logical_bytes+=size
        require(logical_bytes<2**63,"Exact candidate logical size overflow")
    return {"exact_candidate_count":count,"exact_candidate_logical_bytes":logical_bytes}

def ingest(db, report, expected, root, tile_i, tile_j, block, sparse=False):
    require(report["complete"] and report["subset_only"] and report["review_only"] and
            not report["mutation_authorized"],"Native subset is incomplete or unsafe")
    require(report["verification_only"]==sparse,"Wrong native verification mode")
    require(not any(report.get(k,0) for k in ("registration_deferred","local_deferred","projective_deferred","video_cnn_deferred","variable_deferred","fixed_deferred","edit_deferred")),
            "Native verification work was deferred; reduce block size")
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
        if k and (not sparse or db.execute("SELECT 1 FROM candidate WHERE a=? AND b=?",k).fetchone()):
            require(math.isfinite(score) and 0<=score<=1,"Invalid pair score")
            db.execute("INSERT INTO edge VALUES(?,?,?,?,?)",(*k,kind,score,json.dumps(evidence,allow_nan=False)))
    for g in report["exact_groups"]:
        for a,b in itertools.combinations(g,2):
            edge(a,b,"exact",1,{"kind":"exact"})
    for p in report["pairs"]:
        evidence=dict(p,catalog_left=ids[p["left"]],catalog_right=ids[p["right"]])
        kind=p["kind"]
        if kind=="sequence_candidate" and p["sequence"].get("full_review_match"):
            require(p["sequence"]["coverage"]==1 and p["sequence"]["same_repeat_model"] and p["sequence"]["exact_decoded_frames"],"Invalid full sequence evidence")
            kind="sequence_full_review"
        edge(p["left"],p["right"],kind,p["visual"],evidence)

def sparse_candidates(db, review, common, root, log, budget,edit_postings=20000000,edit_join_work=100000000):
    db.executescript("""
      CREATE TABLE candidate(a INTEGER NOT NULL,b INTEGER NOT NULL,PRIMARY KEY(a,b),CHECK(a<b));
      CREATE TABLE node(node_id TEXT PRIMARY KEY,file_id INTEGER NOT NULL);
      CREATE TABLE hit(source TEXT NOT NULL,target TEXT NOT NULL,PRIMARY KEY(source,target));
      CREATE TABLE exr_native(file_id INTEGER PRIMARY KEY,layout_sha TEXT NOT NULL);
      CREATE TABLE sequence_native(file_id INTEGER PRIMARY KEY,timeline_sha TEXT NOT NULL);
      CREATE TABLE frame_feature(feature_sha TEXT NOT NULL,file_id INTEGER NOT NULL,PRIMARY KEY(feature_sha,file_id));
    """)
    def feature(row,file_id):
        value=row.get("feature_sha256")
        require(isinstance(value,str) and len(value)==64 and all(c in "0123456789abcdef" for c in value),"Missing semantic feature identity")
        db.execute("INSERT OR IGNORE INTO frame_feature VALUES(?,?)",(value,file_id))
    def node(nid,file_id,hits):
        require(isinstance(nid,str) and len(nid)==64 and all(c in "0123456789abcdef" for c in nid),"Invalid graph node")
        db.execute("INSERT INTO seen_frame VALUES(?)",(nid,))
        db.execute("INSERT OR IGNORE INTO node VALUES(?,?)",(nid,file_id))
        require(db.execute("SELECT file_id FROM node WHERE node_id=?",(nid,)).fetchone()==(file_id,),"Conflicting graph node owner")
        for hit in hits:
            require(isinstance(hit["id"],str) and len(hit["id"])==64 and hit["id"]!=nid and math.isfinite(hit["cosine"]) and -1<=hit["cosine"]<=1,"Invalid graph hit")
            db.execute("INSERT OR IGNORE INTO seen_hit VALUES(?)",(hit["id"],))
            db.execute("INSERT OR IGNORE INTO hit VALUES(?,?)",(nid,hit["id"]))
    channels=[("image","--stream-images",common[:13]),("image","--stream-image-grid",common[:13]),
              ("image","--stream-image-hash",common[:13]),("video","--stream-videos",common[:13]),
              ("video","--stream-video-grid",common[:13])]
    if len(common)==17:
        channels.append(("image","--stream-images",[*common[:2],*common[13:16],common[16],common[6],*common[7:13]]))
    for media,flag,args in channels:
        with log.open("ab") as error, subprocess.Popen([str(review),*map(str,args),flag],
                stdout=subprocess.PIPE,stderr=error) as proc:
            offset=error.tell()
            try:
                header=footer=False
                count=0
                frame_schema=False
                owner=None
                owner_record=None
                pending=frame_index=frame_nodes=0
                last_source_index=-1
                db.execute("CREATE TEMP TABLE seen_stream(file_id INTEGER PRIMARY KEY)")
                db.execute("CREATE TEMP TABLE seen_frame(node_id TEXT PRIMARY KEY)")
                db.execute("CREATE TEMP TABLE seen_hit(node_id TEXT PRIMARY KEY)")
                for raw in proc.stdout:
                    require(not footer and len(raw)<=262144,"Invalid streaming response")
                    row=json.loads(raw)
                    if row["kind"]=="header":
                        require(not header and row["scope"]==media+"_candidates" and row["review_only"] and
                                not row["mutation_authorized"],"Wrong graph stream")
                        frame_schema=media=="image" and row.get("frame_index_schema")==3
                        require(media!="image" or frame_schema,"Missing all-frame index schema")
                        header=True
                    elif row["kind"]=="footer":
                        require(header and not pending and row["complete"] and row[media+"s"]==count,"Incomplete graph stream")
                        if frame_schema:
                            require(row["frame_nodes"]==frame_nodes,"Incomplete frame node coverage")
                        footer=True
                    elif row["kind"]=="image_frame":
                        require(header and frame_schema and pending>0 and row["owner"]==owner and
                                row["index"]==frame_index,"Unexpected image frame record")
                        source_index=row.get("source_index",row["index"])
                        require(type(source_index) is int and source_index>last_source_index,"Frame source index order")
                        last_source_index=source_index
                        require(row["id"]!=owner,"Frame aliases its file owner")
                        node(row["id"],owner_record,row["candidates"])
                        if flag=="--stream-images":feature(row,owner_record)
                        pending-=1
                        frame_index+=1
                        frame_nodes+=1
                    else:
                        require(header and not pending and row["kind"]==media,"Unexpected graph record")
                        path=Path(row["path"]).resolve().relative_to(root).as_posix()
                        record=db.execute("SELECT id FROM file WHERE path=? AND media=? AND sha=?",
                                          (path,media,row["source_sha256"])).fetchone()
                        require(record is not None,"Graph stream disagrees with source catalog")
                        db.execute("INSERT INTO seen_stream VALUES(?)",record)
                        if media=="image":
                            if frame_schema:
                                pending=row["sequence_frames"]
                                require(type(pending) is int and 0<=pending<=4096,"Invalid sequence frame count")
                                owner,owner_record,frame_index=row["id"],record[0],0
                                last_source_index=-1
                                require(row["owner_type"] in ("still","sequence","exr"),"Unknown image owner type")
                                timeline=row.get("sequence_review_sha256")
                                if flag=="--stream-images":
                                    require(row["owner_type"]!="sequence" or timeline is not None,"Missing sequence timeline")
                                    if row["owner_type"]=="still":
                                        require(not pending,"Still semantic owner has frames")
                                        feature(row,record[0])
                                if timeline is not None:
                                    require(row["owner_type"]=="sequence" and pending>0 and isinstance(timeline,str) and len(timeline)==64 and all(c in "0123456789abcdef" for c in timeline),"Invalid timeline digest")
                                    db.execute("INSERT OR IGNORE INTO sequence_native VALUES(?,?)",(record[0],timeline))
                                    require(db.execute("SELECT timeline_sha FROM sequence_native WHERE file_id=?",record).fetchone()==(timeline,),"Timeline evidence changed")
                                native=row.get("native_exr_layout_sha256")
                                if native is not None:
                                    require(isinstance(native,str) and len(native)==64 and all(c in "0123456789abcdef" for c in native)
                                            and not row["candidates"],"Invalid native EXR evidence")
                                    db.execute("INSERT OR IGNORE INTO exr_native VALUES(?,?)",(record[0],native))
                                    require(db.execute("SELECT layout_sha FROM exr_native WHERE file_id=?",record).fetchone()==(native,),
                                            "EXR native evidence changed between streams")
                                indexed=row.get("owner_indexed",row["owner_type"]=="still" and not pending)
                                require(type(indexed) is bool and (not indexed or (row["owner_type"]=="still" and not pending)),"Invalid owner index policy")
                                if indexed:
                                    node(row["id"],record[0],row["candidates"])
                                    frame_nodes+=1
                                else:
                                    require(not row["candidates"],"Unindexed owner must not emit hits")
                        else:
                            for anchor in row["anchors"]:
                                node(anchor["id"],record[0],anchor["candidates"])
                        count+=1
                code=proc.wait()
                expected=db.execute("SELECT count(*) FROM file WHERE media=?",(media,)).fetchone()[0]
                if not (code==0 and header and footer and count==expected):
                    with log.open("rb") as diagnostic:
                        diagnostic.seek(0,2)
                        diagnostic.seek(max(offset,diagnostic.tell()-8192))
                        tail=diagnostic.read(8192).decode("utf-8",errors="replace")
                    raise ValueError(f"Graph stream {flag} failed: exit={code} (0x{code & 0xffffffff:08x}), "
                        f"header={header}, footer={footer}, records={count}/{expected}; native stderr: {tail}")
                require(db.execute("SELECT 1 FROM seen_hit h LEFT JOIN seen_frame f ON f.node_id=h.node_id WHERE f.node_id IS NULL LIMIT 1").fetchone() is None,
                        "Graph hit refers to a node outside this retrieval channel")
                db.execute("DROP TABLE seen_stream")
                db.execute("DROP TABLE seen_frame")
                db.execute("DROP TABLE seen_hit")
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
    require(db.execute("SELECT 1 FROM hit h LEFT JOIN node n ON n.node_id=h.target WHERE n.node_id IS NULL LIMIT 1").fetchone() is None,
            "Graph hit lacks catalog owner")
    db.execute("INSERT OR IGNORE INTO candidate SELECT DISTINCT min(l.file_id,r.file_id),max(l.file_id,r.file_id) "
               "FROM hit h JOIN node l ON l.node_id=h.source JOIN node r ON r.node_id=h.target "
               "WHERE l.file_id<>r.file_id LIMIT ?",(budget+1,))
    require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]<=budget,"Graph candidate budget exceeded")
    db.execute("CREATE INDEX exr_native_layout ON exr_native(layout_sha)")
    remaining=budget-db.execute("SELECT count(*) FROM candidate").fetchone()[0]
    db.execute("INSERT INTO candidate SELECT a.file_id,b.file_id FROM exr_native a JOIN exr_native b "
               "ON a.layout_sha=b.layout_sha AND a.file_id<b.file_id WHERE NOT EXISTS "
               "(SELECT 1 FROM candidate c WHERE c.a=a.file_id AND c.b=b.file_id) LIMIT ?",(remaining+1,))
    require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]<=budget,"EXR candidate budget exceeded")
    db.execute("CREATE INDEX sequence_native_timeline ON sequence_native(timeline_sha)")
    remaining=budget-db.execute("SELECT count(*) FROM candidate").fetchone()[0]
    db.execute("INSERT INTO candidate SELECT a.file_id,b.file_id FROM sequence_native a JOIN sequence_native b "
               "ON a.timeline_sha=b.timeline_sha AND a.file_id<b.file_id WHERE NOT EXISTS "
               "(SELECT 1 FROM candidate c WHERE c.a=a.file_id AND c.b=b.file_id) LIMIT ?",(remaining+1,))
    require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]<=budget,"Sequence timeline candidate budget exceeded")
    # Exact semantic-vector collisions are retrieval hints. Deduplicate at
    # owner level before joining, avoiding repeated identical frame postings.
    # Restrict this additional deterministic join to pairs involving sequences.
    db.execute("CREATE INDEX frame_feature_owner ON frame_feature(file_id)")
    remaining=budget-db.execute("SELECT count(*) FROM candidate").fetchone()[0]
    db.execute("INSERT INTO candidate SELECT DISTINCT min(a.file_id,b.file_id),max(a.file_id,b.file_id) "
               "FROM sequence_native s JOIN frame_feature a ON a.file_id=s.file_id "
               "JOIN frame_feature b ON a.feature_sha=b.feature_sha AND a.file_id<>b.file_id "
               "WHERE NOT EXISTS (SELECT 1 FROM candidate c WHERE c.a=min(a.file_id,b.file_id) AND c.b=max(a.file_id,b.file_id)) "
               "LIMIT ?",(remaining+1,))
    require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]<=budget,"Shared frame feature candidate budget exceeded")
    stream_index(db,review,common[:13],root,log,budget,edit_postings,edit_join_work)
    db.execute("CREATE INDEX file_sha ON file(sha)")
    remaining=budget-db.execute("SELECT count(*) FROM candidate").fetchone()[0]
    db.execute("INSERT INTO candidate SELECT a.id,b.id FROM file a JOIN file b ON a.sha=b.sha AND a.id<b.id "
               "WHERE a.media=b.media AND a.identity<>b.identity AND NOT EXISTS "
               "(SELECT 1 FROM candidate c WHERE c.a=a.id AND c.b=b.id) LIMIT ?",(remaining+1,))
    require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]<=budget,"Exact candidate budget exceeded")
    db.commit()
    return len(channels)+1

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
    p.add_argument("--mode",choices=("reference","sparse"),default="sparse")
    p.add_argument("--max-candidates",type=int,default=2000000)
    p.add_argument("--max-edit-postings",type=int,default=20000000)
    p.add_argument("--max-edit-join-work",type=int,default=100000000)
    p.add_argument("--trusted-image-precision",action="store_true",help="Opt-in trusted RGB image corpus; regional containment evidence only")
    p.add_argument("--image-precision-prior",type=Path);p.add_argument("--image-precision-prior-sha256")
    p.add_argument("--image-precision-sparse",action="store_true")
    p.add_argument("--image-precision-postings",type=int,default=2000000)
    p.add_argument("--image-precision-pairs",type=int,default=10000)
    a=p.parse_args()
    require(bool(a.image_precision_prior)==bool(a.image_precision_prior_sha256) and (not a.image_precision_prior or a.trusted_image_precision),"Explicit prior precision snapshot identity required")
    for name in ("cli","review","image_worker","video_worker","workspace","library","model"):
        setattr(a,name,getattr(a,name).resolve(strict=True))
    a.output=a.output.resolve()
    require(not a.output.exists() and not a.output.is_relative_to(a.library) and not a.workspace.is_relative_to(a.library)
            and not a.library.is_relative_to(a.workspace),"Output/workspace must be new and outside library")
    emit_scan_progress("Verifying model",0)
    require(digest(a.model)==a.model_sha256,"Primary model identity mismatch")
    require(1<=a.max_tiles<=1000000 and 1<=a.max_candidates<=10000000,"Invalid work budget")
    require(1<=a.max_edit_postings<=200000000 and 1<=a.max_edit_join_work<=1000000000,"Invalid edit index budget")
    common=[a.workspace,a.library,*identity(a.model),a.dimensions,1,*identity(a.image_worker),*identity(a.video_worker)]
    if any((a.secondary,a.secondary_sha256,a.secondary_dimensions)):
        require(all((a.secondary,a.secondary_sha256,a.secondary_dimensions)) and digest(a.secondary)==a.secondary_sha256,
                "Secondary model identity mismatch")
        common.extend([*identity(a.secondary),a.secondary_dimensions])
    # Reserve exclusively; never connect to an existing arbitrary DB.
    with a.output.open("xb"):
        pass
    with closing(sqlite3.connect(a.output)) as db:
        db.execute("PRAGMA temp_store=FILE")
        db.execute("PRAGMA journal_mode=DELETE")
        db.execute("PRAGMA synchronous=FULL")
        log=a.output.with_suffix(".inventory.log")
        with log.open("xb"): pass
        build_catalog(db,inventory(a.cli,a.library,log))
        db.execute("INSERT INTO metadata VALUES('status','incomplete')")
        db.commit()
        n=db.execute("SELECT count(*) FROM file").fetchone()[0]
        emit_scan_progress("Finding candidates",n)
        blocks=(n+a.block-1)//a.block
        sparse=a.mode=="sparse"
        if sparse:
            channels=sparse_candidates(db,a.review,common,a.library,log,a.max_candidates,a.max_edit_postings,a.max_edit_join_work)
            db.execute("CREATE TABLE schedule(i INTEGER,j INTEGER,PRIMARY KEY(i,j))")
            db.execute("INSERT INTO schedule SELECT DISTINCT (a-1)/?,(b-1)/? FROM candidate",(a.block,a.block))
            total=db.execute("SELECT count(*) FROM schedule").fetchone()[0]
        else:
            channels=0
            total=blocks*(blocks+1)//2
        require(total<=a.max_tiles,"Tile budget exceeded; no complete report published")
        emit_scan_progress("Reviewing matches",0,total)
        db.execute("INSERT INTO metadata VALUES('mode',?)",(a.mode,))
        db.execute("INSERT INTO metadata VALUES('library',?)",(str(a.library),))
        db.execute("INSERT INTO metadata VALUES('primary_model_sha256',?)",(a.model_sha256,))
        db.execute("INSERT INTO metadata VALUES('secondary_model_sha256',?)",(a.secondary_sha256 or "",))
        db.commit()
        adaptive_cadence_unavailable=0
        adaptive_cross_rate_count=0
        with tempfile.TemporaryDirectory(prefix="tile-review-",dir=a.workspace/"temporary") as temp:
            manifest=Path(temp)/"subset.txt"
            tasks=db.execute("SELECT i,j FROM schedule ORDER BY i,j") if sparse else ((i,j) for i in range(blocks) for j in range(i,blocks))
            for tile_number,(i,j) in enumerate(tasks,1):
                    rows=db.execute("SELECT id,path,sha FROM file WHERE id BETWEEN ? AND ? OR id BETWEEN ? AND ? ORDER BY id",
                        (i*a.block+1,(i+1)*a.block,j*a.block+1,(j+1)*a.block)).fetchall()
                    expected={path:(k,sha) for k,path,sha in rows}
                    for path,(_,sha) in expected.items():
                        require(digest(a.library/path)==sha,"Source changed before native tile")
                    manifest.write_text("".join(path+"\n" for path in expected),encoding="utf-8",newline="\n")
                    try:
                        report=json.loads(run(a.review,[*common,"--verify-subset" if sparse else "--subset",manifest]))
                    except Exception as exc:
                        raise RuntimeError(f"Native tile ({i},{j}), files={list(expected)}: {exc}") from exc
                    adaptive_cadence_unavailable+=report.get("adaptive_cadence_unavailable",0)
                    adaptive_cross_rate_count+=report.get("adaptive_cross_rate_count",0)
                    for path,(_,sha) in expected.items():
                        require(digest(a.library/path)==sha,"Source changed during native tile")
                    with db:
                        ingest(db,report,expected,a.library,i,j,a.block,sparse)
                        db.execute("INSERT INTO tile VALUES(?,?)",(i,j))
                    emit_scan_progress("Reviewing matches",tile_number,total)
        precision=None
        if a.trusted_image_precision:
            from intelligence.image_forensics.image_precision_review import build_precision_index
            precision=build_precision_index(db,a.library,max_postings=a.image_precision_postings,max_pairs=min(a.max_candidates,a.image_precision_pairs),prior=a.image_precision_prior,prior_sha=a.image_precision_prior_sha256,sparse=a.image_precision_sparse)
        # Verify the full namespace again, with the same native inventory.
        observed=0
        db.execute("CREATE TEMP TABLE observed(path TEXT PRIMARY KEY)")
        for row in inventory(a.cli,a.library,log,"Verifying media"):
            db.execute("INSERT INTO observed VALUES(?)",(row["path"],))
            require(db.execute("SELECT 1 FROM file WHERE path=? AND media=? AND sha=? AND identity=?",
                (row["path"],row["media"],row["sha256"],row["identity"])).fetchone() is not None,
                "Library changed between tiles")
            observed+=1
        require(observed==n and db.execute("SELECT count(*) FROM tile").fetchone()[0]==total,"Incomplete tile coverage")
        exact=groups(db,"exact",("exact",))
        near=groups(db,"near",tuple(sorted(FULL)))
        sequence_groups=groups(db,"sequence",("sequence_full_review",))
        result={"complete":True,"review_only":True,"mutation_authorized":False,"exhaustive_near_search":False,
                "files":n,"tiles":total,"block":a.block,"mode":a.mode,"retrieval_channels":channels,"exact_groups":exact,"review_groups":near,
                "edges":db.execute("SELECT count(*) FROM edge").fetchone()[0],"sequence_review_groups":sequence_groups,
                "adaptive_cadence_unavailable":adaptive_cadence_unavailable,
                "adaptive_cross_rate_count":adaptive_cross_rate_count}
        result.update(exact_candidate_summary(db))
        result["image_precision"]=precision
        edit=db.execute("SELECT value FROM metadata WHERE key='edit_retrieval'").fetchone()
        result["edit_retrieval"]=json.loads(edit[0]) if edit else None
        db.execute("UPDATE metadata SET value='complete' WHERE key='status'")
        db.execute("INSERT INTO metadata VALUES('summary',?)",(json.dumps(result),))
        db.commit()
        print(json.dumps(result))

if __name__=="__main__":
    main()
