# MediaIntelligence

Project source is licensed under the [MIT License](LICENSE). Dependencies and
media codecs retain their own licenses; a redistributable desktop bundle must
carry the corresponding notices and independently verified license evidence.

A native Windows media management project designed around safety, accuracy, and efficiency. The intended desktop application runs locally on CPU hardware without requiring a GPU.

## Implemented foundation

- Read-only recursive media inventory with deterministic ordering, cancellation and error reporting.
- Operating-system file handles and file identity validation.
- SHA-256 candidate fingerprinting using Windows CNG or OpenSSL.
- Exact duplicate grouping with full byte comparison, hardlink alias exclusion and bounded hashing concurrency.
- Windows recursive directory invalidation watcher with overlapped I/O, bounded buffer, cancellation and full-rescan signaling.
- User-scoped Windows DPAPI protection for transaction intent journals, bound to their normalized path; legacy plaintext requires manual reconciliation.
- Read-only unified recovery catalog for rename, batch and transfer journals.
- Streaming discovery with synchronous backpressure and transactional persistent per-root media inventory snapshots, generation-bound keyset pagination, incremental change accounting and removal pruning.
- Optional persistent fingerprint cache using Windows system SQLite or Linux SQLite, with file identity validation and independent byte verification on exact matches.
- Internal verified copy and same-volume cross-directory relocation with exclusive staging, no-replace publication and read-only intent inspection. Copies preserve the source and basic timestamps; explicit same-volume relocation undo/replay, pre-staging copy replay and restricted quarantine are supported. General backup, cross-volume moves and automatic transfer recovery remain unsupported.
- Process-wide FIFO volume-aware I/O admission for exact duplicate detection and a fail-fast native mutation gate with Windows cross-process exclusion.
- Shared cancellable working-buffer budget with RAII reservations for hashing and exact comparison.
- Reusable parallel index dispatch with cooperative cancellation and worker exception propagation.
- Read-only rename previews with Windows filename validation, collision rejection and source identity capture.
- Restricted internal Windows NTFS single-file rename primitive with a flushed, exclusive intent journal, no-replace handle-based rename and read-only recovery inspection. It is not exposed in the CLI.
- Restricted internal same-directory NTFS batch rename with cyclic names, durable intent, staged no-replace moves, explicit resume and undo, and read-only conflict inspection. Limited to 1024 files; general archive and cross-volume operations remain unsupported.

The native CLI never copies, moves, deletes or renames user files. Results are point-in-time evidence, not authorization to remove files. The original Python scripts are reference material only and are not approved for production file operations.

## Build and test

Install a C++23-capable compiler and CMake 3.24 or newer. On Windows, use Visual Studio with the Desktop development with C++ workload. Linux development requires OpenSSL and SQLite development headers and libraries.

```powershell
cmake --preset native
cmake --build --preset native --parallel
ctest --preset native
.\build\native\Release\media_cli.exe scan "D:\Photos"
.\build\native\Release\media_cli.exe duplicates "D:\Photos" 4
.\build\native\Release\media_cli.exe rename-preview "D:\Photos\IMG_001.jpg" "Travel_001.jpg"
```

Linux single-configuration builds normally place the CLI at `build/native/media_cli`. Nonzero exit codes indicate an invalid command or incomplete operation.

## Product direction

C++ is the primary implementation language. Python supports model development and evaluation; Go is reserved for optional future network and background utilities. Qt Widgets will provide a simple Windows desktop interface. Near-duplicate recognition, general transactional file execution, filesystem notification and streaming duplicate search, video library management, and link downloading are not yet implemented.

See [architecture](docs/system_architecture/architecture.md) and [verification](docs/verification/testing.md) for boundaries and acceptance requirements.

## Original project

The existing Python implementation and model assets remain migration references. The imported README identified [duplicate_image_detection](https://github.com/jeffRao/duplicate_image_detection) as the upstream project. Source and model redistribution permissions must be confirmed before public distribution.

## Foundation acceptance

See [Foundation acceptance matrix](docs/verification/foundation-acceptance.md) for implemented mechanisms and unresolved release gates. The native benchmark creates isolated generated fixtures and reports JSON timings and exact-group correctness. The optional Clang fuzz target exercises image header parsing and feature payload validation.

The default exact duplicate policy independently rehashes equal-size candidates even with a fingerprint cache. See [candidate cache trust](docs/security_contracts/cache-trust.md), [decoder boundary](docs/security_contracts/decoder-boundary.md), [metadata audit](docs/security_contracts/metadata-audit.md), [feature checkpoints](docs/system_architecture/feature-checkpoints.md), and [resource pressure](docs/system_architecture/resource-pressure.md). The dedicated million-file workflow retains a machine-readable result only if the complete group-membership oracle and verified-cache count pass. The 72-hour soak remains a separately executed acceptance gate.
