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
| P0-05 HEIF/AVIF | Optional static libheif 1.23.7 sequence adapter, bounded visual track selection, exact timescale and alpha projection. | OPEN: provision digest-pinned SDK, build and independently qualify HEIC/AVIF stills and sequences, NCLX/ICC, auxiliary/depth tracks, malicious inputs and license obligations. |
| P0-06 JPEG XL | Optional static libjxl 0.13.0 sequence adapter, coalesced RGBA16 projection and exact rational frame timing. | OPEN: provision digest-pinned SDK, build and independently qualify still/animated JPEG XL, ICC/HDR, metadata and adversarial files. |
| P0-07 Animated images | GIF, APNG, WebP, TIFF and optional JPEG XL/HEIF/AVIF sequence backends; AppContainer page protocol; ordered full-sequence similarity, source audit and alpha-aware quality diagnostics. | OPEN: latest default and extended SDK Windows CI, independent licensed real-format matrix, native HDR/ICC, semantic/desktop integration and release acceptance. |
| P0-08 16/32/64-bit images | RGBA16 sequence projection; standalone IEEE binary64 byte reader and full-resolution double-precision quality primitives with independent mathematical test cases. | OPEN: connect native typed samples to every applicable codec and the isolated IPC, including real Float64 scientific files, float32/64 negative and HDR samples, full perceptual metrics and scale. |
| P0-09 HDR floating point | Standalone PQ EOTF/inverse, reference HLG OETF/OOTF, selected NCLX primaries/transfer/matrices and explicit smooth luminance shoulder mapping. | OPEN: native float/HDR codec integration, all relevant CICP combinations, display calibration, ICC transforms and independent real HDR/EXR oracles. |
| P0-10 ICC, alpha, EXIF | Sequence alpha-preserving projection, explicit unassociation primitives and alpha-aware quality on black/white backgrounds. | OPEN: native ICC profile payload, general ICC transforms, complex color spaces, EXIF policy and independent source metadata/round-trip oracles. |
| P0-11 High-depth and float audio | PCM16 analysis path; some high-depth input support does not preserve high-depth output. | Versioned typed sample IPC and end-to-end measured 24/32-bit integer and float fidelity. |
| P0-12 SVG sanitization | SVG is discovery-only and never sent to native image decoder. | Sandboxed safe rasterizer, deny external entities/URLs/scripts, complexity bounds and malicious fixture corpus. |
| P0-13 Large images | Current image source and RGB IPC are bounded; width/height capped at 8192 in WIC path. | Tiled streaming decode, global resource accounting, edge-tile/orientation/color correctness and large real-file memory tests. |
| P0-14 Format registry | Central extension registry and CLI capability report added here. | Windows CI and package-level checks must confirm actual codec availability and the full decode matrix. |
| P0-15 Real-sample acceptance | Existing pinned public-photo and DNG provenance; strict sequence corpus verifier requires at least two independently-oracled real encoded samples for every GIF/APNG/WebP/JXL/HEIF/AVIF/TIFF format. | OPEN: provision actual licensed samples and independent frame hashes/timing, real multi-camera RAW and HDR exposure/target matrix, larger than 512 MiB files. A verifier without a corpus is not evidence. |
| P0-16 Dependencies and licensing | Pinned libwebp; optional extended sequence SDK requires externally trusted manifest digest, exact versions, full file hashes and license files. | OPEN: reproduce and independently verify SDK static dependencies/imports, transitive SBOM and license obligations (including LGPL static relinking), signed desktop installation and package acceptance. |

These gates remain open until their stated evidence passes; adding an
extension to the registry or obtaining a decoder instance does not close one.
