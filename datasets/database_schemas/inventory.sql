-- Historical schema shape from 440b8d5; generated rows are test fixtures.
PRAGMA application_id=1296649812;
PRAGMA user_version=1;
CREATE TABLE fingerprints(path TEXT PRIMARY KEY, identity TEXT NOT NULL, digest TEXT NOT NULL CHECK(length(digest)=64)) WITHOUT ROWID;
CREATE TABLE media_roots(root TEXT PRIMARY KEY, generation INTEGER NOT NULL CHECK(generation>0)) WITHOUT ROWID;
CREATE TABLE media_inventory(root TEXT NOT NULL REFERENCES media_roots(root), path TEXT NOT NULL,kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 2), size TEXT NOT NULL,identity TEXT NOT NULL, generation INTEGER NOT NULL CHECK(generation>0),PRIMARY KEY(root,path)) WITHOUT ROWID;
