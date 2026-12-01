-- Historical schema shape from a83d7ef; generated rows are test fixtures.
PRAGMA application_id=1296649812;
PRAGMA user_version=1;
CREATE TABLE fingerprints(path TEXT PRIMARY KEY, identity TEXT NOT NULL, digest TEXT NOT NULL CHECK(length(digest)=64)) WITHOUT ROWID;
