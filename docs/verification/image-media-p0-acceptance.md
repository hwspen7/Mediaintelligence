# Image and media P0 acceptance

This ledger distinguishes extension discovery, actual native decoding, and
preservation of source evidence. `image-capabilities-json` reports the
extension registry; `inventory_only` means the image cannot be processed by
the native image worker. A format is accepted only after representative real
files and hostile inputs pass on Windows in the isolated worker. Linux's
native image path currently decodes only bounded 24-bit BMP.

| Gate | Present implementation | Acceptance still required |
| --- | --- | --- |
| P0-01 Common image decode | Windows: bounded BMP, PNG, JPEG; this branch adds single-frame GIF/TIFF through WIC and WebP through pinned static libwebp. | Run Windows worker and AppContainer tests on real files, palette/CMYK/alpha/EXIF variants; document failed codecs and compare pixels to independent oracles. |
| P0-02 Common audio decode | Windows Media Foundation produces bounded PCM16 evidence for WAV, MP3, M4A and FLAC. Pinned stereo FLAC, 24-bit WAV, float WAV, MP3 and M4A fixtures exercise isolated decoding, channel selection, duration, repeatability and malformed FLAC input. | Run the expanded Windows matrix, then add real recordings, more channel layouts/sample rates, seek and corrupt stream variants with independent PCM and duration oracles. |
| P0-03 Common video decode | Existing Windows Media Foundation SDR path has bounded worker and codec-specific tests. | Exhaustive codec/container matrix, independent frame/timestamp oracles and adverse streams on target installations. |
| P0-04 Professional RAW | DNG, CR2, CR3, NEF, ARW, RAF, ORF, RW2 and PEF are discovery-only. A real iPhone 7 Plus DNG now has pinned CC-BY attribution, digest, TIFF container, orientation and mosaic geometry checks; it is explicitly marked `decode_accepted: false`. | Licensed, pinned decoder in isolation; multiple camera-specific real RAW files, demosaicing, black level, white balance and metadata/color oracles. |
| P0-05 HEIF/AVIF | Extensions are discovery-only. | Independently pinned, isolated decoder with sequences, depth, alpha, ICC, HDR and malicious-input gates. |
| P0-06 JPEG XL | Extension is discovery-only. | Isolated pinned decoder, color/animation/orientation and large-file adversarial gates. |
| P0-07 Animated images | GIF native LZW, APNG reconstruction with explicit WIC PNG decoder, pinned libwebp animation, and classic TIFF independent pages use versioned RGBA16 projection pages through the existing AppContainer worker. Static PNG rejects APNG controls. | OPEN: latest Windows end-to-end CI, animated JPEG XL, HEIF/AVIF sequences, true native high-depth/HDR and ICC, sequence-wide analysis and desktop consumers, real/adversarial corpus and scale qualification. |
| P0-08 16/32-bit images | Native output is RGB8. | Typed high-depth or float IPC and feature pipeline, exact numeric/color oracle, overflow/NaN limits, memory budget. |
| P0-09 HDR floating point | No end-to-end preserved HDR image path. | Linear float/high-depth storage, transfer functions, color primaries and independently measured HDR oracles. |
| P0-10 ICC, alpha, EXIF | RGB8 output has no alpha, ICC or EXIF payload; source bytes remain read-only. | Explicit metadata and profile policy, orientation/color-managed pixels, alpha compositing choices and round-trip oracles. |
| P0-11 High-depth and float audio | PCM16 analysis path; some high-depth input support does not preserve high-depth output. | Versioned typed sample IPC and end-to-end measured 24/32-bit integer and float fidelity. |
| P0-12 SVG sanitization | SVG is discovery-only and never sent to native image decoder. | Sandboxed safe rasterizer, deny external entities/URLs/scripts, complexity bounds and malicious fixture corpus. |
| P0-13 Large images | Current image source and RGB IPC are bounded; width/height capped at 8192 in WIC path. | Tiled streaming decode, global resource accounting, edge-tile/orientation/color correctness and large real-file memory tests. |
| P0-14 Format registry | Central extension registry and CLI capability report added here. | Windows CI and package-level checks must confirm actual codec availability and the full decode matrix. |
| P0-15 Real-sample acceptance | Two public-domain/CC0 source photographs with pinned commits and hashes feed Windows isolated RGB8 pixel comparisons. GIF/TIFF/WebP variants are derived encodings of those photos, not camera-origin codec files. A genuine CC-BY DNG is pinned for RAW source/container provenance, without an accepted RAW decode. | Broader real encoded corpus, hashes, rights, high-depth/RAW/HDR/animation/audio/video variants and independent per-format decoded pixel or sample oracle results. Missing samples must fail acceptance. |
| P0-16 Dependencies and licensing | Direct component SPDX and risk report exist; WebP decoder source is pinned to libwebp v1.6.0 commit 4fa21912338357f89e4fd51cf2368325b59e9bd9, with its COPYING retained in the build. Transitive obligations remain unresolved. | Reproducible lock, transitive SBOM, redistribution rights for every codec/model, patch review and signed release artifacts. |

These gates remain open until their stated evidence passes; adding an
extension to the registry or obtaining a decoder instance does not close one.
