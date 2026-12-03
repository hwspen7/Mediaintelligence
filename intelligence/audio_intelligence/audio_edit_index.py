"""Disk-backed candidate generation for audio transforms and excerpts.

A distinct pair of pitch-invariant landmark keys must support a content pair.
Frequent keys are suppressed explicitly; recall must be independently measured.
Never upgrade an excerpt edge to an exact or full-track duplicate.
"""

import sys as _repository_sys
from pathlib import Path as _RepositoryPath
if __package__ in (None, ""):
    _repository_sys.path.insert(0, str(_RepositoryPath(__file__).resolve().parents[2]))

import json
import sqlite3
import numpy as np
from intelligence.audio_intelligence.audio_edit_review import events,keys,review,require

def schema(db):
    db.executescript("""
    CREATE TABLE edit_landmark(sha TEXT NOT NULL,ordinal INTEGER NOT NULL,k1 INTEGER NOT NULL,k2 INTEGER NOT NULL,
        PRIMARY KEY(sha,ordinal));
    CREATE INDEX edit_landmark_key ON edit_landmark(k1,k2,sha);
    CREATE TABLE edit_candidate(a INTEGER NOT NULL,b INTEGER NOT NULL,votes INTEGER NOT NULL,
        PRIMARY KEY(a,b),CHECK(a<b));
    CREATE TABLE edit_edge(a INTEGER NOT NULL,b INTEGER NOT NULL,evidence TEXT NOT NULL,
        PRIMARY KEY(a,b),CHECK(a<b));
    """)

def unpack(digest,count,payload):
    require(len(payload)==34*count,"Corrupt stored fingerprint")
    raw=np.frombuffer(payload,dtype=np.uint8).reshape(count,34)
    peaks=raw[:,0].astype(np.int16)+256*raw[:,1].astype(np.int16)
    return {"schema":2,"hop_ms":16,"source_sha256":digest,
        "frames":[[int(p),bytes(row[2:]).hex()] for p,row in zip(peaks,raw)]}

def build(db,max_work,max_pairs):
    schema(db);landmarks=0
    for sha,count,payload in db.execute("SELECT sha,frames,payload FROM feature ORDER BY sha"):
        raw=np.frombuffer(payload,dtype=np.uint8).reshape(count,34)
        peaks=raw[:,0].astype(np.int16)+256*raw[:,1].astype(np.int16)
        e=events(peaks)
        for key,i in keys(e):
            db.execute("INSERT INTO edit_landmark VALUES(?,?,?,?)",(sha,e[i][0],*key));landmarks+=1
        require(landmarks<=5_000_000,"Audio edit index landmark budget exceeded")
    db.execute("""CREATE TEMP TABLE frequent AS SELECT k1,k2,count(*) AS n
        FROM edit_landmark GROUP BY k1,k2 HAVING n>256""")
    db.execute("CREATE UNIQUE INDEX frequent_keys ON frequent(k1,k2)")
    frequent=db.execute("SELECT count(*) FROM frequent").fetchone()[0]
    work=0
    for sha, in db.execute("SELECT sha FROM feature ORDER BY sha"):
        votes={}
        for ordinal,k1,k2 in db.execute("SELECT ordinal,k1,k2 FROM edit_landmark WHERE sha=?",(sha,)):
            for other,at in db.execute("""SELECT b.sha,b.ordinal FROM edit_landmark b
                WHERE b.k1 BETWEEN ? AND ? AND b.k2 BETWEEN ? AND ? AND b.sha>?
                AND NOT EXISTS(SELECT 1 FROM frequent f WHERE f.k1=b.k1 AND f.k2=b.k2)""",(k1-1,k1+1,k2-1,k2+1,sha)):
                work+=1;require(work<=max_work,"Audio edit index join budget exceeded")
                item=votes.setdefault(other,[set(),set()])
                item[0].add(ordinal);item[1].add(at)
        for other,(left,right) in votes.items():
            support=min(len(left),len(right))
            if support<2:continue
            db.execute("""INSERT INTO edit_candidate SELECT min(a.id,b.id),max(a.id,b.id),?
                FROM file a JOIN file b WHERE a.sha=? AND b.sha=?""",(support,sha,other))
        require(db.execute("SELECT count(*) FROM edit_candidate").fetchone()[0]<=max_pairs,"Audio edit candidate budget exceeded")
    return {"landmarks":landmarks,"posting_work":work,"frequent_keys_skipped":frequent,
        "approximate_retrieval":True,"candidates":db.execute("SELECT count(*) FROM edit_candidate").fetchone()[0]}

def verify(db,max_work=200_000_000):
    work=0;verified=0
    for a,b,ls,rs,ln,lp,rn,rp in db.execute("""SELECT c.a,c.b,l.sha,r.sha,x.frames,x.payload,y.frames,y.payload
        FROM edit_candidate c JOIN file l ON l.id=c.a JOIN file r ON r.id=c.b
        JOIN feature x ON x.sha=l.sha JOIN feature y ON y.sha=r.sha ORDER BY c.a,c.b"""):
        require(work<max_work,"Audio edit total verification budget exhausted")
        x=unpack(ls,ln,lp);y=unpack(rs,rn,rp)
        forward=review(x,y,min(20_000_000,max_work-work));work+=forward["work"]
        require(work<max_work,"Audio edit total verification budget exhausted")
        backward=review(y,x,min(20_000_000,max_work-work));work+=backward["work"]
        if forward["segments"] or backward["segments"]:
            db.execute("INSERT INTO edit_edge VALUES(?,?,?)",(a,b,json.dumps({"review_only":True,
                "mutation_authorized":False,"forward":forward,"backward":backward},allow_nan=False)))
            verified+=int(forward["verified"] or backward["verified"])
    return {"verification_work":work,"verified_pairs":verified}
