# Architecture

## Product requirements

Safety takes precedence over recognition accuracy, which takes precedence over processing efficiency. The desktop interface should remain simple: navigation, task configuration, results and history.

## Implemented foundation

Inventory is read-only and extension classification is provisional. It skips discovered links and reparse points, rejects linked directory ancestors, parent traversal and ambiguous Windows paths, reports errors and supports cooperative cancellation. Windows path policy excludes device paths, UNC paths and alternate data stream syntax. Inventory is not a snapshot.

FileReader uses a read-only OS handle and rejects non-regular files and final-component links. Windows denies write and delete sharing while the handle is open; Linux uses no-follow and nonblocking open flags and checks file metadata. File identities include volume, object identifier, size, modification and change timestamps. SHA-256 fingerprints use operating-system CNG or OpenSSL and verify identity before publishing. Exact duplicate detection uses size buckets, bounded parallel hashing, digest buckets and byte equality. Hardlinks are aliases, not additional physical copies. Reports are deterministic and incomplete reports must not authorize mutations.

Rename previews validate Windows filename constraints, reject extension changes, existing destinations, duplicate paths, hardlink aliases and unsafe parents. All entries are withheld if any request is invalid. The simple preview rejects cycles; the separate batch preview supports cycles within one directory. Case-only renames remain unsupported. The preview never reserves paths or modifies files.

## Limitations and safety boundary

The current path checks are best effort, not race-proof traversal through a hostile mutable directory tree. POSIX concurrent writers are not excluded. Metadata checks cannot prove a stable snapshot against every concurrent or privileged mutation. Reports must be revalidated at execution time. File handles and directory capabilities need further Windows-specific testing, including junctions, network volumes, alternate data streams and path replacement. No permanent deletion, move, copy, rename or recovery executor is exposed by the native CLI. An internal Windows-only single-file rename primitive is restricted to local fixed NTFS drives and same-directory operations. It holds directory handles without delete sharing, validates the source handle, rejects hardlinks, flushes an exclusive immutable intent before renaming and holds that journal handle until the operation exits and requests no replacement. Recovery inspection distinguishes an unchanged source, the expected destination, a conflict and an invalid journal. It never retries or rolls back automatically. The internal batch executor uses a flushed immutable manifest, unique staging names and handle-based no-replace moves. Explicit recovery revalidates object identity and SHA-256 at all permitted paths, then stages and publishes either the requested destination set or the original names. Unknown occupants, missing objects, content changes or invalid journals block recovery. The manifest is not authenticated and must be application-owned. Batch execution is limited to 1024 files in one fixed local NTFS directory; this is not an atomic multi-file transaction. This is not a power-loss guarantee or a hostile-filesystem security boundary.

Hash workers are capped at 64; per-worker buffers are bounded, but inventory, candidate lists and report storage scale with file count. Rename collision checks enumerate target directories and are not yet optimized for very large batches. A reusable indexed dispatcher bounds active tasks and propagates cancellation and worker failures. A shared cancellable RAII resource budget limits the explicitly allocated hash and comparison buffers (default 4 MiB per duplicate scan); it does not bound total process memory or SQLite/cryptography allocations. Disk-aware scheduling remains pending. An optional app-owned SQLite fingerprint cache uses WAL and full synchronous writes, rejects unknown database formats, and binds cached digests to complete observed file identity. Exact matches still require byte comparison. Cache keys are not snapshots; adversarial timestamp manipulation can cause candidate misses. The same app-owned database now stores per-root inventory snapshots and generation numbers. A complete scan and per-file identity observation are published in a single SQLite transaction, with added/changed/unchanged/removed counts and stale-row pruning. An incomplete or cancelled refresh rolls back and preserves the previous generation. Snapshot reads are transactional and historical, not live mutation authorization. Refresh currently rescans all paths, holds the database writer transaction during discovery and identity collection, and stores inventory in memory; filesystem notifications, streaming discovery, feature indexes, cache pruning and general database migration remain pending. The cache directory must be controlled by the application; do not open arbitrary user databases or use hostile directories.

## Planned boundaries

- File transactions: durable journal, source and destination identity validation, no-replace publication, verified copy, quarantine, staged rename, recovery and undo.
- Persistent indexing: SQLite, cache invalidation, stable media identities, incremental discovery.
- Runtime: reusable bounded queues, disk-aware scheduling, cancellation propagation, memory and CPU budgets.
- Recognition: perceptual fingerprints, CNN embeddings, geometric verification, video sequence alignment and cross-media retrieval.
- Decision: distinguish exact duplicates, near duplicates, content containment, semantic similarity and unknown results.
- Desktop: Qt Widgets, virtualized results and review controls.
- Python research: ONNX export, independent evaluation and reproducible benchmark datasets.
- Go utilities: optional isolated services when justified.

Video library management and network downloads are deferred. Local processing must not require network access.

## Acceptance gates

Automated tests must pass on Windows and Linux. Mutation support requires fault injection, collision, file replacement, process interruption, low-space and recovery tests on Windows. Recognition metrics require independent labeled media and difficult negatives. Throughput and memory claims require documented hardware and workloads. No maturity percentage is asserted solely from successful compilation.

## Transfer foundation

The internal transfer API supports ordinary-file copies and same-volume relocations between existing local NTFS directories. A durable exclusive intent precedes every change. Copy stages into a newly created exclusive file, flushes its data, compares every byte against the held source handle, preserves creation/access/write timestamps, flushes again and publishes without replacing an existing target. The source is never removed by copy. Named streams, hardlinks, encrypted, compressed, sparse, offline, system and read-only copy sources are rejected. ACLs, extended attributes and every filesystem metadata property are not preserved by this ordinary-file copy; this is not a backup engine. Relocation retains the original NTFS object and rejects cross-volume targets. Copy can target another fixed NTFS volume, but actual separate-volume testing remains a release gate.

Inspection validates the manifest and checks observed content and identities. A matching copy is evidence of equal content, not proof of destination ownership; staging presence alone does not prove that staging was created by this operation. No automatic deletion, cleanup, replay or undo is provided for transfers. Interrupted copies preserve the original and any staging file. Journal checksums detect accidental corruption, not malicious changes. Manifests and target directories must be trusted. The transfer API is not exposed by the CLI.
