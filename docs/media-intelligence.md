# Media intelligence engine

The native visual layer consumes bounded top-down RGB8 pixel views rather than opening codecs or model artifacts. It derives deterministic spatial color grids for the full image, center and quadrants; comparisons support quarter-turn rotations and selected fixed crops. Scores are root-mean-square color similarity, not calibrated probabilities or exact duplicate evidence. Low-texture collisions, arbitrary crop, perspective, color processing, lossy encoding and semantic matching require separate validation. The temporal layer matches contiguous diagonal runs of uniformly sampled frames, with bounded sequence lengths and cancellation. It is not yet a video decoder or robust speed-change matcher. All outputs are read-only candidates. The binary evaluation utility reports confusion counts, precision, recall and F1. Synthetic tests verify mathematical contracts, not population accuracy.

Production codec isolation, ONNX inference, approximate indexing, independent accuracy data, and integration with workspace feature persistence remain separate milestones.

## Native CPU embeddings

The opt-in CPU SDK build adds a C++ ONNX Runtime adapter for fixed 224x224 NCHW float32 tensors and 576/960-dimensional pooled MobileNet embeddings. It checks exact artifact bytes and SHA-256 before constructing a session, validates static I/O names and tensor shapes, rejects nonfinite inputs/outputs and uses CPU-only sequential execution with a bounded intra-op thread setting. The offline parity workflow exports both original checkpoints and compares native outputs to PyTorch on the six pinned photos. The SDK provisioning step checks the official release metadata digest; it is not a separately pinned or signed supply-chain lock. The core remains buildable without this dependency. SDK-internal allocations and execution time are not hard-bounded, and model graphs must be from a trusted offline pipeline. This is not a hostile-model sandbox or production image preprocessing integration. No new model binaries are committed.

## Windows image codecs

The existing restricted worker now dispatches bounded input bytes to the strict BMP parser or explicit built-in WIC PNG/JPEG decoder classes. It does not hand a media filename to a codec or enumerate third-party codecs. The worker checks dimensions and output extent before RGB conversion. The parent continues to validate IPC nonce, CRC and output geometry. This native Windows implementation intentionally avoids adding FFmpeg/OpenCV merely to decode still images. It does not normalize alpha, EXIF orientation or ICC profiles, and WIC decoding may tolerate malformed encodings. Linux general decoding, animated/multi-frame media, video decoding and full filesystem/network isolation remain open. The ordinary shared hash-buffer budget is only 4 MiB, so the optional ONNX model byte snapshots use a separate 256 MiB cooperative quota; runtime internal allocations remain outside it.

## Approximate retrieval

The opt-in HNSWlib adapter accepts a single validated feature key, bounded record capacity and estimated payload budget. Normalized inner-product candidates are reranked by the existing exact cosine implementation and sorted deterministically on score and digest. The in-memory graph is reconstructible; it is not a persistent untrusted index format. The test checks 64 queries against a brute-force 4096-vector oracle, requiring recall@10 >= 0.95 and the planted top neighbor. It is a synthetic ANN recall gate, not media similarity accuracy. The optional source is fixed to HNSWlib commit 3f3429661187e4c24a490a0f148fc6bc89042b3d. The ONNX CI provisioner uses the official version-fixed NuGet package and requires dotnet signature verification rather than relying on an unavailable GitHub release metadata endpoint. The package identity and SHA-256 are retained; an independently pinned author certificate and complete dependency lock remain necessary for a release.

## Read-only image workflow

The CLI connects the native visual engine to the private workspace, bounded source reads, Windows digest-pinned worker (BMP/PNG/JPEG), or Linux strict BMP decoder. The visual database uses decoded-pixel SHA-256 and exact geometry as the cache key, so a different codec result cannot silently reuse a prior descriptor. Reads are verified for stable identity; the feature cache is reconstructible and is not trusted mutation evidence. The natural transform fixture checks rotation, resize, fixed crop, lossy JPEG and unrelated-photo pairs against predetermined labels, with repeat-run cache hits and unchanged media bytes. The fixed 0.97 score threshold and 0.90 precision/recall gate are experimental, not calibrated production thresholds. The small corpus cannot establish general accuracy. The Linux test uses BMP containers, including BMP copies of independently JPEG-decoded pixels.

## Platform compatibility corrections

The signed NuGet Linux SDK may omit the SONAME symlink. Provisioning reads the ELF dynamic metadata with readelf and restores only the validated runtime alias within the isolated SDK; mismatched binaries fail closed. Windows native ONNX parity passed on the six-photo fixture for both pooled models. For the pinned HNSWlib source, the adapter uses explicit random-level insertion under its own mutex instead of the unused deleted-node replacement path that triggered MSVC C4701. No compiler warning is disabled. Size publication is atomic. These changes require fresh platform verification; earlier passing results do not imply the newest revision has passed.

The MSVC C4701 warning persisted even with explicit-level insertion, because the compiler diagnoses the upstream replacement function when instantiating the class. CMake now copies the pinned header directory into the build tree and initializes the single known local declaration in that copy. The source match must occur exactly once; no warning suppression or upstream checkout mutation is used.

## Native pixel-to-embedding and video sampling

The native pixel visitor holds the source handle and decode memory
reservation through feature extraction. CPU embeddings use an explicit,
versioned exact area-integrating RGB8-to-NCHW normalization profile; it
is not silently equivalent to Pillow's antialiased resize. Embedding
cache entries bind model digest, preprocessing profile, geometry and
decoded pixels. The normalized vectors are returned under a common
model/preprocessing comparison key. Accuracy calibration remains required.

The Windows video worker uses Media Foundation for CPU H.264 inside ISO
BMFF, passing a single inherited read-only file handle to a bounded
IStream instead of loading whole media files or passing source paths.
The controller supports 1 s and 5 s sample periods, maximum 2048 samples,
a 16 GiB source cap, finite process budget and explicit timeout. Timestamp
and geometry fields are validated separately from IPC framing. Unsupported
formats, errors and incomplete read loops are rejected rather than
returned as complete. This is a first native codec path: independent
real-video decoder/accuracy tests, broader formats, audio, rotation metadata,
variable-rate/speed alignment and strict isolation qualification remain open.

## Two-pass native video candidate inspection

The CLI now exposes `video-compare` and `video-compare-appcontainer`. Both require a private workspace, digest-pinned worker and two source paths. Five-second sampling is diagnostic; one-second sampling is performed independently even when sparse sampling finds nothing. The source identities must agree across the two passes. The output includes contiguous dense match count, starts, coverage and mean score at the experimental 0.97 threshold with a minimum of three dense frames. This is not exact deduplication, speed-change matching or a general short-clip decision. The 2048-sample cap still bounds the supported one-second review length. The image CLI also exposes `image-compare-appcontainer`; ordinary commands retain their restricted-token default. No command modifies source media. The generated Windows qualification covers H.264 MP4, PNG/JPEG, re-encoding, negative and malformed fixtures; independent population accuracy and broader codecs remain open until separately measured.
