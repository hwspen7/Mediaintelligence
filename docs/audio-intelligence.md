# Independent Audio Intelligence

Audio is now a third independent engineering workstream, using the existing
native audio fingerprint, isolated quality and library index. The following
new workflows are explicitly opt-in trusted PCM/model processing. They are
not automatically enabled on arbitrary untrusted media.

## Restoration and enhancement

tools/audio_enhancement.py --source <PCM WAV> --source-sha256 <hash>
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

tools/audio_polyphonic_review.py --source <WAV> --target <WAV>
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
Large real recall, precision and resource budgets require real qualification.

## Separation

Existing tools/audio_source_separation.py accepts --method ica (default),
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

tools/audio_semantics.py infer --model <local model directory>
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

tools/audio_semantics.py index --library <root> --manifest <JSON array>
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

Run tools/verify_audio_expansion.py --repo ... --build ... --scratch ...
--ffmpeg ... --output ... . Seven engineering checks plus optional Qt
self-test. Existing prior audio and system qualifications remain separate.
The actual human MOS, real-world polyphonic retrieval, ASR WER,
classification precision/recall, source separation SI-SDR, restoration
listening tests, real large-scale corpus and full desktop interaction
are separate unqualified release gates. No synthetic score replaces them.
