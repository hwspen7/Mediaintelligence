# Independent Audio Intelligence

Audio is now a third independent engineering workstream, using the existing
native audio fingerprint, isolated quality and library index. The following
new workflows are explicitly opt-in trusted PCM/model processing. They are
not automatically enabled on arbitrary untrusted media.

## Restoration and enhancement

intelligence/audio_intelligence/audio_enhancement.py --source <PCM WAV> --source-sha256 <hash>
--trusted-pcm --output <new WAV> --report <new JSON> [--dc] [--hum 50|60]
[--harmonics 3] [--noise-interval START END] [--strength 1]
[--repair-short-clips] [--declick] [--peak-db -3]

Input integer PCM16/24/32 WAV, 8–96 kHz, 1–8 channels, at most 120 seconds
and 8 million samples across channels. Noise-only interval must be explicit.
DC and stationary hum subtraction, bounded interpolation of short clipping,
profile spectral subtraction, shared interchannel mask, sample peak gain.
Output PCM24, distinct new file, no overwrites. Channel order is retained;
original codec metadata and multichannel speaker layout are not certified.
Long clipped plateaus cannot be restored. Explicit declick detects isolated single-sample impulses using a local robust residual and neighbor continuity; genuine transients can still be mistaken for defects. Explicit hum subtraction can
remove wanted musical content at the same frequency. No original detail or
subjective improvement is asserted. Output and input hashes are recorded.

For measured loudness, add --target-lufs -24 --ceiling-dbtp -1
--ffmpeg <trusted FFmpeg> --ffmpeg-sha256 <hash> (do not combine with
--peak-db). Independent EBU R128 measurements constrain linear gain and
verify true peak; if the target is incompatible with the ceiling, the
report says target_reached=false. No dynamic limiter is silently applied.

## Multi-peak matching and audio library

intelligence/audio_intelligence/audio_polyphonic_review.py --source <WAV> --target <WAV>
--trusted-pcm --output <JSON>. Anti-aliased 8 kHz resampling, multi-peak
constellation keys, temporal offsets, independent per-frame containment
verification, frequent-key suppression, ambiguity and bounded work. Fixed
pitch/rate only; the existing audio_edit_review.py remains the tempo/pitch
channel. This does not establish arbitrary mixtures or all music accuracy.

Add --trusted-polyphonic-pcm to the existing scale_audio_review.py
invocation for a separately indexed poly_feature/poly_posting/
poly_candidate/poly_edge channel. Non-WAV formats use the existing native
index and are counted as skipped by this channel. Only authorized PCM WAV
corpora; do not use the trusted switch on an untrusted library. The same
source identity revalidation and complete-generation publication apply.
Large real recall, precision and resource budgets require real validation.

## Separation

Existing intelligence/audio_intelligence/audio_source_separation.py accepts --method ica (default),
hpss, onnx or hdemucs. HPSS uses complementary median-based time-frequency masks,
joint across channels. It separates harmonic/percussive components, not
named instruments or vocals. ONNX requires a trusted single waveform
model file, independently supplied SHA256 and digest-bound JSON manifest:
rate, channels, block_samples, stems (list of distinct names).
Fixed tensor float input [1,C,N], output [1,S,C,N], CPU runtime,
overlapping Hann blocks. Residual is explicitly returned. External model
preparation, weights and independent stem accuracy are required. The
existing trusted FFmpeg path is used; no untrusted media or remote model
execution is authorized. Components are NumPy arrays; optional --wav-derivatives exports PCM24 with a common peak-safe gain.
The hdemucs method uses torchaudio 2.7-compatible hdemucs_high with a locally approved checkpoint (weights_only=True, no automatic download). It accepts 44.1 kHz mono/stereo, <=30 seconds, and returns drums/bass/other/vocals plus unexplained residual. Official model and checkpoint provenance: https://docs.pytorch.org/audio/2.7.0/_modules/torchaudio/pipelines/_source_separation_pipeline.html . The upstream PLUS checkpoint used MUSDB-HQ test content; qualification must use separate independent recordings, not the same test set. Real checkpoint inference has not yet been verified in this project.

## Semantic recognition and search

intelligence/audio_intelligence/audio_semantics.py infer --model <local model directory>
--manifest <JSON outside model directory> --manifest-sha256 <digest>
--source <trusted PCM WAV> --trusted-pcm --output <JSON>.

Model manifest: schema=1, task=asr or classification, files mapping each
relative filename to SHA256; classification_mode single_label/multi_label
and optional window_seconds. Standard local Whisper safetensors or
AutoModelForAudioClassification/AutoFeatureExtractor-compatible
safetensors. No remote code, no automatic network download. Requires
optional compatible transformers/PyTorch/SciPy dependencies and approved
weights. Window-level transcription or ranked labels, not word-aligned
timestamps, not a qualified classifier. Musical genres/events require
appropriate separately trained label sets. Source duration is bounded.

intelligence/audio_intelligence/audio_semantics.py index --library <root> --manifest <JSON array>
--output <new SQLite>. Each row: path (relative to library), report
(absolute inference JSON outside library), report_sha256. Only completed
digest-matching records. Search: audio_semantics.py search --database
<SQLite> --query <literal terms>. FTS5 indexes transcript and class labels;
no automatic deletion or semantic similarity claim.

## Desktop

The existing Qt application now enables complex audio scan and offers
Audio evidence and Audio quality. The independent read-only audio dialog
pages candidate pairs and evidence; the quality dialog calls the existing
isolated audio-quality command. Native and complex evidence are visible.
No full audio player or automated archival approval is added.

## Qualification

Run validation/audio_precision/verify_audio_expansion.py --repo ... --build ... --scratch ...
--ffmpeg ... --output ... . Seven engineering checks plus optional Qt
self-test. Existing prior audio and system qualifications remain separate.
The actual human MOS, real-world polyphonic retrieval, ASR WER,
classification precision/recall, source separation SI-SDR, restoration
listening tests, real large-scale corpus and full desktop interaction
are separate unqualified release gates. No synthetic score replaces them.


## Extended processing and independent production acceptance

The engineering requirements are infrastructure/dependencies/requirements-audio-engineering.txt
(Python 3.12). No model downloads during engineering CI.

- audio_stream_restore.py: trusted FFmpeg/ffprobe digest-bound decoding of
  supported input containers into bounded disk PCM, global DC/hum regression,
  halo-based local repair, continuous overlap-add spectral denoising, optional
  measured LUFS and true peak. Up to 4h subject to 8 GiB decoded input and
  RIFF output constraints. Output is PCM24 with original sample rate and
  channel count; codec/container metadata is not retained.
- audio_enhancement.py --estimate-clipping LEVEL estimates clipped regions
  with constrained sparse DCT; --dereverb uses regularized delayed prediction
  for late reflections. These are bounded estimates, not original recovery.
- audio_neural_processing.py: --method dpdfnet (16 kHz mono speech),
  hdemucs (44.1 kHz mono/stereo, local torchaudio 2.7.1 checkpoint) or waveform
  (approved fixed-shape ONNX). Arguments --source/--source-sha256,
  --model/--model-sha256, --ffmpeg/--ffmpeg-sha256, --ffprobe/--ffprobe-sha256,
  --scratch, --output, --trusted-corpus; waveform also needs
  --manifest/--manifest-sha256, JSON rate/channels/block_samples/outputs.
  Bounded overlap processing and disk spools; one PCM24 file per component,
  explicit unexplained residual for multi-output models. This is offline
  block processing, not a real-time streaming model state guarantee.
  DPDFNet needs compatible sherpa-onnx with OfflineSpeechDenoiser bindings.
  Hybrid Demucs training-only upstream checkpoint:
  https://download.pytorch.org/torchaudio/models/hdemucs_high_musdbhq_only.pt
  (verify upstream and digest before approval).
- audio_model_assets.py: explicit --approve-network-download, --kind
  speech/events/genre, --revision immutable upstream commit SHA, --directory,
  --manifest. Only selected safetensors/config/tokenizer assets copied and
  checked against upstream metadata. Inference remains offline. Optional
  dependencies transformers, huggingface_hub, PyTorch, SciPy; real weights not
  included or silently downloaded. Model licenses and training overlap
  must be reviewed separately.
- Polyphonic PCM fingerprinting now reads fixed windows with resampling
  context up to 30 minutes, bounded landmark construction and verification.
- Optional Qt Multimedia enables A/B trusted WAV audition with waveform,
  spectrogram, volume, play/pause/stop and seek. Display position estimates
  the PCM buffer cursor, not a hardware presentation timestamp. This is
  bounded PCM audition, not arbitrary codec playback.
- verify_audio_expansion.py now runs 13 mandatory engineering cases plus
  optional Qt self-test. The waveform model test executes an actual small
  ONNX fixture, not a pretrained quality model.

verify_audio_production.py --root <authorized corpus root> --manifest <JSON>
--manifest-sha256 <digest> --trusted-corpus --output <new JSON outside root>
requires schema=1, provenance and stages. Each supplied stage has
independent_evidence_attested=true and provenance. Any missing stage remains
not_supplied and fails the aggregate. All source, label and evidence file
objects are {path,sha256}, with paths relative to corpus root. External
model locations and native workspace/binaries are separately specified.

- asr: model, model_manifest, model_manifest_sha256, unit=word or character,
  rows [{source,content_id,transcript,unit}]. Actual offline model inference,
  >=100 samples/30 groups, error <=15%, grouped upper 95% <=20%.
- events/genre: same model fields, rows [{source,content_id,labels}].
  Actual inference, >=100 samples/30 groups, macro F1 >=0.80, >=10 per class.
- separation: model_sha256, stem_names, rows [{mixture,content_id,
  processing_report,stems:{name:{reference,estimate}}}]. >=30 independent
  groups, per-stem SI-SDRi >=4 dB and positive grouped lower 95% bound.
- restoration: rows [{clean,degraded,restored,processing_report,content_id,
  listener_votes}], votes restored/degraded/tie, >=5 per item, >=50 items/
  30 groups, mean SI-SDRi >=3 dB and listener lower 95% >=65%.
- polyphonic: database, rows [{source,target,content_id,segments}];
  segments source/target arrays of [start,end] seconds. >=200 positive and
  200 negative, >=50 groups, pair P/R/F1 >=95%, retrieval >=98% and
  localization P/R/F1 >=90%.
- scale: database, verified actual indexed source hashes, >=100k files,
  >=50k distinct contents and 3 formats. Throughput qualification separate.
- mos: labels CSV as existing audio_mos_calibration.py, cli/cli_sha256,
  worker/worker_sha256, private workspace outside corpus, rating_protocol.
  Actual native feature measurement and content-disjoint fitting, all
  three audio domains required.

These are initial explicit acceptance thresholds, not measured achievements.
The real corpora and pretrained inference still require independent execution.
