# Advanced native media qualification

## Scope and architecture

The existing 5-second / 1-second video-compare behavior and exact-file
deduplication remain unchanged. The separate video-review commands return
candidate evidence only, never file mutation or automatic deletion decisions.

- Local temporal alignment permits monotone (1,1), (1,2), (2,1) steps.
- Up to four disjoint segments, one spatial hypothesis per segment: full,
  center-half crop of either side, or interior with a full-frame score floor.
- Reported coverage describes covered sample intervals, not the count of
  exact paired samples. Matched count is reported separately.
- Short review uses a 250 ms grid when either 1-second sequence has fewer
  than three points. Requires four matched points, >=75% shorter interval
  coverage, and non-flat temporal/spatial evidence.
- The matcher caps pair cells at 262144 and the decoder caps samples at 2048.
  Long/high-frame-rate clips, variable geometry, arbitrary crops, large or
  central overlays, subsecond or low-information clips, and unrestricted
  speed changes are not universally supported.
- Native MF software-only decoding accepts MP4/ISO BMFF and EBML input
  headers and an explicit H.264/HEVC/VP9/AV1 subtype allowlist. The actual
  Windows software decoder and byte-stream handler must be available.
  FFmpeg is an independent fixture encoder, not a runtime decoder fallback.

## Strict isolation and recovery

Workers enter a kill-on-close, single-process, memory-bounded Job Object at
creation via PROC_THREAD_ATTRIBUTE_JOB_LIST (Windows 10 / Server 2016+).
No-capability AppContainer identity is verified before resume. A zero-length
profile lease in the ACL-verified workspace is created and flushed before
profile creation, and held exclusively while the controller is alive. Next
admission in the same workspace tries to recover unowned profile leases;
live leases are skipped. No arbitrary directory/profile deletion is performed.
A failed OS deletion retains the lease for later retry. Abandoned workspaces
must be reopened to recover them; this does not implement a machine-wide
profile scavenger or power-loss durability proof.

The runtime test terminates a separate controller after observing its live
decoder, waits for kernel job termination, verifies a retained lease, then
reopens that workspace and verifies successful decode and lease removal.
Additional test-only probes check private writes, child creation and environment
inheritance. These tests complement, not replace, a security audit.

## Windows combined qualification

Use the existing Python environment and a trusted explicit FFmpeg executable.
From a committed checkout:

```powershell
& $python validation/release_readiness/run_qualification.py --profile media --scratch $scratch `
  --native-media-ffmpeg $ffmpeg --require-video-codecs --jobs 8
```

Both restricted and AppContainer runs preserve per-case JSON evidence,
including failures; the strict codec flag requires every codec/container case.
Without that flag, unsupported codecs remain explicitly unqualified and must
not be described as passed. The full media profile also executes the previous
native media and strict runtime regressions.

## Independent labeled image corpus

Use an authorized local copy of DISC21 (https://sites.google.com/view/isc2021/dataset)
or a separately labeled corpus. Observe its data license. The following
builder uses official query_id/reference_id labels and deterministic nonmatching
references. This is pair classification, not full-corpus retrieval AP.

```powershell
& $python intelligence/library_intelligence/build_disc21_pairs.py --dataset $dataset --queries $queries `
  --references $references --ground-truth $groundTruth --output $pairs
& $python validation/release_readiness/run_qualification.py --profile media --scratch $scratch `
  --native-media-ffmpeg $ffmpeg --require-video-codecs --jobs 8 `
  --image-corpus $dataset --image-pairs $pairs --image-provenance "DISC21 official annotations; held-out subset"
```

The default image corpus gate requires 1000+ positive, 1000+ negative pairs,
1000+ distinct byte digests, fixed .97 decision threshold and .95 precision,
recall and F1. The report retains per-pair scores and per-stratum results.
A missing corpus is not run, never a passing accuracy claim. Random
nonmatching references are not an exhaustive hard-negative retrieval test;
use independent hard-negative labels for stronger validation. No dataset
is downloaded or mutated automatically.

## Evidence interpretation

Portable algorithm tests, generated video fixture tests, native Windows
runtime tests, and external real-image accuracy measurements are separate
evidence classes. A high individual match similarity is not Precision or
Recall. CI or a previous commit passing does not qualify a new commit.
