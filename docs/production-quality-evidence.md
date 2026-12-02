# Independent production evidence

The preceding synthetic engineering qualification is intentionally not a real-world production qualification. Do not use the generated test fixtures, self-comparisons, synthetic labels, or a synthetic display LUT as the real evidence.

## Obtain actual evidence

- Image subjective IQA: KonIQ-10k (Konstanz database, https://database.mmsp-kn.de/).
- Video subjective VQA: LIVE-VQC (https://www.colorado.edu/lab/live/live-video-quality-challenge-vqc-database); other SDR/HDR subjective and compression datasets are catalogued at https://www.colorado.edu/lab/live/image-video-quality-assessment-live.
- Acquire under the provider's terms. Do not assume one dataset covers all four required domains or all codecs. Map real ratings to 0–100, document the original rating scale and conversion, preserve content identity and rating counts, and make train/calibration/test splits before inspecting acceptance scores.
- A physical colorimeter/spectroradiometer is required for each actual display mode. Record instrument, date, picture mode, transfer, patch size/APL and measurement protocol; measure neutral luminance and a complete RGB grid with separate held-out color patches. HDR color difference uses ITU-R BT.2124-0. Static calibration is not proof of dynamic tone-mapping behavior or universal perceptual fidelity.
- Instrument a real player and independently record presentation/drop dispositions and stall times. A file's decoded PTS cannot substitute for wall-clock playback evidence.
- Use an independently labeled real reviewed library for keeper recommendations, disjoint from MOS development/calibration/test content. Include decisive and tie labels and difficult metadata/audio cases. The review is read-only.

## Manifest and paths

Create a JSON object with schema=1 and nonempty provenance. Each stage has its own nonempty provenance and real_independent_evidence_attested=true. Missing stage objects are reported not_supplied, and the command exits nonzero unless all pass. All evidence file objects have path (absolute existing file) and sha256 (lowercase file hash). The dataset is an absolute directory. Source media must resolve inside its declared dataset. Keep evidence and scratch outside the source library; use a fresh scratch.

- mos: dataset, labels (CSV file object), rating_protocol. CSV columns path,sha256,media,content_id,split,mos,rating_count,stratum. Per domain >=200 training samples, >=200 calibration samples, >=200 test samples, content-disjoint. The tool actually extracts native features and fits/qualifies the model. All four domains required.
- hdr: dataset, profiles (keys smpte2084 and arib-std-b67, each with color and luminance file objects), pairs (JSON file object). Color profile schema=1 includes transfer, display_id, instrument, measured_at, picture_mode, measurement_protocol, provenance, axis (5–17 increasing normalized drive positions, endpoints 0 and 1), xyz_nits (N×N×N×3 measured absolute XYZ), validation_rgb and validation_xyz_nits (>=48 independent off-grid patches). Luminance profile uses quality_reference_review.display_profile contract (drive_nits, measured_nits, validation, peak_nits, black_nits, display_id, instrument, measured_at, provenance). Pair rows contain reference and candidate file objects, content_id and transfer. At least ten independent real content groups per transfer. This gate checks actual measured patch accuracy and execution of registered HDR comparisons; it does not certify subjective HDR MOS.
- codecs: dataset, pairs (JSON array file object). Each row has reference, higher, lower file objects, codec (h264/hevc/vp9/av1), content_id. Higher/lower labels must come from independent knowledge of the intended degradation or human judgments, not this engine. At least 30 distinct content groups per codec, >=95% group-balanced correct order and bootstrap lower bound >=85%. These are within-codec real degradation comparisons, not a universal codec ranking.
- playback: dataset, sessions (JSON array file object). Each row has source and trace file objects, capture_method, independent_ground_truth_method, ground_truth with presented_frames,dropped_frames,stall_count,stall_seconds. Trace uses quality_playback_trace.py JSONL contract. At least 20 actual sessions, ten sources, five sessions with stalls and five with drops. Require exact count agreement and <=50 ms total stall duration error.
- joint: database (completed real near-duplicate library SQLite review file object), labels (JSON array file object). Each row has left_sha256,right_sha256,content_id,preferred (left/right/tie). Optional reference_evidence (JSON array file object of independently measured full-reference results for cross-resolution comparisons). The workflow measures metadata and runs native quality/audio recommendations, then independently scores pairwise labels. Require >=50 disjoint content groups, >=150 decisive labels, >=50 ties, precision >=95%, coverage >=80%, tie false preference <=5%, clustered interval gates. No MOS training/acceptance content reuse.

Run:

python tools/verify_production_quality.py --repo <repo> --build <build> --scratch <new-empty-directory> --ffmpeg <ffmpeg> --manifest <real-manifest.json> --trusted-corpus --output <new-report.json>

All five stages must be passed for production_quality_passed=true. Overall release_passed remains false because other release gates are separate. Evidence provenance is operator-attested; a hash protects bytes, not truth of the provenance. No deletion or archive action is authorized.

## Independent audio acceptance

After building the real audio library with tools/scale_audio_review.py --complex-edits, run tools/verify_audio_edit_corpus.py --database ... --dataset ... --manifest ... --provenance ... --output ... . Manifest rows contain source,target (relative to dataset), source_sha256,target_sha256,content_id,stratum,segments. Positive strata are tempo,pitch,linked_rate,reorder,noise,mix; unrelated rows have an empty segments list. Each labeled segment contains source and target half-open intervals in seconds, rate (source seconds per target second), pitch (target frequency/source frequency). Labels are independent. The tool measures candidate recall, pair precision/recall/F1, false-positive rate, and bipartite segment localization precision/recall with IoU/rate/pitch constraints.
