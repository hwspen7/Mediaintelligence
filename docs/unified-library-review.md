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
& $python tools/run_qualification.py --profile library --with-ai `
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
