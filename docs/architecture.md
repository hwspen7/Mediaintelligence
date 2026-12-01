# Architecture

## Product requirements

The desktop product prioritizes safe file handling, accurate recognition, and efficient CPU execution, in that order. Keep the user interface simple: navigation, task configuration, review results, and history. Do not add decorative system status panels or unimplemented pages.

## Native foundation

The current C++ core has no GUI or machine learning runtime dependencies. Inventory discovery is read-only, records inaccessible paths, rejects linked roots, skips discovered symbolic links and Windows reparse points, and supports cooperative cancellation. It collects metadata in memory and sorts by path. It is not a content verifier or a snapshot of a changing filesystem. Link checks are best effort; a concurrent external process can change a path between checks. File identity and handle-based validation are required before future write operations. Bounded memory, incremental indexing, and secure traversal under concurrent mutation remain future work.

## Planned boundaries

- Inventory and indexing: persistent file identities, metadata, feature caches, incremental changes.
- Recognition: exact equality, perceptual fingerprints, CNN embeddings, geometric verification, video sequence alignment and cross-media retrieval.
- Decision: distinguish exact duplicates, near duplicates, content containment, semantic similarity and unknown results. Never treat semantic similarity alone as a removal decision.
- Runtime: bounded queues, CPU thread budgets, batch inference, cancellation, disk-aware scheduling.
- File transactions: plan, validate, journal, execute, verify, recover. Never silently overwrite. Use a quarantine and explicit review; verify copied content before removing a source. Revalidate file identity at execution time.
- Batch renaming: deterministic previews, Windows name validation, collision checks, paired sidecars, recoverable staged renames.
- Desktop: Qt Widgets on Windows, virtualized results and review controls.
- Python research: ONNX export, independent evaluation and reproducible benchmark datasets.
- Go utilities: optional isolated services when justified by actual needs.

Video library management and network downloads are deferred. The core must not require network access.

## Acceptance gates

Every new module requires automated tests, failure cases and documented limitations. File mutation requires collision, cancellation, process interruption and recovery testing on Windows. Accuracy claims require independent labeled media and difficult negative examples. Performance claims require a documented machine, corpus and workload. Passing a build is not evidence of product readiness.
