"""Disk-backed complex-edit candidate channel. Retrieval is approximate.

A native stream is provisional until its complete footer is validated.
All media are read-only. High-frequency keys are suppressed explicitly;
all other work and candidate overflows fail closed.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import json
from pathlib import Path
import subprocess

def require(ok,message):
    if not ok:raise ValueError(message)

def create_index(db):
    db.execute("""CREATE TABLE edit_key(key INTEGER NOT NULL,file_id INTEGER NOT NULL,
        first_sample INTEGER NOT NULL,last_sample INTEGER NOT NULL,
        PRIMARY KEY(key,file_id)) WITHOUT ROWID""")

def add_keys(db,file_id,period,sample,keys):
    # Common millisecond clock, preventing one nominal instant at two
    # sampling rates from counting as two independent temporal anchors.
    t=period*sample
    db.executemany("""INSERT INTO edit_key VALUES(?,?,?,?)
        ON CONFLICT(key,file_id) DO UPDATE SET
        first_sample=min(first_sample,excluded.first_sample),
        last_sample=max(last_sample,excluded.last_sample)""",((k,file_id,t,t) for k in keys))

def schedule(db,budget,join_budget,frequency=64):
    db.execute("CREATE TEMP TABLE edit_frequency AS SELECT key,count(*) AS n FROM edit_key GROUP BY key")
    common=db.execute("SELECT count(*) FROM edit_frequency WHERE n>?",(frequency,)).fetchone()[0]
    work=db.execute("SELECT coalesce(sum(n*(n-1)/2),0) FROM edit_frequency WHERE n<=?",(frequency,)).fetchone()[0]
    require(work<=join_budget,"Complex edit key join budget exceeded")
    db.execute("CREATE TEMP TABLE edit_votes(a INTEGER,b INTEGER,PRIMARY KEY(a,b)) WITHOUT ROWID")
    # At least two distinct clock positions in each video. Multiple key
    # collisions from one frame cannot establish independent temporal votes.
    db.execute("""INSERT INTO edit_votes SELECT x.file_id,y.file_id FROM edit_frequency f
        JOIN edit_key x ON x.key=f.key JOIN edit_key y ON y.key=f.key AND x.file_id<y.file_id
        WHERE f.n BETWEEN 2 AND ? GROUP BY x.file_id,y.file_id
        HAVING min(x.first_sample)<max(x.last_sample) AND min(y.first_sample)<max(y.last_sample)
        LIMIT ?""",(frequency,budget+1))
    votes=db.execute("SELECT count(*) FROM edit_votes").fetchone()[0]
    require(votes<=budget,"Complex edit vote budget exceeded")
    before=db.execute("SELECT count(*) FROM candidate").fetchone()[0]
    require(before<=budget,"Existing candidate budget exceeded")
    db.execute("""INSERT OR IGNORE INTO candidate SELECT a,b FROM edit_votes
        WHERE NOT EXISTS (SELECT 1 FROM candidate c WHERE c.a=edit_votes.a AND c.b=edit_votes.b)
        LIMIT ?""",(budget-before+1,))
    after=db.execute("SELECT count(*) FROM candidate").fetchone()[0]
    require(after<=budget,"Complex edit candidate budget exceeded")
    db.execute("DROP TABLE edit_votes");db.execute("DROP TABLE edit_frequency")
    return {"added_pairs":after-before,"candidate_votes":votes,"suppressed_frequent_keys":common,
            "join_work":work,"approximate":True}

def stream_index(db,review,args,root,log,budget,posting_budget,join_budget):
    create_index(db)
    db.execute("CREATE TEMP TABLE edit_seen(file_id INTEGER PRIMARY KEY)")
    header=footer=False
    active=None
    primary=dense=videos=total_samples=total_keys=0
    with log.open("ab") as error, subprocess.Popen([str(review),*map(str,args),"--stream-video-edit-keys"],
            stdout=subprocess.PIPE,stderr=error) as proc:
        try:
            for raw in proc.stdout:
                require(not footer and len(raw)<=262144,"Invalid edit stream framing")
                row=json.loads(raw);kind=row["kind"]
                if kind=="header":
                    require(not header and row["scope"]=="video_edit_keys" and row["schema"]==1 and
                        row["review_only"] is True and row["mutation_authorized"] is False and row["exhaustive"] is False,
                        "Invalid edit stream header")
                    header=True
                elif kind=="video_start":
                    require(header and active is None,"Overlapping edit media stream")
                    rel=Path(row["path"]).resolve().relative_to(root).as_posix()
                    record=db.execute("SELECT id FROM file WHERE path=? AND media='video' AND sha=?",
                        (rel,row["source_sha256"])).fetchone()
                    require(record is not None,"Edit stream catalog identity mismatch")
                    active=record[0];primary=dense=0
                    db.execute("INSERT INTO edit_seen VALUES(?)",(active,))
                elif kind=="anchor":
                    require(active is not None,"Anchor outside media stream")
                    period,sample,keys=row["period_ms"],row["sample"],row["keys"]
                    require(type(period) is int and period in (250,1000) and type(sample) is int and
                        0<=sample<65536 and isinstance(keys,list) and len(keys)<=1024 and
                        all(type(k) is int and 0<=k<2**32 for k in keys) and keys==sorted(set(keys)),"Invalid edit anchor")
                    if period==1000:
                        require(dense==0 and sample==primary,"Noncontiguous primary clock");primary+=1
                    else:
                        require(0<primary<4 and sample==dense,"Noncontiguous dense clock");dense+=1
                    total_samples+=1;total_keys+=len(keys)
                    require(total_keys<=posting_budget,"Edit stream posting budget exceeded")
                    add_keys(db,active,period,sample,keys)
                elif kind=="video_end":
                    require(active is not None and primary>0 and row["primary_samples"]==primary and
                        row["dense_samples"]==dense and (primary>=4 or dense>0),"Incomplete edit media")
                    active=None;videos+=1
                elif kind=="footer":
                    require(header and active is None and row["complete"] is True and row["videos"]==videos and
                        row["samples"]==total_samples and row["keys"]==total_keys,"Incomplete edit stream footer")
                    footer=True
                else:raise ValueError("Unexpected edit key record")
            require(proc.wait()==0 and header and footer and videos==db.execute(
                "SELECT count(*) FROM file WHERE media='video'").fetchone()[0],"Incomplete edit library inventory")
        finally:
            if proc.poll() is None:proc.kill();proc.wait()
    result=schedule(db,budget,join_budget)
    result.update(videos=videos,samples=total_samples,postings=total_keys)
    db.execute("DROP TABLE edit_seen")
    db.execute("INSERT INTO metadata VALUES('edit_retrieval',?)",(json.dumps(result),))
    return result
