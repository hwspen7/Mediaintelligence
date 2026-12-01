# Foundation acceptance matrix

No component is production-certified solely because its CI passes. The table distinguishes implemented mechanisms from unresolved release gates.

| Domain | Implemented mechanism | Remaining gate |
| --- | --- | --- |
| Trusted workspace | Exclusive private directory creation, exact owner and protected ACL validation, managed cache/model/receipt/diagnostics/temp layout, strict reopen; enforced for recovery claims and worker directories; managed CLI indexing uses private cache and diagnostics | Model and temporary store integration, hostile parent defense |
| Transaction history | DPAPI path-bound intents, recovery catalog, single-use action-bound recovery claims and completion receipts, release-only approval boundary and optional externally anchored completed-receipt chain | Automatic history enrollment and independent anchor storage |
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
| Benchmarking | Generated file fixture, independent pair-membership oracle, cold/warm timings and peak RSS, extended 100k/1M workflow and local soak runner; 100k synthetic Linux workload passed in verified-cache mode; dedicated 1M strict workload workflow | In-memory 1M passed; verify external 1M and actual 72-hour run; representative real media and peak handle tracking |
| Dependencies | CI actions pinned by commit SHA, configured native SPDX inventory and build artifact digest retained by CI, legacy exact-pin OSV review workflow | Transitive SBOM, native/legacy dependency locking, complete vulnerability and license review, signed distribution |

Mutations remain internal. The worker mechanism is resource containment, not a hostile-code sandbox. A metadata mismatch must reject copy rather than silently weakening permissions. Recorded recovery binds a fresh request ID and expected encrypted journal digest to a durable exclusive DPAPI-protected claim. The completion marker is separate; an interrupted claim is ambiguous and cannot be retried with the same ID. Unrecorded mutation and recovery entrypoints are retained only in test-enabled builds; release-only builds require explicit approval or recovery requests. This does not prevent deletion/rollback of the receipt store or same-user forgery. No automatic permanent deletion is authorized.

## Extended foundation

Mechanism status below describes the committed implementation, not a claim that the latest revision has passed every pending CI run.

| Domain | Implemented | Remaining |
| --- | --- | --- |
| Capability security | Approved batch/transfer execution and recovery; unapproved entrypoints omitted in release-only build; digest/action-bound claims | OS least-privilege sandbox, independently trusted approval UI and actual adversarial sandbox tests |
| Fault injection | Test-build native short reads/writes, I/O errors, premature EOF, hash allocation failure; capacity, process-exit and migration checkpoints | Actual disk removal, physical capacity exhaustion, systematic allocator and all-call coverage |
| Evidence verification | DPAPI claim/completion validation, exclusive ordered history and externally supplied count/tip verification | Automatic operation enrollment, independent anchor persistence, reconciliation and rollover |
| Data consistency | Atomic generation publication, stale cursor rejection, opt-in trusted shared SQLite connections and snapshot-isolation fixtures | Multi-process contention stress and filesystem-wide snapshot provider |
| Storage topology | Known physical disk mapping, shared disk admission, sampled source/target volume and known mapping revalidation | Physical hotplug/device failure validation and Linux physical topology |
| Backpressure | Byte-weighted bounded input/output queues, scanner/hash pool/writer cancellation and join-before-rollback | Weighted allocator overhead, large real-media and adversarial concurrent workload validation |
| External memory | Parallel candidate hashing, disk-backed groups, serial exact byte verification, compound-key paging, logical page ceiling and free-space reserve | Verify million-file external run, ten-million-file provisioned workload and hard physical quota |
| Binary protocol | Bounded bidirectional frames, CRC32C and fresh 128-bit request nonce binding | Malicious worker isolation, cryptographic authentication for untrusted transport and abnormal-worker corpus |
| Configuration | Validated durable generation CAS, per-job hash/I/O/page settings | Central configuration across all engines and UI |
| Schema migration | Atomic schema migration, strict recognition and abrupt-exit rollback fixture | Full historical fixture corpus and real power-loss tests |
| Deterministic execution | Stable digest/path ordering, generation paging, serial/parallel reference membership tests | Cross-platform canonical ordering and actual inference reproducibility |
| Performance regression | Independent pair oracle, latency/RSS gates and retained 100k evidence, million external workflow | Repeat hardware-calibrated baselines, actual million/ten-million external results, real media and 72-hour soak |

The serial external 100,000-file acceptance run reported 23.2453 s compute, 2.435 s paging and 20,250,624 bytes peak RSS. The parallel candidate pipeline run reported 27.8158 s, 2.76214 s and 24,350,720 bytes. The subsequent compound-key paging run reported 12.1249 s, 0.0757607 s and 23,748,608 bytes. All three passed exact pair membership and resource gates. These are separate CI runners, not a controlled hardware comparison. The earlier in-memory million-file run is not external-memory validation.
