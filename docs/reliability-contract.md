# Native foundation reliability contract

The product must prioritize preservation of user data over convenience and throughput.
A green build or an isolated stress fixture does not prove production reliability.

## Invariants

| Invariant | Current enforcement | Release condition |
| --- | --- | --- |
| No silent overwrite | Exclusive staging and no-replace publication | Exercise target collisions at all mutation checkpoints |
| No permanent removal | No permanent-delete operation in the native core | Keep removal disabled until approved quarantine and recovery workflow is independently validated |
| No incomplete duplicate group publication | Reject incomplete inventories; suppress groups on candidate failure | Exercise stale files, incomplete scans, repeated paths and injected read faults |
| Exact comparison evidence | Full primary-stream byte comparison | Expose scope of evidence; do not treat primary-stream equality as equality of metadata or alternate streams |
| Recoverable namespace changes | Durable intent and observed file identity | Exercise interrupted execution, rollback, external changes and actual filesystem failures |
| Consistent media index | SQLite transaction, generation-bound pagination | Exercise abort, cancellation, child-process interruption, concurrent access, database-full and corrupt database |
| Bounded resource admission | Working-buffer reservations, FIFO volume admission, streaming traversal | Measure process RSS, thread count, open handles, disk queue depth and latency under sustained workload |
| No silent event loss assumption | Directory notifications invalidate roots rather than directly changing rows | Reconcile initially, after errors/overflow and periodically |

## Supported execution boundary

Mutations are internal APIs for ordinary files on fixed local NTFS volumes.
Cross-volume relocation, automatic deletion of partial files, authenticated journal
replay, hostile directory trees, and general backup/metadata preservation are not
approved capabilities. The Windows mutex coordinates cooperating application
processes, not independent filesystem users or malicious local processes.
Journals must originate from trusted application-controlled locations.
The database is a reconstructible observation cache, not an authoritative source
of permission to mutate media.

## Release gates

- Windows and Linux native test suites plus repeated ASan/UBSan tests.
- Windows-specific execution and recovery tests with process termination and
  late collisions. Linux fail-closed tests do not validate Windows mutations.
- Independent tests on actual NTFS volumes for disk-full, access denial,
  disk removal, read/write faults, junctions, short names, long paths,
  alternate streams, and abrupt power loss.
- Measured 100,000-file and 1,000,000-file workloads, bounded-memory duplicate
  grouping, large transaction batches, and a 72-hour sustained workload.
- Independent labeled image/video corpora and adversarial decoder/model inputs
  before enabling recognition-based organization.
- Explicit review of dependency provenance, licensing, packaging, update
  integrity, structured diagnostics, privacy, and filesystem permissions.

These are release criteria, not completed test results. Keep user-facing
mutation entrypoints disabled while any applicable safety gate remains open.

The read-only recovery inventory distinguishes authenticated claimed-only
receipts, completed receipts awaiting enrollment, and the independently
anchored prefix. It does not perform recovery or classify an ambiguous
claim as safely completed. Independent anchor storage, claimed-receipt
resolution and real power interruption qualification remain release gates.
