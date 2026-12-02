# Image identification, fidelity assessment and optimal selection

Product scope: identify and compare media; diagnose quality and forensic
evidence; recommend which same-source version to retain. No image generation,
restoration, enhancement, OCR, object detection or semantic search. Earlier
restoration code remains regression-tested but is outside product scope.

| Priority | Capability | Implementation / remaining gate |
|---|---|---|
| P0 | Native-scale local features | RootSIFT, 384/768 tiles, spatial quotas, projective MAGSAC |
| P0 | Complex geometric, reflected and regional matching | Independent pixel support, mirrored fallback, multi-region hypotheses; real small-crop, collage and repeated-pattern strata pending |
| P0 | Regional candidate retrieval | Existing scale_library_review.py --trusted-image-precision; separate containment table, never duplicate authority |
| P0 | Quality assessment | Existing native and independent SSIM, MS-SSIM, GMSD, noise, blur, block, halo, clipping and color proxies |
| P0 | Same-source version selection | image_version_review.py full-field and all-pairs verification; optional veto in quality_keeper_review.py --trusted-image-version-review; real keeper dataset pending |
| P1 | Dense/learned matching | Bidirectional optical flow and sparse ONNX descriptor contract; real pretrained weights pending |
| P1 | Deep IQA and perceptual distance | Existing MOS calibration and ONNX scoring; real weights and subjective corpus pending |
| P1 | Effective resolution and processing artifacts | Edge-width and resampling proxies, compression-grid and overshoot evidence; no exact native-resolution or chronology proof |
| P1 | AI-image forensic analysis | EXIF/PNG claims, JPEG quantization tables, residual spectra, four-class ONNX scores, independent selective calibration and explicit abstention |
| P1 | Compression history and derivation | Quantization and cross-resolution fit evidence only; no authenticated history or precise double-compression detector yet |
| P1 | Multi-metric confidence | Conservative dominance and abstention; calibration and real preference data pending |
| P2 | High bit depth / wide gamut | Explicit 8/10/12/16-bit array API, sRGB/P3/2020, CIEDE2000 and PQ luminance; real encoded high-depth ingestion, HLG and physical display validation pending |
| P2 | Multi-version cross-validation | All-pairs full-field and quality checks; chronological derivation remains undetermined |
| P2 | Incremental image index | Digest-bound prior snapshot, verified binary feature payloads, fresh candidate graph; million-scale validation pending |
| P2 | Verified provenance | C2PA signed manifest validation and trust-store integration pending; EXIF is not authenticated |
| P2 | Independent production precision | Real corpus, trained models, domain calibration, stress and native sandbox integration pending |

## Forensics

image_forensics.py --source PATH --source-sha256 HASH --output NEW_JSON
--trusted-images. Optional --model/--model-sha256 and --manifest/
--manifest-sha256. ONNX fixed RGB tensor [1,3,T,T], logits [1,4].
Manifest schema=1, kind=image_origin_classifier, tile, mean, std,
classes=[camera,human_created,ai_generated,ai_edited].
A classifier score is not an authenticated provenance claim. Without qualified
calibration the conclusion is undetermined. image_forensic_calibration.py
runs actual inference on labeled assets with content-disjoint calibration/test
groups. Manifest includes provenance, domain, independent_evidence_attested,
rows with path, sha256, group, split, label. At least 50 independent groups
per class per split, selective precision Wilson lower 95% >=0.90 and group
recall >=0.60 on held-out data. These are initial acceptance criteria, not
achieved precision. Use --calibration/--calibration-sha256/--domain for an
explicitly scoped indication; domain membership remains operator-attested.
A four-class checkpoint is not shipped. Binary AI-generated detectors such
as UniversalFakeDetect must not be relabeled as four-class models.

## Index and version review

--image-precision-prior and --image-precision-prior-sha256 require the same
library and algorithm signature. Reuse descriptor payloads by source SHA256;
candidate graph rebuilt, pair pixel checks rerun. Reflected candidate recall,
large-scale budgets and incremental cold parity need real qualification.
image_version_review.py --images ... --output ... --trusted-images.
Only full-field groups may receive an advisory keeper, and dimensions or
single forensic score cannot decide a winner. No automatic deletion.

## Engineering qualification

Python 3.12 with requirements-image-engineering.txt.
Run tools/verify_image_precision.py --repo ... --scratch ... --output ...
Nine focused cases. Previously added restoration tests remain in CI for
regression but are excluded from the focused product qualification.
New Python paths require an explicitly trusted corpus. Original native
sandbox remains authoritative for unknown images. No model downloads,
untrusted model execution, archive/delete authorization or release claim.
