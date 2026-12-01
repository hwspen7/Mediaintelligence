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

Implementation and acceptance are separate. The restricted-token Windows decoder remains a release blocker.

| Domain | Implemented and evidenced | Remaining |
| --- | --- | --- |
| Capability security | Release-only approved recorded mutation API; restricted-token decoder and startup diagnostic events committed | Windows decoder startup timeout; AppContainer or equivalent file-read/network isolation; trusted consent UI |
| Fault injection | Native I/O and allocation fixtures; abrupt process exits; real kernel ENOSPC in disposable 128 MiB tmpfs passed | Physical device removal and failure; systematic allocation failure coverage |
| Evidence verification | DPAPI ordered history and externally supplied anchor; recorded execute/recover required by release API | Independent trusted anchor persistence, crash reconciliation and retention/rollover; release-only Windows verification |
| Data consistency | Atomic generation publication, trusted-shared SQLite, four-process CAS passed on Windows and Linux | Filesystem-wide consistent snapshot provider |
| Storage topology | Physical mapping and admission, sampled volume identity revalidation, isolated kernel filesystem-capacity recovery | Actual multi-disk hardware and hotplug; Linux physical topology |
| Backpressure | Weighted queues, coordinated cancellation; generated large BMP and small natural-photo workloads passed | Long-running and larger diverse video/photo concurrency |
| External memory | Million-file external gate passed; ten-million-file entrypoint with 64 GiB preflight; bounded filesystem capacity fixture passed | Actual ten-million-file run; physical Windows workspace quota |
| Binary protocol | Bidirectional CRC32C and nonce binding; abnormal worker and explicit startup acknowledgement fixtures committed | Windows abnormal-worker execution and strict token startup; full hostile-worker isolation |
| Configuration | Central workspace settings authority for index, rebuild and both native exact duplicate engines; Linux and natural-media dual-platform tests passed | Future inference/UI and additional engine settings, aggregate workspace quotas |
| Schema migration | Six historical table-shape fixtures, abrupt-exit migration rollback; Linux and Windows migration tests passed | Archived real-world databases and physical power-loss qualification |
| Deterministic execution | Natural-media exact membership canonical digest identical across both native platforms and both engines | Actual AI inference reproducibility and semantic matching |
| Performance regression | 100k and million external gates, same-run generated BMP comparison, pinned natural-photo corpus passed | Diverse natural video, actual ten-million-file and 72-hour soak; short soak harness CI pending |

The serial external 100,000-file acceptance run reported 23.2453 s compute, 2.435 s paging and 20,250,624 bytes peak RSS. The parallel candidate pipeline run reported 27.8158 s, 2.76214 s and 24,350,720 bytes. The subsequent compound-key paging run reported 12.1249 s, 0.0757607 s and 23,748,608 bytes. All three passed exact pair membership and resource gates. These are separate CI runners, not a controlled hardware comparison. The earlier in-memory million-file run is not external-memory validation.

The million-file external run at commit 3fda5e5 passed with 500,000 exact pairs, 231.195 s compute, 0.695611 s paging and 25,718,784 bytes peak RSS. The controlled large-media workflow at 107cb67 passed four generated 128-file BMP workloads (402,660,096 bytes each); median compute was 0.297799 s with one worker and 0.190887 s with eight workers. Both are synthetic workload results, not natural-media model evaluation.

The natural-photo workflow (46742816733) passed on Windows and Linux at 3bbe404: 81 files, five duplicate groups and 80 members, 12 total executions across both native engines and 1/8/1 requested workers. Canonical membership SHA-256: a9752ca09ea828659d50045b62026ddbe8866b22b540224d0e9d886a0951993e. The isolated filesystem workflow (46743399867) passed at cf0c1f9: kernel ENOSPC observed during a candidate transaction; prior generation preserved; 514 members verified after capacity restoration. Neither is a real physical-device or AI inference test. The last completed Windows native runs still report a decoder startup timeout; diagnostic event revision a926923 requires Windows rerun evidence. No release is authorized.
