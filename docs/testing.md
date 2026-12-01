# Verification and failure scenarios

Every native change is compiled with warnings treated as errors on Windows and Linux. Linux also runs AddressSanitizer and UndefinedBehaviorSanitizer with three repetitions of every test. CTest runs independent inventory, foundation, stress, transaction, cache, batch, budget, transfer, index, stream, recovery catalog, scheduler, process gate, watcher and database crash executables.

## Automated scenarios

| Area | Scenario |
| --- | --- |
| Runtime | 8192 indexed tasks, exactly-once dispatch, worker budget, cancellation, injected worker exception, empty workload |
| Exact recognition | 512 files in 128 directories, equal-size negatives, cross-extension copies, deterministic serial and parallel results |
| File identity | Replacement by a different file containing identical bytes |
| File access | Locked file and alternate stream path rejection on Windows, FIFO on Linux, direct and ancestor symbolic links where supported, parent traversal rejection |
| Rename planning | Existing directory, invalid names, case collisions, stale identity, hardlink aliases |
| Windows transaction | Normal rename, existing destination, destination created after intent flush, journal collision and deletion prevention, stale source, hardlinks |
| Process interruption | Child process exits immediately after durable intent and immediately after rename; parent verifies journal classification and preserved content |
| Journal integrity | Invalid trailing data and recovery conflict |
| Persistent cache | Cold/warm lookup, reopen, parallel readers, file replacement, modification, cancellation, foreign header, unrelated file and empty database rejection, exact duplicate parity |
| Windows batch rename | Three-file cycle, apply, undo, idempotent recovery, real process exits after intent/staging/publication, unknown occupants, stale plans, invalid names, corrupt manifest, cancellation | 
| Resource budget | 4096 contending tasks, reservation high-water mark, move semantics, exception release, oversized requests, cancellation while blocked, duplicate parity under a two-block budget |
| Windows transfer | Multi-block and empty copy, same-volume relocation, real child-process exits at four checkpoints, existing destination and staging collision, late collision, cancellation, injected write-stage failure, named stream rejection, corrupt manifest, pre-staging replay, partial replay rejection, idempotent relocation undo/reapply, undo collision and quarantine restore |
| Media inventory index | Initial and unchanged scans, added/changed/removed accounting, Unicode, independent roots, empty snapshots, cancelled and missing-root refresh preservation, reopen, 1024-file bulk refresh, mid-transaction injected failure and cancellation after staged writes, rollback row parity, subsequent successful refresh, generation-bound page parity, stale cursor rejection, empty and unknown roots, page limits, database-inside-root rejection |
| Streaming discovery | 2048 files across 64 directories, collected scan parity, visitor cancellation, stop token, visitor exception, depth cap, bounded error details and streaming database refresh parity |
| Recovery catalog | Mixed journal kinds, malformed records, ignored staging files, read-only byte preservation, visitor cancellation and unsupported platform classification |
| I/O admission and mutation gate | 4096 mixed-volume requests, global and per-volume bounds, duplicate volume identifiers, bounded queue rejection, cancellation, FIFO blocking, lease moves, concurrent and reentrant mutation rejection, exception release |
| Process coordination | Actual child-process exclusion, release and abandoned-owner recovery on Windows, recursion rejection on Linux |
| Duplicate publication | Repeated path rejection, incomplete inventory rejection and suppression of all groups after a candidate disappears |
| Cancellation regression | 128 repeated concurrent cancellation workloads, direct external stop observation and pre-cancelled workload |
| Native directory watcher | Idle timeout, recursive creation, rename, write, rearm, pre-cancellation, pending cancellation, missing and non-directory roots; unsupported platforms reject construction |
| Database process interruption | Child exits after 257 staged writes; reopen and compare every committed row; child exits after commit without destructors; verify durable generation and subsequent refresh |
| Unsupported platform | Mutation fails closed on Linux |

Fixtures are generated in isolated temporary directories. No test touches user media. Symlink and hardlink fixtures report when unavailable. The Windows transaction tests require local NTFS.

## Remaining release gates

Power-loss durability is not established by process termination. Test disk exhaustion, filesystem errors, denied ACLs, junction replacement, network and removable volumes, extended-length paths, alternate streams, concurrent external changes, actual abrupt power loss on dedicated hardware, large batches, rollback and undo before enabling general mutations. Measure peak memory, throughput and long-duration stability using representative libraries. Independent image and video recognition datasets remain required. The intent checksum detects accidental corruption, not malicious modification; recovery inspection is advisory and never executes an operation.

Additional adversarial fixtures exercise Windows ancestor rename exclusion during reads, cache hardlink rejection, unexpected database triggers and altered table schema. Protected journal tests exercise path substitution, malformed envelopes, tampering and maximum permitted plaintext length.

The bounded image probe test covers five image format headers, every truncation of the fixtures, malformed JPEG segments, PNG CRC failure, dimension and pixel limits, and 10000 deterministic random malformed-input trials. This is not a coverage-guided fuzz campaign or full decoder validation.
