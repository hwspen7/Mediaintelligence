# Foundation acceptance matrix

No component is production-certified solely because its CI passes. The table distinguishes implemented mechanisms from unresolved release gates.

| Domain | Implemented mechanism | Remaining gate |
| --- | --- | --- |
| Trusted workspace | Exclusive private directory creation, exact owner and protected ACL validation, managed cache/model/receipt/diagnostics/temp layout, strict reopen; enforced for recovery claims and worker directories; managed CLI indexing uses private cache and diagnostics | Model and temporary store integration, hostile parent defense |
| Transaction history | DPAPI path-bound intents, recovery catalog, optional single-use action-bound recovery claims and completion receipts | Mandatory application approval path, full history integration and receipt-store rollback/deletion resistance |
| Decoder isolation | Digest-pinned workers, Windows Job Object, explicit shared-memory handle list, clean environment, runtime mitigations checked before media mapping, bounded 24-bit BMP-to-RGB decoder IPC | Creation-time mitigation compatibility, restricted identity, filesystem/network isolation, broader production decoding |
| Metadata | Primary stream bytes, timestamp/attribute verification, owner/group/DACL evidence and named stream inventory, Linux extended attribute value hashes, copy recovery metadata comparison | Full NTFS stream, SACL, extended attribute and archival copy policy |
| Storage faults | Capacity preflight, native error classification and fail-closed write checks | Actual full volume, device removal, ACL and I/O fault integration tests |
| Global resources | Shared buffer and volume admission, copy buffer reservation, global 64-worker admission and exact fail-fast reader handle reservations | Process-wide RSS, other OS handles and third-party thread limits |
| Integrity | Digest-pinned artifact validation, stable primary-stream and metadata audit, default verified candidate-cache digests | Integrate operation-wide authenticated audit records |
| Database maintenance | Schema/integrity checks, scoped pruning, page and payload accounting, SQLite page quota, SQLITE_FULL rollback fixture, passive checkpoint, explicit VACUUM and isolated rebuild without touching the original | Physical disk quota/fault tests and verified promotion remain open |
| Hardware | Logical CPU/memory/AVX2/capacity, best-effort Windows volume extents and NVMe/seek-penalty detection | Independent real-device tests, CPU cache topology and non-Windows device discovery |
| Scheduling | CPU/memory and detected storage-aware CLI admission, safe runtime limit changes and default duplicate-scan memory pressure feedback with hysteresis | CPU/I/O latency feedback, priority policy and shared physical-disk scheduling across volumes |
| Diagnostics | Structured storage error classification, bounded path-free persistent index/rebuild start and result records | Complete operation correlation, detailed error chains, audit authentication and retention policy |
| Tasks | Synchronized lifecycle, controlled parallel work-item admission, cooperative pause/resume/cancellation, in-flight completion accounting, manifest-bound durable feature job checkpoints | Integrate actual inference and other engines; process-kill checkpoint fixtures |
| Features | Content/model/preprocessing/dimension keyed SQLite BLOBs, atomic quota-bound batches and cursor commits, streaming exact top-k with deterministic ties | ANN index, physical quota, migration and real inference |
| Model integrity | Trusted expected size and SHA-256 check, canonical P-256 signed manifest verified against independently pinned public key | Production key provisioning, secure model loader, format/operator limits |
| Numerics | Bounded finite feature validation, stable norm/cosine, canonical encoding | Inference integration and independent numerical corpus |
| Fuzzing | Coverage-guided image-header and feature payload smoke and extended campaign workflow | Complete decoder fuzzing and longer verified campaigns |
| Benchmarking | Generated file fixture, independent pair-membership oracle, cold/warm timings and peak RSS, extended 100k/1M workflow and local soak runner; 100k synthetic Linux workload passed in verified-cache mode; dedicated 1M strict workload workflow | Verify 1M workload and actual 72-hour run; representative real media and peak handle tracking |
| Dependencies | CI actions pinned by commit SHA, configured native SPDX inventory and build artifact digest retained by CI, legacy exact-pin OSV review workflow | Transitive SBOM, native/legacy dependency locking, complete vulnerability and license review, signed distribution |

Mutations remain internal. The worker mechanism is resource containment, not a hostile-code sandbox. A metadata mismatch must reject copy rather than silently weakening permissions. Recorded recovery binds a fresh request ID and expected encrypted journal digest to a durable exclusive DPAPI-protected claim. The completion marker is separate; an interrupted claim is ambiguous and cannot be retried with the same ID. The internal unrecorded recovery entrypoints remain available for trusted reconciliation. This does not prevent deletion/rollback of the receipt store or same-user forgery. No automatic permanent deletion is authorized.

## Extended foundation

| Domain | Implemented | Remaining |
| --- | --- | --- |
| External memory | Disk-backed exact grouping and generation-bound result pages | Million-file external path, parallel pipeline and disk quota |
| Data consistency | Atomic duplicate result publication, rollback and stale cursor rejection | Filesystem snapshot semantics and multi-process stress |
| Fault injection | External candidate, member and pre-commit failure checkpoints, page-capacity and independent abrupt process-exit fixtures | Physical disk fault and systematic native system-call failure injection |
| Deterministic execution | Stable digest/path traversal and object-key paging | Cross-platform ordering and numeric inference reproducibility |
| Backpressure | Bounded cancellable FIFO in external scan pipeline | Weighted bytes, multi-worker stage scheduling |
| Binary protocol | Bounded little-endian framed RGB response and CRC32C, parser fuzzing | Request framing and authenticated protocol for untrusted transport |
| Capability security | Explicit initial-plan approval and durable single-use receipt, action and digest binding | All app mutation entrypoints mandatory, OS sandbox |
| Evidence verification | Path-bound authenticated claim/completion validation and exact action/plan evidence | Append-only history with independently anchored tip |
| Configuration | Typed bounded settings, transactional compare-and-swap, external database page limit | UI, all-engine integration and independent Windows connection policy |
| Schema migration | Atomic additive migration from prior cache schema, strict complete current schema, reject future schemas | Migration crash and full historical fixture corpus |
| Storage topology | Windows volume identity and physical disk mapping, shared disk admission for registered volumes | Dynamic topology invalidation, removable devices, Linux physical mapping and real multi-disk validation |
| Performance regression | Independent external group oracle, automatic latency/RSS gates and evidence retention | Establish repeated hardware-specific baseline, real media and million-file external path |
