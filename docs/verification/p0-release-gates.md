# P0 mixed-library and archive release gates

## Mixed-library execution

`intelligence/library_intelligence/scale_library_review.py` stages a native read-only inventory, including
primary-stream SHA-256 and file identity, into a new SQLite database. Sparse
mode unions independent image CNN, rotated/region RGB, perceptual-hash,
video CNN anchor and video spatial/crop anchor retrieval channels. An
optional independent secondary CNN adds another image channel. Candidate
IDs and selected block pairs are stored separately from native evidence.
The native `--verify-subset` mode only verifies bounded subsets of original
paths; it never copies the originals or labels forced comparisons as
retrieval successes. Reference mode schedules every block pair but still
uses the native candidate filters. All sources and namespace membership
are rechecked before publication. The database is complete only after
the final marker and complete block coverage. A failed run is not evidence
for archive proposals.

Global near groups require every cross pair to have direct full evidence;
exact groups require directly verified byte-equality edges. Both are bounded
disjoint cliques, not exhaustive grouping of unlimited same-hash members.
Representatives in the disk path are stable ordinals, not a quality-optimal
choice. Sparse mode has explicit candidate/tile budgets and per-video
sample limits; one file can require substantial memory. Multiple passes
and process/model startup per tile remain performance costs. Persistent
graphs are approximate and may lose connectivity after deletion. No
million-file mixed-media performance, production recall, or atomic OS
snapshot is claimed. No automatic retry after incomplete publication.

## Independent accuracy

The acceptance CSV contains:

`left,right,media,relation,stratum,left_sha256,right_sha256,left_start_ms,left_end_ms,right_start_ms,right_end_ms`

Paths are relative to the read-only corpus. Media is image or video;
relation is full, partial or unrelated. A video partial row requires
independent half-open millisecond intervals on both videos; other rows
leave those four fields empty. Never use unannotated pairs as negatives.
Labels must be obtained independently of the engine, with disjoint tuning
and holdout media identities and authorized data. A DISC21 copy label is
not automatically a whole duplicate; FIVR Duplicate Scene and VCDB
partial-copy labels are not whole-file duplicate labels either. Sources:
https://ai.meta.com/datasets/disc21-dataset/
https://ndd.iti.gr/fivr/
https://fvl.fudan.edu.cn/dataset/vcdb/list.htm

The provisional gate requires per media type at least 1000 full, 200
partial and 1000 unrelated pairs and 1000 distinct source digests; separate
full-duplicate and copy-detection precision, recall and F1 >= .95, candidate
recall >= .98, and video localization recall at bilateral IoU .50 >= .90.
Results are stratified. This is a labeled-pair gate, not exhaustive retrieval
mAP or a claim of statistically independent pairs. The code cannot establish
annotation correctness or permission to acquire a corpus; those remain
external prerequisites. No threshold is tuned against the acceptance set.

## Archive

`media_cli` and `media_library_review` remain read-only. A separate
`media_archive_review` executable exposes private quarantine init,
digest-bound preview, apply, undo-preview and undo. Exact mode rechecks
byte equality with a distinct keeper; visual-review mode is explicitly
manual and requires the operator to accept the visual relationship.
Keeper digest and identity plus transfer-plan digest are included in
approval. The existing native transfer receipt and independent history
anchor remain authoritative. Source/keeper validation is point-in-time,
not a lock against all other code running as the same user. Quarantine
is same-volume NTFS only; no permanent deletion or overwrite.

`intelligence/library_intelligence/archive_review_plan.py` turns a completed database's exact or
near group into a read-only proposal, requires the complete proposal SHA
and explicit request IDs before executing, and requires a second visual
review acknowledgement for near groups. The batch is sequential, not an
atomic multi-file transaction. Completed receipts are retained and a
progress JSONL records the anchor after each file. Ambiguous enrollment,
stale evidence or collision stops work. Reconcile the native receipt
and independently retained anchor before retry; never replay blindly.

## Combined qualification

Build Release using the existing ONNX/HNSW configuration. Run
`validation/library_integrity/verify_p0_workflows.py --build <build> --repo <repo> --scratch <scratch>
--ffmpeg <ffmpeg> --output <new-json>`.

It checks disposable exact archive/undo, invalid and stale approval,
replay rejection, mixed reference/sparse cross-block retrieval and
proposal-to-quarantine-to-undo, then the existing comprehensive algorithm
regression. Optional `--dataset --pairs --provenance` enables independent
accuracy; optional `--scale-dataset` enables an initial 10,000 real mixed
media gate with at least 1000 each image/video and records elapsed time
and throughput. These are provisional acceptance sizes; no minimum
throughput or million-file requirement has been verified. `--require-release`
requires all three evidence categories. `--skip-baseline` is a fixture-only
diagnostic and cannot produce release acceptance.

Missing real datasets or unexecuted native tests must never be reported
as a P0 pass. CI includes portable logic tests, Python syntax checks and
strict native AI/ archive compilation; the full native fixture gate must
run on the user's Windows environment.
