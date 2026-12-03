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
large-scale budgets and incremental cold parity need real validation.
image_version_review.py --images ... --output ... --trusted-images.
Only full-field groups may receive an advisory keeper, and dimensions or
single forensic score cannot decide a winner. No automatic deletion.

## Engineering qualification

Python 3.12 with requirements-image-engineering.txt.
Run validation/image_precision/verify_image_precision.py --repo ... --scratch ... --output ...
Sixteen focused engineering cases. Previously added restoration tests remain in CI for
regression but are excluded from the focused product validation.
New Python paths require an explicitly trusted corpus. Original native
sandbox remains authoritative for unknown images. No model downloads,
untrusted model execution, archive/delete authorization or release claim.


## Spatial evidence maps and focused additional algorithms

Run image_evidence_maps.py --source PATH --source-sha256 HASH
--output NEW_DIRECTORY --trusted-images. Optional --reference and
--reference-sha256 compare a second image; each verified geometric
hypothesis is exported separately, bounded by its inlier polygon. Exact
decoded identity gets a full-frame hypothesis even without texture.
Optional --model/--model-sha256 and --manifest/--manifest-sha256 use the
existing four-class classifier. Optional --binary-model uses a specific
published binary classifier with the pinned file SHA256 in
image_binary_forensics.py. The upstream model card is
https://huggingface.co/TensorFold/detectra-v1 ; weights not shipped.
Its published preprocessing (short edge 440, center crop 384,
ImageNet normalize) is implemented. Actual pretrained inference on the
project's CPU runtime has not yet been qualified. Binary detection does
not distinguish editing, upscaling, or human art vs camera capture.

Every overlay has its corresponding numeric NPZ values/valid grid and
native-coordinate edge arrays. Fixed scales across images; gray means
unsupported. Forensic patch scores do not establish pixel-level AI edit
localization. image_localization.py accepts a separately approved ONNX
mask-logits model ([1,3,T,T] -> [1,1,T,T]) with manifest schema=1,
kind=manipulation_mask_logits, tile, mean, std, optional overlap.
Overlapping tiles produce full-resolution sigmoid score maps, evaluated
with independent masks using IoU/Dice/false-positive-area. Actual trained
mask weights and independent annotations are still required.

image_compression_forensics.py uses optional jpeglib (read_dct and
get_component_qt) to measure exact stored luminance JPEG coefficients and
coarse-to-fine aligned quantization compatibility. Does not determine
exact compression count or unaligned/fine-to-coarse history. The
coefficient fixture is engineering evidence, not a JPEG-history corpus.

image_provenance.py uses optional c2pa-python with an explicit local
certificate bundle, hash-bound input, certificate/timestamp trust enabled,
remote manifest and OCSP fetching disabled. Only SDK Trusted state with
an active manifest qualifies as trusted under the chosen local bundle;
even trusted claims are not automatically true. SDK integration with real
signed/tampered fixtures is pending. Upstream:
https://github.com/contentauth/c2pa-python/blob/main/docs/context-settings.md

image_color_precision.py now accepts actual registered, untagged RGB16 PNG
files with separately declared transfer and gamut. Conflicting color
metadata is refused, not silently ignored. Encoded HDR metadata, TIFF/RAW,
HLG and physical display validation remain pending.

image_version_review.py adds tested exact transform compatibility edges.
These are not chronological source relationships; no inferred date or
original-version proof. Qt Image heatmaps invokes the trusted Python path
and displays digest-checked overlays by layer. Qt build/interactions and
dense-localization viewer integration remain pending.

verify_image_production.py --root CORPUS --manifest JSON
--manifest-sha256 HASH --output NEW_JSON --trusted-corpus runs actual
matching, learned matching, dense localization, binary AI, deep quality,
keeper selection and million-index evaluation. Manifest schema=1,
provenance and stages. Each stage declares provenance,
independent_evidence_attested=true, rows and applicable model/manifest
paths with digests. Asset entries are {path,sha256} relative to corpus.
See stage functions for label schema and thresholds. Additional separate
qualification is mandatory for four-class origin, AI upscale, compression
history, encoded HDR/display, signed provenance and sandbox stress.
Real corpus and pretrained weights are not supplied. The million-index
stage requires actual one-million-file inventory, >=500k distinct feature
records and independent pair precision/recall; current regional posting
budget and rare-key retrieval have not been proven to scale to this target.
No release authorization follows from engineering fixture success.


## Focused precision closure iteration

Engineering suite now has twenty required checks on Windows:
python validation/image_precision/verify_image_precision.py --repo REPO --build BUILD --scratch SCRATCH --output NEW_JSON

Rebuild the native Release binaries first. image-rgb-appcontainer exports a
bounded binary RGB8 frame from the existing no-capability AppContainer image
worker. Python heatmaps can use --native-cli/--native-cli-sha256,
--native-worker/--native-worker-sha256 and --native-workspace instead of
--trusted-images. The desktop heatmap entry now requires the configured
native build and initialized workspace. This path never decodes compressed
image bytes in Python, but does not certify ICC/HDR color conversion or
sandbox arbitrary model execution. The actual Windows BMP fixture compares
all RGB samples and checks the heatmap output digests.

--localization-model and --localization-manifest with their SHA256 arguments
add the dense score overlay to the existing heatmap report and desktop
layer selector. Real mask weights and independent mask annotation are still
required. Native RGB8 inference must be independently calibrated for that
decoder's color representation.

Optional large-library mode --image-precision-sparse uses eight 30-bit
centered descriptor projection bands with explicit posting and pair budgets
(--image-precision-postings, --image-precision-pairs). Saturated keys and
usable shared postings are reported. It is approximate: no claim of
million-file recall or throughput. Old snapshots are invalidated by algorithm
signature changes. It does not solve mirror candidate recall universally.

image_upscale_forensics.py adds phase modulation of first/second derivatives,
split consistency and multiscale detail residuals. It detects evidence of
resampling, not whether AI caused it. A separately trained and validated
AI-upscale classifier remains an open gate.

image_pretrained_models.py explicitly provisions pinned SuperPoint safetensors
and named MANIQA/MUSIQ ONNX exports, with immutable revisions, file hashes
and local-only inference. These are not bundled; the IQA exports use 224px
input, and the MUSIQ export is not the original multiscale architecture.
Verify model licenses and download only with --approve-network-download.
Actual pretrained inference and independent performance remain untested.

The RGB16 PNG reader checks matching cICP tags rather than treating them as
unlabeled. Explicit Rec.2020 HLG display peak and system gamma are required;
this is a numerical viewing model, not physical display validation. TIFF,
RAW and unsupported color metadata remain outside the verified path.

The real-corpus runner now also evaluates four-class origin calibration,
aligned/displaced double-JPEG detection, and actual local C2PA signature
verification. These require externally supplied labels, dependencies and
real assets; a synthetic fixture cannot qualify them. The signature gate
fails on arbitrary SDK errors. AI upscale, physical HDR/display and sustained
sandbox stress remain separately required. No release gate is declared
closed from the engineering suite.
