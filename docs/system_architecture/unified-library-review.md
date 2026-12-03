# Unified native library review (bounded preview)

## What has changed

The optional Windows `media_library_review` executable combines verified
primary-stream exact groups, CPU MobileNet embeddings (optional independent second model), HNSW candidate search,
independent rotated/region RGB candidate retrieval, fine luminance and signed gradient verification,
and HNSW frame retrieval followed by the native video alignment engine.

Image embedding and spatial evidence share the same safe decoded pixel view.
The application uses no-capability AppContainer workers for both image and
video decoding. A cached normalized CNN vector is reused only with compatible
model, preprocessing and decoded-pixel identity. The model is explicitly
digest-pinned and must originate from trusted offline export.

## Decision contract

- Exact groups are independent byte-equality evidence, not deletion permission.
- Full image review candidates require CNN cosine >= .90, full RGB score >=
  .97, informative 32x32 luminance structure, luma similarity >= .94 and
  signed gradient cosine >= .90. CNN retrieval uses >= .80 cosine; a separate full-grid HNSW index receives rotated full/region queries and reranks candidates with the exact RGB/aspect-ratio oracle.
- A crop hypothesis and a merely semantic candidate never become a full
  review edge. Flat images require separate review.
- Video candidates are retrieved from 1-second frame features; short candidates
  are reobserved at 250 ms. A full video review edge requires one full spatial
  segment, >= .95 coverage on both sides, texture and temporal variation.
  Segment candidates are kept separate.
- A score-priority disjoint clique requires every member pair to have direct full
  review evidence. Connected components are deliberately not used.
- The output is read-only JSON; no action on any original media is authorized.
  Incomplete scans exit nonzero, and identity/membership changes abort review.
- All thresholds are provisional policies, not empirically calibrated claims.

## Capacity and limitations

The preview caps the library at 4096 media files, total 1-second video
samples at 32768, candidate pairs at 65536 per retrieval pass, output
evidence at 65536 pairs, and video alignment cells at four million per
invocation (262144 per pair). The HNSW graph is reconstructed per invocation.
These are application budgets, not a total process RSS guarantee. ANN top-k
can miss neighbors, and repeated similar frames or exact copies can crowd the
candidate list. The full original library is not an atomic filesystem snapshot.
Long video, arbitrary edits, unsupported codecs, low-information sources and
very large libraries require further work. No million-file near-duplicate
performance or 95% production accuracy has been established.

## Qualification

The existing Python 3.12 qualification entrypoint provisions the pinned CPU
ONNX SDK and HNSW checkout, builds, runs CTest, creates a separate venv with
CPU reference dependencies and exports the existing pinned MobileNetV3 small
checkpoint. It checks natural-photo cross-format matches, exact copies, video
remux, short-clip containment, unrelated media, source hashes, clique integrity
and cold/warm result parity.

```powershell
& $python validation/release_readiness/run_qualification.py --profile library --with-ai `
  --native-media-ffmpeg $ffmpeg --scratch $scratch --jobs 8
```

Requires dotnet, CMake, Git, a trusted FFmpeg executable and access to the
pinned dependencies and photo fixtures. Evidence lives in the session's
`library-review.json` and `report.json`.

For independent accuracy, optionally supply `--image-corpus`, `--image-pairs`
and `--image-provenance` with the library profile. The CSV has columns
left,right,positive,stratum,left_sha256,right_sha256. Labels must describe
**whole-file visual/content duplicates**, not partial containment or semantic
similarity. At least 1000 positive and 1000 negative labeled pairs and 1000
unique byte digests are required, with paths under the bounded corpus root.
Candidate recall must be >= .98; direct full-duplicate Precision, Recall and
F1 must each be >= .95. This is labeled-pair evaluation over the retrieved
library, not an exhaustive all-pair retrieval mAP benchmark. Include hard
negatives and use separate tuning and acceptance sets.

The Qt GUI, trusted approval/transaction bridge, persistent scalable ANN,
long-run qualification, packaging and signing remain separate release gates.

## Algorithm refinement

- The optional second CNN has an independent digest, embedding compatibility
  key, cache entry and ANN graph; both models share one decoded RGB view.
  The Windows qualification exports the pinned MobileNetV3 Small and Large
  checkpoints (576 and 960 dimensions). The secondary model adds candidates
  and evidence, not an uncalibrated averaged deletion score.
- An independent rotation-aware 63-bit DCT AC median hash plus 64-bit
  adjacent-bin difference hash provides a 127-component signed HNSW query.
  Exact Hamming evidence is reranked (p <= 10, d <= 14); low-variance images
  are not eligible. A hash match alone never creates a full review edge.
- Geometric review searches four quarter turns and axis-aligned crops on
  the 32x32 luminance lattice (sizes 16..32 by four, positions by two).
  Coarse normalized correlation proposes six hypotheses per direction/turn;
  fine verification uses 16x16 bilinear patches, positive affine exposure
  fit, signed gradient correlation, residual RMS and distributed 4x4 tile
  support. Verification requires correlation >= .97, gradient >= .94,
  residual <= .035 and tile coverage >= .875. The original full RGB gate is
  unchanged. New photometric and registered-region categories are review
  evidence only, not full duplicate groups. The first 256 eligible pairs
  in deterministic order receive registration; additional eligible pairs
  are counted explicitly as deferred. This is not arbitrary affine,
  projective, SIFT or ORB verification.
- Video candidate retrieval retains the original frame channel and adds a
  bounded scene-change/uniform anchor channel (up to 64 per video) with
  independent center-crop hypotheses and exact spatial reranking. Whole
  video candidates now require at least 90% of the shorter sequence's
  actual matched samples as well as the existing interval coverage and
  texture/temporal checks. Long-video streaming and CNN video embeddings
  remain future work.
- Score-priority grouping considers stronger direct edges first, merges
  only if all cross pairs have direct evidence, and fails closed beyond
  a bounded cross-check budget. It does not optimize maximum clique
  coverage or authorize mutation.

The expanded fixture gate checks dual model cache reuse, exposure and
rotation candidates, center-crop video retrieval, and forbids grouping
partial/cropped clips as whole copies. Portable tests independently cover
off-center crop coordinates, brightness invariance, unrelated structures,
flat rejection, scene-change anchor selection and sparse interval rejection.
The original external corpus metrics continue to count only the original
conservative full-duplicate categories; separate candidate recall includes
the new review categories. No new real-world accuracy claim is implied.

## Local geometry and decoded fine video evidence

The local image channel reduces the long dimension to at most 192 pixels
while retaining aspect ratio. Three sampling scales use a structure-tensor
minimum-eigenvalue corner score, spatial suppression and intensity-centroid
orientation. Each retained keypoint has a normalized 64-component quantized
patch descriptor, with at most 126 keypoints per image. Up to 12 descriptors
per image populate a separate HNSW index; up to 24 query descriptors vote for
other files. At least three query-point votes create a candidate. Mutual
nearest-neighbor ratio filtering and bounded exhaustive two-correspondence
similarity consensus require eight inliers, inlier ratio >= .65, normalized
RMS <= .012 and bounding-box extent >= .025 in both images. This is a custom
method, not ORB, SIFT, general homography or reflection verification.
At most 512 candidate pairs receive local verification; deferred work is
reported. Local evidence alone does not create a whole-image group edge.

Video worker protocol v2 adds 1024 independently area-sampled luminance
bytes to each frame (32x32). Both RGB and NV12 CPU paths produce the new
detail from actual decoded pixels, not interpolation of the 8x8 grid.
A versioned 28-byte request and exact response extent reject stale binaries.
Rebuild both the controller and worker together. The old 8x8 RGB comparison
and existing advanced partial/crop review are preserved.

Whole video classification additionally requires independent 32x32
monotone alignment within +/- four samples of the endpoint timing map:
per-frame luminance >= .94, informative gradient cosine >= .85, at least
three informative matches and >= .90 actual shorter-span sample support.
The full hypothesis is also examined for near-whole interior/crop results
for diagnosis; they are never promoted on the fine evidence alone.
The added feature uses more CPU and memory than the previous protocol,
with the same media/frame/pair limits. Long-video streaming, fine
verification of arbitrary crops, and real CNN keyframe inference remain
separate work.

The fixture qualification includes a real off-center photo crop and two
independently H.264-encoded moving textures with nearly identical coarse
RGB but distinct fine luminance. The advanced codec oracle additionally
compares the 32x32 feature against independent FFmpeg decoded RGB for each
existing codec/colour case, retaining the .97 mean and 10/12 frame gates.
The local and fine algorithms also have portable regression cases for
geometric outliers, reflection, flat texture, absent detail and coarse
collisions. These are fixture checks, not a population accuracy estimate.

## Video deep candidates, long matching, sharded retrieval and quality

Protocol v3 keeps the original coarse and fine luminance observations and
also carries the actual decoded 32x32 RGB area means. The controller checks
the luminance bytes against the RGB bytes before accepting the payload.
The primary CPU model infers on at most eight selected anchors per video
(up to 4096 per invocation); the thumbnail-specific feature key and pixel
digest persist the normalized vectors in a separate SQLite cache. Two
distinct query anchors voting at cosine >= .90 create a retrieval candidate.
This does not replace the fine spatial or temporal acceptance gate.

For pair matrices exceeding 262144 cells, the engine now proposes up to
eight same-speed offsets from at most 16 anchor samples and verifies
contiguous intervals with actual coarse and fine observations, without a
quadratic alignment matrix. It is bounded by a global work budget. This is
streaming *verification of already decoded samples*, not unbounded streaming
decode, arbitrary speed matching, or edited long-video alignment. The
existing 2048-sample worker limit remains. Both worker and controller must
be rebuilt together for v3.

The primary CNN path now constructs one HNSW shard of at most 512 records
at a time, queries all shards and merges global top-k with exact cosine
reranking. SQLite retains the embedding payloads; graph construction is
repeated. This is a bounded-memory graph strategy, not persisted HNSW
graph snapshots or million-file integrated retrieval. The 4096 media limit
remains. A dedicated Windows CI job provisions the pinned ONNX SDK and
HNSW revision, builds the integrated AI executable and executes ANN
and portable algorithm regression tests.

The local geometric fallback fits positive-determinant affine maps from
up to 24 uniformly selected correspondence indices (three-point
hypotheses), checks singular values and conditioning, and requires ten
inliers, .75 inlier ratio, .04 spatial extent and .010 RMS. It never
creates a whole-image group edge on its own. Projective transformations
and robust real-world perspective acceptance are not implemented.
Representative recommendations are review-only: decoded media first,
pixel extent, image Laplacian energy, byte size for images, then stable
ordinal. They do not establish provenance, compression quality or
deletion permission.

The optional SqueezeNet1.1 (512) and ConvNeXt-Tiny (768) exporter
requires an independently trusted local checkpoint SHA-256, validates
all tensors and compares CPU ONNX outputs against PyTorch. It preserves
the current preprocessing profile and does not establish classifier
accuracy. These checkpoints are not bundled or qualified by this change.

Use the existing `verify_library_review.py` arguments plus
`--dataset <root> --pairs <csv> --provenance <release>` to measure the
independent labeled corpus. Add `--ablation` to compare primary-only
and dual MobileNet. Optionally add `--extra-model <onnx> --extra-sha256
<sha> --extra-dimensions 512|768` to compare an exported alternative
secondary model. No thresholds are automatically modified. A fixture
pass is not an independent corpus result.

## Remaining-algorithm qualification

Protocol v4 adds an explicit sample-page ordinal and mode. Each IPC response
still holds at most 2048 observations. A page advertises continuation only
after observing a subsequent valid sample; the controller verifies the
source identity, nominal sample order and actual monotonic timestamps before
appending. The unified preview uses the paged observer within the global
32768 sample budget. The standalone summary and review also support paged
timelines. Reopening and replaying from the beginning avoids ambiguous
container seek origins but is less efficient than a continuous decoder.
Read-count, size, timeout and total-sample limits remain explicit; this is
not an unbounded streaming decoder.

Long matching now votes for 1:1, 1:2 and 2:1 timing hypotheses from up to
48 anchors, verifies up to 12 fixed-rate hypotheses, and selects at most
four non-overlapping intervals in both clips. It can recover reordered edits
and supported rate changes but not arbitrary continuous speed ramps.
The projective fallback uses four-point hypotheses, positive orientation,
bounded domain Jacobians and symmetric transfer error, with >=12 inliers,
>=.80 inlier ratio and <=.010 normalized RMS. Local descriptors still have
a bounded resolution; real projective photo recall remains to be measured.

The portable persisted ANN graph stores validated float vectors and
bounded directed adjacency rows in a separate app-owned SQLite database.
It uses transactional insert/delete/snapshot refresh and bounded best-first
search with exact cosine reranking. This is a custom approximate graph,
not a serialization of HNSW. Deletion can reduce graph connectivity.
No production recall or large-scale throughput claim is implied.
The unified preview adds a persistent graph retrieval channel; its existing
HNSW, geometric and temporal gates are unchanged. The opt-in
`media_library_review ... --stream-images` mode stages membership on disk,
reuses content/path-bound features, and emits JSONL candidate records.
Only a successful footer certifies the scan completed. It permits up to
one million image records subject to the configured database page budget,
not a measured one-million-file result. It does not perform the complete
multi-feature image/video grouping pipeline at that scale.

`validation/release_readiness/qualify_remaining_algorithms.py` combines CTest, unified fixtures,
both isolation/advanced codec gates, a real 2052-sample native H.264
paging/self-review fixture, actual TorchVision SqueezeNet and ConvNeXt
weight export/native inference parity, and an optional independent corpus
with ablation. Publisher HTTPS and the publisher filename hash prefix
are checked, and full downloaded SHA-256 values are recorded. This is not
a publisher-signed full-digest validation. Use separately trusted full
digests with `export_extra_embedding.py` for stronger provenance.
Without independently labeled corpus inputs the combined report deliberately
keeps `release_passed=false`. Its fixture gate is distinct from statistical
production acceptance.
