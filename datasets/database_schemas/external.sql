-- Historical schema shape from 69269cd; generated rows are test fixtures.
PRAGMA application_id=1296649812;
PRAGMA user_version=1;
CREATE TABLE fingerprints(path TEXT PRIMARY KEY, identity TEXT NOT NULL, digest TEXT NOT NULL CHECK(length(digest)=64)) WITHOUT ROWID;
CREATE TABLE media_roots(root TEXT PRIMARY KEY, generation INTEGER NOT NULL CHECK(generation>0)) WITHOUT ROWID;
CREATE TABLE media_diagnostics(sequence INTEGER PRIMARY KEY CHECK(sequence>0),operation INTEGER NOT NULL CHECK(operation BETWEEN 0 AND 1),outcome INTEGER NOT NULL CHECK(outcome BETWEEN 0 AND 3),items INTEGER NOT NULL CHECK(items>=0),elapsed INTEGER NOT NULL CHECK(elapsed>=0),native_code INTEGER NOT NULL) WITHOUT ROWID;
CREATE TABLE media_feature_jobs(id TEXT PRIMARY KEY,manifest TEXT NOT NULL CHECK(length(manifest)=64),total INTEGER NOT NULL CHECK(total BETWEEN 1 AND 100000),completed INTEGER NOT NULL CHECK(completed BETWEEN 0 AND total)) WITHOUT ROWID;
CREATE TABLE media_external_state(id INTEGER PRIMARY KEY CHECK(id=1),generation INTEGER NOT NULL CHECK(generation>0),root TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE media_external_candidates(digest TEXT NOT NULL,path TEXT NOT NULL,identity TEXT NOT NULL,PRIMARY KEY(digest,path)) WITHOUT ROWID;
CREATE TABLE media_external_members(digest TEXT NOT NULL,object TEXT NOT NULL,path TEXT NOT NULL,identity TEXT NOT NULL,PRIMARY KEY(digest,object)) WITHOUT ROWID;
CREATE TABLE media_features(content TEXT NOT NULL,model TEXT NOT NULL,preprocessing TEXT NOT NULL,dimensions INTEGER NOT NULL CHECK(dimensions BETWEEN 1 AND 65536),payload BLOB NOT NULL CHECK(length(payload)=dimensions*4),PRIMARY KEY(content,model,preprocessing,dimensions)) WITHOUT ROWID;
CREATE TABLE media_inventory(root TEXT NOT NULL REFERENCES media_roots(root), path TEXT NOT NULL,kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 2), size TEXT NOT NULL,identity TEXT NOT NULL, generation INTEGER NOT NULL CHECK(generation>0),PRIMARY KEY(root,path)) WITHOUT ROWID;
