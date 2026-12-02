# P1 media workflow implementation and qualification

## Continuous video decode

Protocol v6 extends the existing isolated worker response with per-frame
color-path evidence. `observe_video_paged` now holds one decoder session,
one inherited read-only file handle and one shared response mapping.
Continuation pages are CRC/nonce checked by the controller, parsed against
the absolute sample ordinal and source identity, then acknowledged using
two restricted auto-reset events. The worker cannot reuse the buffer until
the controller acknowledges it. The existing single-response and explicit
replay-page API remain for comparison. Rebuild both executables. A global
deadline and Job Object apply to the entire session. The controller still
collects a bounded timeline; this is not unlimited constant-memory video
analysis. The standalone timeline cap remains 32768 samples.

## Variable-rate matching

The new local alignment uses (1,k) and (k,1) transitions for k=1..4.
It checks actual independent luminance/gradient evidence as well as RGB,
and retains only five dynamic programming rows. Long timelines use a
bounded duration-ratio corridor, which can miss off-corridor offsets.
The fixed-rate path remains authoritative for existing full-copy edges;
the variable-rate path can improve partial review when it recovers more
samples. Explicit command: `video-variable-review-appcontainer`.
No arbitrary-rate, continuous speed ramp, or exhaustive recall guarantee.

## P010 / HDR

The worker requests P010 for declared HEVC Main10 or PQ/HLG metadata. It
validates little-endian 10-bit plane layout, range, pitch, aperture and
matrix. SDR features are reduced to RGB8 only after bin aggregation.
For declared BT.2020 HDR, the PQ or fixed-reference HLG transfer is
followed by a deterministic linear BT.2020 to BT.709 and luminance
compression proxy. The RGB8 feature is for similarity, not mastering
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
aggregation; 1024-point FFT with 512-hop, 32 band energies plus dominant
spectral peak, followed by offset votes and temporally supported matches.
No full audio samples are returned to the controller. Malformed payloads
and duration mismatches fail closed. This is a custom fingerprint, not
Chromaprint, and gain/offset fixtures do not establish general music
identification accuracy. Audio-only review is bounded to 128 files,
200000 fingerprint frames and a work budget. Video track failures are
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
high-pass noise and 8-pixel block-boundary ratio. The video quality command
uses 32x32 sampled luminance, estimated whole-container bitrate and
estimated sample duration; it is not per-stream bitrate or a full-resolution
video quality assessment. The optional audio version also reports decoded
duration, rate, channels and informative-frame ratio, not audio integrity
against an independent expected track. All are review proxies rather than
calibrated perceptual quality ratings.
Commands: `image-quality-appcontainer`, `video-quality-appcontainer`,
`video-quality-with-audio-appcontainer`, `audio-quality-appcontainer`.

## Windows desktop

Configure the existing ONNX/HNSW build with `-DMEDIA_BUILD_QT=ON` and
a trusted Qt 6.5+ MSVC SDK via CMAKE_PREFIX_PATH or Qt6_DIR. Build
`media_desktop`. Provision Qt runtime DLLs/platform and SQLite plugins
using the matching SDK. The Qt Widgets shell runs native commands without
shell expansion, launches the sparse mixed-media workflow asynchronously,
shows up to 5000 grouped review entries and binds each selected archive
approval to current and reviewed file digests. It supports workspace/
quarantine creation and individually approved undo. Retain the receipt
history anchor independently. This is an initial working shell, not a
fully polished desktop suite: paging the full GUI, previews, bulk rename,
audio/quality tools, cross-volume GUI, recovery dashboard, accessibility
and UI automation remain future work. `--smoke` checks startup only.

## Cross-volume archival

`media_archive_review copy-preview/copy-apply/copy-status` expose the
existing recorded, no-replace verified copy. `tools/cross_volume_archive.py`
requires different source and target volumes, source-volume quarantine,
plan digest and explicit separate approvals. Sequence: plan, copy,
relocate-preview, relocate. Copy is flushed and byte-verified first; the
source then moves to a same-volume private quarantine using exact
duplicate approval with the destination as keeper. Undo restores source
and retains target. No automatic source deletion or blind replay. Native
receipts and independently retained anchors are authoritative; an
ambiguous completion must be reconciled before proceeding. The existing
plain-file NTFS metadata and ACL equality restrictions apply: special
attributes, named streams, differing security descriptors and non-fixed
volumes fail closed. No fully atomic cross-volume move or unrestricted
cross-filesystem claim.

## Acceptance

Rebuild Release and run `tools/verify_p1_workflows.py --build <build>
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
