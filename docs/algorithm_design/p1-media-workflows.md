# P1 media workflow implementation and qualification

## Continuous video decode

Protocol v10 extends the existing isolated worker response with per-frame
color-path evidence. `observe_video_paged` now holds one decoder session,
one inherited read-only file handle and one shared response mapping.
Continuation pages are CRC/nonce checked by the controller, parsed against
the absolute sample ordinal and source identity, then acknowledged using
two restricted auto-reset events. The worker cannot reuse the buffer until
the controller acknowledges it. The existing single-response and explicit
replay-page API remain for comparison. Rebuild both executables. A global
deadline and Job Object apply to the entire session. The page visitor can process one page at a time, and the summary and
full-resolution quality commands use it. Compatibility review collectors
still materialize a bounded timeline. The stream sample limit is 65536;
review callers can request a smaller limit. The deadline and total read
budget still bound supported duration.

## Variable-rate matching

The sparse local alignment eliminates impossible RGB pairs with a
16-component Jensen lower bound. It uses sorted projection postings,
independent luminance/gradient checks, and monotone steps (1,k)/(k,1)
for k=1..16 plus short simultaneous omissions. No global-duration
corridor is required. Seventeen sparse DP rows are retained. Work
exhaustion is explicit in CLI and tiled evidence; it is not a negative
classification. The existing full-copy oracle remains authoritative.
The new path returns one best partial segment, not an arbitrary-rate
or multi-edit completeness guarantee.

## P010 / HDR

The worker requests P010 for declared HEVC Main10 or PQ/HLG metadata. It
validates little-endian 10-bit plane layout, range, pitch, aperture and
matrix. SDR features are reduced to RGB8 only after bin aggregation.
For declared BT.2020 HDR, the PQ LUT or HLG common luminance-gain
OOTF is applied per pixel before linear-light bin aggregation, followed
by deterministic BT.2020 to BT.709 and luminance compression proxy. The RGB8 feature is for similarity, not mastering
or HDR rendering. The `video-inspect[-appcontainer]` sample records
`color_profile`: 0 legacy SDR8 path, 1 P010 SDR, 2 P010 PQ, 3 P010 HLG.
Undeclared high bit depth, VP9 profile 2, Dolby Vision, HDR10+ metadata,
arbitrary gamut and high bit depth accuracy across all codecs are not
qualified. The Windows fixture verifies path selection and plausible
contrast, not colorimetric fidelity.

## Audio

The existing isolated native worker accepts a separate audio request
for RIFF WAV, MPEG audio and ISO BMFF (PCM, MP3 and AAC allowlist).
Actual PCM16 is downmixed and resampled to 8 kHz with bounded box
aggregation; 1024-point FFT with 128-hop (16 ms), 32 band energies plus dominant
spectral peak, followed by bidirectional peak postings, offset votes and temporally
supported matches. A fixed offset can bridge at most two failed 16 ms
windows; at least 90% of a returned span must independently match, and
coverage counts only verified frames. Actual PCM RMS, peak and clipping are measured.
No full audio samples are returned to the controller. Malformed payloads
and duration mismatches fail closed. This is a custom fingerprint, not
Chromaprint, and gain/offset fixtures do not establish general music
identification accuracy. The in-memory audio-only review is bounded to 128 files, 800000
fingerprint frames and a work budget. The separate
`intelligence/audio_intelligence/scale_audio_review.py` builds a disk-backed fingerprint and
temporal two-peak postings store with native re-verification. It has
explicit file/frame/posting/pair budgets; no large-corpus recall or
incremental-resume performance is certified. Video track failures are
reported unavailable/incomplete, not silently treated as absent tracks.
Audio evidence never independently creates a full video duplicate edge.

Commands (worker args are workspace, worker path, worker byte count,
worker SHA-256):
- `audio-compare-appcontainer` + two source paths
- `audio-library-review-appcontainer` + directory (WAV/MP3/M4A)
- `audio-library-with-video-appcontainer` + directory (also MP4/MOV/M4V)
- `video-review-with-audio-appcontainer` + two video sources

## Quality

The full decoded image quality command computes normalized luminance
mean, variance, Laplacian and gradient energy, clipping, low-gradient
high-pass noise and 8-pixel block-boundary ratio. The video quality command requests full visible-frame luminance in the
isolated worker at its sampling period and consumes 64-sample pages.
The wire record validates ranges and sample counts. Bitrate and duration
remain container-level estimates. Audio adds measured PCM RMS, peak,
clipping, decoded duration, rate, channels and informative-frame ratio.
This is not complete every-frame analysis or integrity against a known track. All are review proxies rather than
calibrated perceptual quality ratings.
Commands: `image-quality-appcontainer`, `video-quality-appcontainer`,
`video-quality-with-audio-appcontainer`, `audio-quality-appcontainer`.

## Windows desktop

Configure the existing ONNX/HNSW build with `-DMEDIA_BUILD_QT=ON` and
a trusted Qt 6.5+ MSVC SDK via CMAKE_PREFIX_PATH or Qt6_DIR. Build
`media_desktop`. Provision Qt runtime DLLs/platform and SQLite plugins
using the matching SDK. The Qt Widgets shell runs native commands without
shell expansion, launches the sparse mixed-media workflow asynchronously,
pages grouped review entries and binds each selected archive approval to
current and reviewed file digests. It supports workspace/quarantine creation,
individually approved undo, isolated RGB pair thumbnails, quality queries,
audio database review, and receipt status. Reopened reports must match the
original library root. Retain the receipt
history anchor independently. This is an initial working shell, not a
fully polished desktop suite: full-resolution playback, bulk rename, interactive audio result browsing,
cross-volume GUI, comprehensive recovery dashboard, accessibility
and UI automation remain future work. `--smoke` checks startup only.

## Cross-volume archival

`media_archive_review copy-preview/copy-apply/copy-status` expose the
existing recorded, no-replace verified copy. `infrastructure/system_services/cross_volume_archive.py`
requires different source and target volumes, source-volume quarantine,
plan digest and explicit separate approvals. Sequence: plan, copy,
relocate-preview, relocate. Copy is flushed and byte-verified first; the
source then moves to a same-volume private quarantine using exact
duplicate approval with the destination as keeper. Undo restores source
and retains target. No automatic source deletion or blind replay. Native receipts and independently retained anchors are authoritative.
`operation-status` and `cross_volume_archive.py status` inspect state;
`enroll-preview/enroll-pending` record an authenticated completed but
unenrolled operation after explicit approval; `reconcile-tail` recovers
an already-written history tail. None replays media mutations. Partial
staging or claimed-only ambiguous receipts still require manual review. The existing
plain-file NTFS metadata and ACL equality restrictions apply: special
attributes, named streams, differing security descriptors and non-fixed
volumes fail closed. No fully atomic cross-volume move or unrestricted
cross-filesystem claim.

## Acceptance

Rebuild Release and run `validation/library_integrity/verify_p1_workflows.py --build <build>
--repo <repo> --scratch <scratch> --ffmpeg <ffmpeg> --output <new-json>`.
This runs the portable native algorithm target, both isolation modes of
2052-sample continuous decode, a real encoded variable-rate fixture,
three HEVC 10-bit/HDR path fixtures, native PCM/MP3/AAC and audio library
review, image/video quality, verified copy and reversible quarantine.
If desktop was built, it runs a Qt startup smoke. If
`--second-volume <existing fixed NTFS directory>` is provided, it
performs a true cross-volume disposable fixture. Otherwise it reports
cross-volume not_run and runs same-volume copy mechanics. `--with-p0`
runs the existing complete P0 fixture regression. P1 fixture acceptance
is not production acceptance. All unexecuted checks remain explicitly
not_run, and p1_release_passed is false until production criteria and
remaining full UX/accuracy work are independently qualified.


## Follow-up production qualification

The variable-rate path now extracts up to four disjoint intervals on both
timelines, including reordered excerpts, by deterministic strongest-chain
selection. It is not an optimal or unrestricted edit decomposition. The
normalised block excess metric is bounded in [0,1], but a high value can
also arise from natural periodic edges. The raw legacy metric remains
visible. `quality_keeper_review.py` recommends a keeper only on explicit
comparative dominance, abstains otherwise, and never changes group authority.
It is not a calibrated MOS or VMAF implementation.

The desktop now provides batch rename with preview and journal undo
(up to 64 explicit file/name pairs in one NTFS directory), exact-group
archive checkbox approval, elapsed task time, quality recommendation
reports and separate cross-volume plan/copy/relocate/status operations.
The Qt self-test exercises two-page SQL review, library-root rejection and
invalidation. These are not complete UI automation or full video playback.

`verify_p1_workflows.py --hdr-hd` additionally runs actual 1920x1080
PQ and HLG encoded samples, and compares native RGB/luma grids against
FFmpeg software-decoded planar YUV and independent analytic NumPy reference.
The thresholds are mean absolute error <=1 and maximum <=3 in 8-bit feature
units, not display HDR fidelity. With `--second-volume`, the native transfer
test terminates a disposable child at four durable copy checkpoints and
validates source preservation and publication state.

`verify_release_readiness.py` runs P0 and P1 fixture regression independently,
then optional labeled mixed-media accuracy, mixed scale, audio accuracy,
quality preference and resident soak gates. Supply existing authorized data
and provenance, not generated test copies represented as independent labels.

- Mixed: existing P0 CSV; `--dataset --pairs --provenance`.
- Scale: `--scale-dataset --scale-min-files 100000` (10% each media);
  optional explicit hardware throughput target `--scale-min-rate`.
- Audio: `--audio-dataset --audio-pairs --audio-provenance`. CSV fields:
  left,right,relation,stratum,left_sha256,right_sha256; relation copy or
  unrelated; >=1000 each, >=1000 distinct digests, P/R/F1 >=.95 and retrieval
  recall >=.98.
- Quality: `--quality-dataset --quality-pairs --quality-provenance`. CSV
  left,right,left_sha256,right_sha256,media,preferred,stratum; preferred
  left/right/tie, independent preference for whole-copy variants. Per media:
  >=200 decisive, >=50 ties and >=200 distinct digests, precision >=.95,
  decisive coverage >=.80, tie false preference <=.05.
- `--second-volume` existing different fixed NTFS directory, and
  `--soak-hours 72` for resident exact inventory/SQLite soak only.

These thresholds are provisional release evidence targets, not measurements.
Configured stages are recorded independently, even when another stage fails.
A report does not authorize release while design limitations remain. The
full isolated continuous playback, comprehensive UI recovery/interaction,
arbitrary edit recall, full mixed-media soak and independent display HDR
calibration still require work.


## Perceptual quality and extended edit review

The v10 protocol carries full-resolution perceptual diagnostics in image and sampled-video
quality reports: reblur, Haar MAD, weak 8/16-grid phase evidence and ringing. Video
reports additionally expose sampled temporal p90 statistics. These are diagnostic
features, not MOS, BRISQUE, NIQE or VMAF scores. Weak natural periodic structures
can still produce grid responses. Full-reference aligned luminance comparison uses
`image-reference-quality-appcontainer <workspace> <image-worker> <bytes> <sha256> <reference> <candidate>`;
SSIM uses an 11x11 Gaussian window, MS-SSIM five scales when dimensions permit,
and GMSD uses the documented valid-interior variant. These are not registered-video
full-reference metrics or HDR display fidelity measures.

Without calibration, keeper review is conservative, requires multiple improvements
and abstains on ambiguity. Resolution alone is insufficient. Video recommendations
are visual-only; audio, metadata and provenance require separate review.
For an optional data-driven model, export native measurements with
`verify_quality_corpus.py --measurements <path>` using the normal dataset arguments
and a CSV with a content_id column. Prepare disjoint training and calibration splits,
then run `quality_calibration.py --train <json> --calibration <json> --output <json>`.
Supply the artifact and its SHA-256 to keeper review and an independent acceptance
corpus via `--calibration --calibration-sha256`; the unified release runner accepts
`--quality-calibration --quality-calibration-sha256`. The artifact is a preference
model, not a universal perceptual score. No real-world calibration is implied by
the deterministic mechanism tests.

Fixed and variable review no longer stop after four segments. Variable review
extracts residual nonoverlapping intervals, has explicit candidate and alignment
work budgets and supports single-axis steps up to 256 sampling intervals.
`video-cross-rate-review-appcontainer <workspace> <worker> <bytes> <sha256> <left> <right> <left-period-ms> <right-period-ms>`
accepts separate 250, 1000 or 5000 ms clocks. Segment time coverage is distinct
from verified frame coverage; variable matches are not full-copy authorization.
Normal pair and library review can refine a short timeline at 250 ms while retaining
a long timeline at 1000 ms. This remains a bounded, greedy, monotonic segment
search, not exhaustive arbitrary-edit matching: reverse playback, repeated
reuse of identical source intervals, spatial transformations and extreme sampling
aliasing remain limitations. Long-video candidate retrieval remains approximate.
The P1 fixture runner adds eight reordered encoded segments, a 100x encoded
cross-clock fixture, real-photo reference and degradation comparisons, and
calibration mechanism tests. Independent held-out quality and edit accuracy
remain separate release gates.


## Bounded search and quality evidence integrity follow-up

The current variable-rate engine uses verified sparse anchors, a 256-sample
single-axis step bound, separate candidate and transition budgets and residual
multi-segment extraction. A zero candidate budget is explicitly incomplete,
not a completed negative. Fixed and long review now publish matched-sample
coverage separately from interval coverage; long-hypothesis truncation is
explicitly incomplete. These remain candidate-only searches with sampling,
spatial and temporal limitations, not an unrestricted edit oracle.

Quality acceptance rejects duplicate unordered SHA-256 pairs even if copies
have different filenames. A digest cannot be assigned to multiple content
groups. Calibrated acceptance and development measurement exports require at
least 100 distinct content groups per media in addition to existing label and
digest counts. The CLI and both decoder binaries are digest-bound to the
acceptance report. Content IDs and independent labels still require trustworthy
external provenance. Native fixtures and independent corpus qualification are
separate gates; this change does not claim that either was executed.


## Extended edit and temporal diagnostics

The review-only command `video-edit-review-appcontainer <workspace> <worker> <bytes> <sha256> <source> <target> <source-period-ms> <target-period-ms>` evaluates forward and reverse chains with 7 fixed spatial hypotheses (full, three rotations, two center crops, central interior). All accepted anchors require independent informative fine detail. Source reuse is allowed; target intervals are selected by exact weighted interval scheduling over enumerated best-ending chains. Coverage is the union of verified anchors or interval positions, not summed source reuse. The search is bounded by explicit pair/transition budgets, 16-step one-axis and 4-step two-axis transitions; it is not exhaustive over all possible chain starts or arbitrary geometric transformations. Large pair matrices fail incomplete and the scalable legacy command remains available. This path does not change full-copy authority or library grouping.

Sample-domain temporal diagnostics aggregate repeat runs, alternating brightness flash candidates, cut candidates and luminance/detail changes across decoder pages. A 1-second sampling clock does not establish actual frame cadence, freeze, judder, or subjective flicker; static scenes and creative flashes may trigger diagnostics. No automatic keeper decision follows from these values.


## Natural statistics and conservative preference calibration v2

Quality reports now include six normalized local-luminance statistics at 32 and 16 cell scales; the video command averages them over the sampled timeline. These are low-resolution learned-model descriptors, not an analytic no-reference MOS. The optional `video-quality-dense-appcontainer` uses 250 ms instead of 1000 ms sampling, retains existing worker limits, and is not a full frame cadence intelligence. Preference calibration schema 2 requires fresh schema 3 native measurement exports. It uses content-cluster sandwich covariance, a conservative margin and a training-support abstention gate. The reported margin is not a calibrated probability; held-out qualification remains required. Schema 1 models must be retrained, not silently interpreted as schema 2.


## Independent complex-edit release gate

`verify_edit_corpus.py` accepts independent JSONL labels: source, target, source_sha256, target_sha256, source_content_id, source_period_ms, target_period_ms, stratum, segments. Segment entries use inclusive source_first/source_last and target_first/target_last sample indices, reverse (boolean) and spatial_mode (0 full, 1–3 rotations, 4 source center, 5 target center, 6 interior). Target labels are nonoverlapping, source labels may be reused. Required strata: reverse, reuse, rotation, crop, overlay, variable_rate, negative (empty segments). A segment must match both temporal IoUs at 0.5 and transformation labels, with one-to-one assignment. At least 200 positive and 200 negative pairs, 30 independent source groups per stratum, overall P/R >=.95 and negative false-positive rate <=.02 are provisional gates, not achieved metrics. Incomplete searches fail the gate. The unified release runner accepts --edit-dataset, --edit-manifest and --edit-provenance. Quality acceptance adds content-group bootstrap confidence bounds and requires an actual calibrated artifact for the unified release stage. The new P1 synthetic fixtures check encoded reverse/reuse and dense quality sampling but do not establish production recall or MOS.


### Sparse anchor DAG v2

The edit command now uses a sparse anchor DAG and optimizes completed-prefix and open-segment states jointly, with a minimum four verified anchors and independent motion. Source reuse, reverse, spatial-mode changes between segments, and up to 256 single-axis sample jumps are allowed. This is a global optimum over the retrieved anchor graph and declared transition/length/motion model, not an unrestricted edit oracle. Small pair sets use exhaustive seven-mode retrieval; large sets use bounded rank-hash retrieval and explicitly report approximate_retrieval, retrieval_work, anchors and ambiguous. Equal-primary-objective alternatives are reported as ambiguous. Budget exhaustion preserves only completed prefixes and marks search_incomplete. All results remain review-only.


### Extended geometric edit evidence

Modes 7–11 add normalized-grid noncentral crop registration, local similarity, affine, projective and distributed overlay evidence. Source/target thumbnail tile and local descriptor keys independently retrieve candidates; at least three tile votes or two local point votes are required. Existing local/projective estimation is followed by bidirectional, distributed photometric and signed-gradient tile evidence. Geometric modes never authorize a full copy. Each segment reports its first geometric anchor transform, not a claim of a constant transform over all frames. Approximate geometric retrieval, explicit posting and verification limits, and incomplete status are independent of the ordinary rank-hash channel. The current worker provides 32x32 area thumbnails, so tiny regions and fine projective detail remain intrinsically limited; full-resolution temporal keypoints and real-corpus qualification are outstanding. Independent edit labels now include affine and projective strata.


### Library-wide complex edit channel

The native preview schedules candidates from independent rank, local descriptor and tile keys. The sparse disk-backed mode adds a full-timeline `--stream-video-edit-keys` JSONL channel: source identity and EOF are checked before the footer, 1-second sampling plus 250 ms for clips with fewer than four samples, ordered clock positions, and bounded SQLite key postings. At least two distinct temporal positions in each file are required for a disk candidate. Frequent keys are suppressed and counted; join and candidate budgets fail closed. Native verification evaluates both directions of complex edit mapping for non-full video pairs, publishes separate forward/backward evidence, and preserves the existing full-copy clique and archive authorization boundary. Complex matches are included in the independent partial-copy localization oracle, never treated as full duplicates. This is approximate retrieval, not a claim of exhaustive library search. New CLI budgets are --max-edit-postings and --max-edit-join-work.


### Isolated geometric feature packet v11

A separate streaming mode extracts up to 48 multi-scale local descriptors from a 96x96 visible-area RGB grid. The controller validates packet stride, count, normalized coordinates, descriptor energy, padding, timestamps and identity. Complex review and edit-key streaming request this mode; library verification lazily enriches non-full candidates and validates RGB/timestamp parity. Ordinary quality and video packets keep the original stride. This improves localization beyond 32x32, but is not full native-resolution keypoint analysis or an independent recall result. Worker and controller must be rebuilt together.


### Direct registration and bounded spatial selection

Whole-frame coverage is prioritized over restricted-region evidence. Geometry bypass is explicitly reported, not exhaustive geometric search. For unresolved clips the engine evaluates bounded direct similarity seeds, ranks the top twelve source proposals per target, then refines similarity, affine and projective maps with common-footprint bidirectional validation. Geometry seed work and shortlist pruning are reported separately from expensive checks. Unit-cadence flanks prevent a hard edit being absorbed into an artificial speed jump. Failed encoded tests now preserve raw pair results inside the qualification JSON. Independent accuracy remains required.


## Complete-frame and independent perceptual qualification

- Native AppContainer commands: video-quality-all-frames-appcontainer and video-quality-all-frames-stream-appcontainer use mode 8 and period zero. Every decoded picture is measured, with content-relative millisecond PTS, an explicit 65,536-frame budget, existing worker memory/time bounds, and EOF validation. The JSONL command exposes a header, each provisional frame's full-pixel and area-pyramid quality, and a complete footer bound to source identity. It must not be consumed as complete without the footer.
- Native image and complete-frame video reports measure original visible pixels and independent 1/2 and 1/4 area scales, including odd boundaries. Sampled legacy reports remain compatible. Frame cadence reports distinguish timestamp gaps and motion-bracketed hold candidates; VFR/intentional repeats are not proof of drops or player stalls. quality_playback_trace.py accepts actual instrumented-player JSONL and validates complete per-frame dispositions, monotone clocks, stall intervals, and presentation jitter; no player instrumentation is claimed.
- Independent trusted-corpus CPU quality_reference_review.py uses explicit FFmpeg/ffprobe binaries, complete decoded PTS alignment, full-resolution luminance PSNR/SSIM/MS-SSIM/GMSD, RGB error for SDR, motion difference error, missing/extra frame counts and reference-based highband agreement. Cross-resolution uses fractional area reduction/bilinear expansion. Higher resolution or high-frequency energy alone cannot prove native origin. HDR uses declared BT.2020 transfer and a digest-bound measured neutral-luminance curve with independent patch checks; this is not full gamut, chromatic adaptation, display color fidelity, VMAF or HDR MOS. External decoder is deliberately not used on untrusted media.
- quality_mos_calibration.py measure --dataset ... --labels ... --workspace ... --cli ... --image-worker ... --video-worker ... --provenance ... --rating-protocol ... --output ... accepts a CSV with path,sha256,media,content_id,split,mos,rating_count,stratum. Human ratings must be normalized to 0..100 higher-is-better; train/calibration/test content and byte identities are disjoint. fit --measurements ... --output ... fits a domain-specific ridge plus monotone calibration and independent content-group bootstrap/stratum gates. Models are JSON with exact feature contract and hash, no pickle. Synthetic labels validate mechanics only, never substitute for human ratings. SDR/PQ/HLG domains are independent.
- quality_joint_recommendation.py --database ... --ffprobe ... --trusted-corpus --provenance ... --output ... collects digest-bound metadata for already reviewed trusted groups. quality_keeper_review.py accepts --mos-model/--mos-model-sha256, --joint-metadata/--joint-metadata-sha256 and optional --reference-evidence/--reference-evidence-sha256 (a JSON array of independent reference results). Video recommendation requires nonoverlapping calibrated MOS intervals, preserved track and container metadata, comparable cadence, directly verified audio content and non-regressing audio diagnostics; cross-resolution changes require common registered reference evidence. Unknown metadata, multiple audio tracks, chapters, subtitle/attachment content, uncertain cadence or unqualified domains cause abstention. Image MOS recommendation explicitly does not certify image metadata. All recommendations are review-only.
- Run validation/quality_calibration/verify_perceptual_quality_gaps.py --repo ... --build ... --scratch ... --ffmpeg ... --output ... for nine engineering checks plus setup, fixture and native regressions. Optional --mos-model/--mos-model-sha256 and --display-profile/--display-profile-sha256 record supplied independent evidence. Cross-codec fixture tests H.264/HEVC/VP9/AV1 at two quality settings against the same decoded lossless reference, never assume one codec universally wins. Engineering passed is not release passed: real subjective corpus, actual display measurement and color qualification, independent codec corpus, actual player telemetry and real joint-group evaluation remain separate gates.

MOS calibration requires at least 200 calibration samples and 40 content groups per domain. The isotonic curve and interval residuals are fitted on disjoint subsets (at least 20 content groups and 50 supported samples each), with the final test split unchanged. Artifacts lacking disjoint group evidence are rejected.

The independent decoder and dropped-frame fixtures use output-stream `-fps_mode passthrough` rather than removed `-vsync 0`, preserving source PTS without frame synthesis. Decoder and probe failures retain the native exit code and bounded stderr; exact frame extent, EOF and frame-count checks are unchanged.


## Audio intelligence qualification

The audio fingerprint wire request has its own version (12), independent of video wire version 11. Native decoder output now contains per-channel PCM RMS, peak, DC, first-difference RMS, quiet/clipped fractions, 200 ms block RMS extrema, cross-channel correlation, downmix RMS and cancellation ratio. These are PCM16 diagnostics, not true-peak or subjective quality. Older audio worker binaries are incompatible; rebuild client and worker together. Audio feature JSON remains schema 2.

- intelligence/audio_intelligence/audio_edit_review.py --cli ... --worker ... --workspace ... --left ... --right ... --output ... uses native isolated fingerprints, stable frequency-ratio landmarks, separate tempo and pitch hypotheses (0.5–2x rate, 0.70–1.42x pitch), common-bandwidth spectral comparison, bounded work and globally selected nonoverlapping target excerpts. Output interval coverage is not verified full-frame coverage. Single-tone, very short, dominant-peak-changing, high-band, reverse, strongly polyphonic and arbitrary source-separation cases are not proven. The score is not evidence of whole-track equivalence; abstain on ambiguity.
- intelligence/audio_intelligence/scale_audio_review.py --complex-edits additionally builds edit_landmark/edit_candidate/edit_edge. Existing full-track edges are unchanged. Frequent-key suppression and shortlist pruning are explicit approximate retrieval. Run validation/audio_precision/verify_audio_edit_corpus.py with independently annotated source/target intervals, pitch and rate, six positive strata (tempo,pitch,linked_rate,reorder,noise,mix), unrelated negatives, and at least 1000 positive/1000 negative pairs and 1000 unique file digests. Target precision/recall/F1/localization >=.95, candidate recall >=.98; per-positive stratum >=100 pairs, >=30 content groups and >=.90 recall/localization. Real data is required.
- intelligence/audio_intelligence/audio_reference_quality.py --trusted-corpus uses a separate CPU FFmpeg decoder for registered equal-rate/channel audio, independent EBU R128 loudness/true peak/LRA, per-channel SI-SDR, spectral distance at 20/40/80 ms and clipping. It is not a trained audio MOS model. Untrusted files still use native AppContainer.
- intelligence/audio_intelligence/audio_visual_fusion.py compares audio and video edit timelines and requires interval, rate and endpoint mapping agreement. Same soundtrack alone, conflicting edits, ambiguous results and unsupported reverse audio do not authorize a duplicate decision.
- validation/audio_precision/verify_audio_intelligence_gaps.py --repo ... --build ... --scratch ... --ffmpeg ... --output ... runs seven engineering checks plus setup, fixture, native algorithm/wire and independent audio math tests. Run a fresh scratch per attempt. All positive/negative assertions are retained. A passing engineering report does not imply real-corpus release acceptance.

See production-quality-evidence.md for the independent real perceptual quality stages.
