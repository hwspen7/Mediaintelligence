"""Disk-backed, read-only audio library candidate retrieval and native verification.

The SQLite store preserves native fingerprints, identity, candidate edges and
verification results. Retrieval is approximate (two-peak temporal anchors).
Incomplete discovery, budget exhaustion or changed sources cannot publish a
complete report. No automatic mutations, no assertion of exhaustive recall.
"""
import argparse
from contextlib import closing
import hashlib
import json
import math
from pathlib import Path
import sqlite3
import subprocess

def require(ok, message):
    if not ok:
        raise ValueError(message)

def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def native(cli, args, timeout=600):
    p=subprocess.run([str(cli),*map(str,args)],capture_output=True,timeout=timeout)
    require(p.returncode==0,p.stderr.decode("utf-8",errors="replace")[-5000:])
    return json.loads(p.stdout)

def inventory(cli, root):
    with subprocess.Popen([str(cli),"audio-inventory-jsonl",str(root)],stdout=subprocess.PIPE) as p:
        footer=False
        count=0
        try:
            for raw in p.stdout:
                require(not footer and len(raw)<=262144,"Invalid inventory frame")
                row=json.loads(raw)
                if row["kind"]=="footer":
                    require(row["complete"] and row["files"]==count,"Incomplete audio discovery")
                    footer=True
                else:
                    require(row["kind"]=="file" and row["media"]=="audio","Invalid audio discovery record")
                    count+=1
                    yield row
            require(p.wait()==0 and footer,"Native audio inventory failed")
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()

def schema(db):
    db.executescript("""
    CREATE TABLE file(id INTEGER PRIMARY KEY,path TEXT UNIQUE NOT NULL,sha TEXT NOT NULL,identity TEXT NOT NULL);
    CREATE TABLE feature(sha TEXT PRIMARY KEY,frames INTEGER NOT NULL,payload BLOB NOT NULL);
    CREATE TABLE posting(sha TEXT NOT NULL,ordinal INTEGER NOT NULL,p1 INTEGER NOT NULL,p2 INTEGER NOT NULL,
        PRIMARY KEY(sha,ordinal));
    CREATE INDEX posting_peaks ON posting(p1,p2,sha);
    CREATE INDEX file_sha ON file(sha);
    CREATE TABLE candidate(a INTEGER NOT NULL,b INTEGER NOT NULL,votes INTEGER NOT NULL,PRIMARY KEY(a,b),CHECK(a<b));
    CREATE TABLE edge(a INTEGER NOT NULL,b INTEGER NOT NULL,evidence TEXT NOT NULL,PRIMARY KEY(a,b),CHECK(a<b));
    CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL);
    """)

def validate_frames(frames):
    require(isinstance(frames,list) and 0<len(frames)<=400000,"Invalid audio fingerprint length")
    packed=bytearray()
    peaks=[]
    for row in frames:
        require(isinstance(row,list) and len(row)==2 and type(row[0]) is int and 0<=row[0]<512
                and isinstance(row[1],str) and len(row[1])==64,"Invalid audio fingerprint frame")
        values=bytes.fromhex(row[1])
        energy=sum(x*x for x in values)
        require((row[0]==0 and energy==0) or (row[0]>0 and 62000<=energy<=68000),
                "Invalid audio fingerprint normalization")
        packed.extend(row[0].to_bytes(2,"little"))
        packed.extend(values)
        peaks.append(row[0])
    return bytes(packed),peaks

def store_feature(db, digest, frames):
    packed,peaks=validate_frames(frames)
    db.execute("INSERT INTO feature VALUES(?,?,?)",(digest,len(peaks),packed))
    # Index all informative peak pairs separated by 32 fingerprint hops.
    # Do not sample the database on a fixed modulo phase: offsets may be arbitrary.
    db.executemany("INSERT INTO posting VALUES(?,?,?,?)",
                   ((digest,i,peaks[i],peaks[i+32]) for i in range(len(peaks)-32) if peaks[i] and peaks[i+32]))
    return len(peaks)

def retrieve(db, max_postings, max_pairs):
    work=0
    # Self-content duplicates bypass approximate retrieval, but still require
    # native review (silence is not an intelligent audio match).
    db.execute("INSERT INTO candidate SELECT a.id,b.id,0 FROM file a JOIN file b ON a.sha=b.sha AND a.id<b.id LIMIT ?",
               (max_pairs+1,))
    require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]<=max_pairs,"Exact pair budget exceeded")
    for digest,count in db.execute("SELECT sha,frames FROM feature ORDER BY sha"):
        sample=db.execute("SELECT ordinal,p1,p2 FROM posting WHERE sha=? ORDER BY ordinal",(digest,))
        stride=max(1,count//128)
        votes={}
        for ordinal,p1,p2 in sample:
            if ordinal%stride:
                continue
            # A pair of peaks and consistent offset must vote for the same
            # content identity. Budgets are fail-closed, never silent truncation.
            for other,index in db.execute("SELECT sha,ordinal FROM posting WHERE p1 BETWEEN ? AND ? AND p2 BETWEEN ? AND ? AND sha<>?",
                    (p1-2,p1+2,p2-2,p2+2,digest)):
                work+=1
                require(work<=max_postings,"Audio posting work budget exceeded")
                key=(other,index-ordinal)
                votes[key]=votes.get(key,0)+1
        by_content={}
        for (other,_offset),count in votes.items():
            if count>=2:
                by_content[other]=max(by_content.get(other,0),count)
        for other,score in by_content.items():
            # Both search directions are processed. Preserve strongest support.
            db.execute("""INSERT INTO candidate
                SELECT min(a.id,b.id),max(a.id,b.id),? FROM file a JOIN file b
                WHERE a.sha=? AND b.sha=? AND a.id<>b.id
                ON CONFLICT(a,b) DO UPDATE SET votes=max(votes,excluded.votes)""",(score,digest,other))
        require(db.execute("SELECT count(*) FROM candidate").fetchone()[0]<=max_pairs,"Audio pair budget exceeded")
    return work

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("cli","worker","workspace","library","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--worker-sha256",required=True)
    p.add_argument("--complex-edits",action="store_true",help="Also build and verify a separate transformed-excerpt index")
    p.add_argument("--max-files",type=int,default=100000)
    p.add_argument("--max-frames",type=int,default=20000000)
    p.add_argument("--max-postings",type=int,default=2000000)
    p.add_argument("--max-pairs",type=int,default=100000)
    a=p.parse_args()
    for name in ("cli","worker","workspace","library"):
        setattr(a,name,getattr(a,name).resolve(strict=True))
    a.output=a.output.resolve()
    require(not a.output.exists() and not a.output.is_relative_to(a.library)
            and not a.workspace.is_relative_to(a.library) and not a.library.is_relative_to(a.workspace),"Unsafe output/workspace")
    require(sha(a.worker)==a.worker_sha256,"Worker digest mismatch")
    require(0<a.max_files<=1000000 and 0<a.max_frames<=100000000 and
            0<a.max_postings<=10000000 and 0<a.max_pairs<=1000000,"Invalid audio budget")
    common=[a.workspace,a.worker,a.worker.stat().st_size,a.worker_sha256]
    with a.output.open("xb"):
        pass
    with closing(sqlite3.connect(a.output)) as db:
        db.execute("PRAGMA temp_store=FILE")
        db.execute("PRAGMA synchronous=FULL")
        schema(db)
        db.execute("INSERT INTO metadata VALUES('status','incomplete')")
        db.execute("INSERT INTO metadata VALUES('library',?)",(str(a.library),))
        db.execute("INSERT INTO metadata VALUES('worker_sha256',?)",(a.worker_sha256,))
        db.commit()
        frames=0
        count=0
        for row in inventory(a.cli,a.library):
            count+=1
            require(count<=a.max_files,"Audio file budget exceeded")
            source=a.library/row["path"]
            require(source.resolve(strict=True).is_relative_to(a.library),"Audio source outside library")
            db.execute("INSERT INTO file(path,sha,identity) VALUES(?,?,?)",(row["path"],row["sha256"],row["identity"]))
            if db.execute("SELECT 1 FROM feature WHERE sha=?",(row["sha256"],)).fetchone() is None:
                obs=native(a.cli,["audio-fingerprint-appcontainer",*common,source])
                require(obs["schema"]==2 and obs["hop_ms"]==16 and obs["source_sha256"]==row["sha256"],"Audio fingerprint identity mismatch")
                frames+=store_feature(db,row["sha256"],obs["frames"])
                require(frames<=a.max_frames,"Audio frame budget exceeded")
            db.commit()
        work=retrieve(db,a.max_postings,a.max_pairs)
        db.commit()
        for left,right,lp,rp,ls,rs in db.execute("""SELECT c.a,c.b,l.path,r.path,l.sha,r.sha FROM candidate c
                JOIN file l ON l.id=c.a JOIN file r ON r.id=c.b ORDER BY c.a,c.b"""):
            src=a.library/lp
            dst=a.library/rp
            require(sha(src)==ls and sha(dst)==rs,"Audio source changed before verification")
            evidence=native(a.cli,["audio-compare-appcontainer",*common,src,dst])
            require(evidence["review_only"] and type(evidence["verified"]) is bool,"Invalid native audio evidence")
            for key in ("left_coverage","right_coverage","mean_similarity"):
                require(math.isfinite(evidence[key]) and 0<=evidence[key]<=1,"Invalid audio score")
            require(sha(src)==ls and sha(dst)==rs,"Audio source changed during verification")
            if evidence["verified"]:
                db.execute("INSERT INTO edge VALUES(?,?,?)",(left,right,json.dumps(evidence,allow_nan=False)))
        edit_summary=None
        if a.complex_edits:
            from audio_edit_index import build as edit_build,verify as edit_verify
            edit_summary=edit_build(db,a.max_postings,a.max_pairs)
            edit_summary.update(edit_verify(db))
            db.commit()
        observed=0
        for row in inventory(a.cli,a.library):
            require(db.execute("SELECT 1 FROM file WHERE path=? AND sha=? AND identity=?",
                    (row["path"],row["sha256"],row["identity"])).fetchone() is not None,"Audio library changed")
            observed+=1
        require(observed==count,"Audio namespace changed")
        summary={"complete":True,"review_only":True,"mutation_authorized":False,"exhaustive":False,
                 "files":count,"fingerprint_frames":frames,"posting_work":work,
                 "candidates":db.execute("SELECT count(*) FROM candidate").fetchone()[0],
                 "verified_pairs":db.execute("SELECT count(*) FROM edge").fetchone()[0],"complex_edits":edit_summary}
        db.execute("INSERT INTO metadata VALUES('summary',?)",(json.dumps(summary),))
        db.execute("UPDATE metadata SET value='complete' WHERE key='status'")
        db.commit()
        print(json.dumps(summary))
if __name__=="__main__":
    main()
