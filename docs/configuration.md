# Configuration and schema migration

The cache stores a typed settings row with a monotonic generation. Saves validate the complete value and compare the expected generation in the same writer transaction. A stale writer or invalid configuration is rejected. The external CLI applies the configured database page ceiling; this does not cover WAL or all physical allocations.

The previously unversioned additive table set used SQLite user_version 1. The new complete schema uses user_version 2 as an internal on-disk compatibility marker, not a product version. Existing recognized tables are validated before migration; the new tables and marker are committed atomically. A current schema missing any required table or an unknown future schema is rejected. The previous executable cannot open migrated caches. The cache is derived data; retain a backup before downgrading the software. No media data is migrated or changed.

Windows database header preflight retains the existing conservative read-sharing policy: opening a second independent cache object while a writable connection is open can fail with a sharing violation. Same-instance concurrent saves and stale saves across sequential reopen are supported and tested. Simultaneous independent connections are not a supported cross-platform contract; a future dedicated database-open policy must not weaken the default media reader.

A test-only subprocess exits after staging the current schema marker but before COMMIT. The parent verifies the old schema marker and absence of the staged table, then retries migration and verifies a previously cached fingerprint. This tests transactional migration rollback, not power-loss durability on every filesystem or a corpus of all historical schemas.
