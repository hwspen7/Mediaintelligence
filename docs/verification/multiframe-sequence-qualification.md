# Sequence qualification

The default Windows worker implements GIF, APNG, animated WebP and classic
multipage TIFF. These are bounded RGBA16 analysis projections; they do not
preserve all native color metadata or sample types. The optional JPEG XL and
HEIF/AVIF adapters require separately built, explicitly approved static SDKs.

## Build and test

Run from the repository root on Windows:

    cmake --preset native
    cmake --build --preset native --parallel
    ctest --preset native --output-on-failure

Run the isolated independent fixture matrix using Pillow 11.2.1:

    python -m pip install Pillow==11.2.1
    python validation/image_precision/verify_native_image_sequences.py --cli build/native/Release/media_cli.exe --worker build/native/Release/media_bmp_worker.exe --output native-image-sequences.json

For full sequence quality and comparison, the CLI takes the initialized trusted
workspace, worker executable, expected byte count, expected SHA-256, then one
or two source paths. Commands:

- image-sequence-jsonl-appcontainer
- image-sequence-analysis-jsonl-appcontainer
- image-sequence-compare-appcontainer

The worker must be verified and isolated; provisional pages do not establish
success. No command authorizes deletion.

## Extended static SDK

Set MEDIA_SEQUENCE_SDK_ROOT and MEDIA_SEQUENCE_SDK_MANIFEST_SHA256 during CMake
configuration. The root must include sdk-manifest.json and complete include,
lib and licenses subdirectories. Manifest schema 1 requires these fields:

- libjxl: 0.13.0
- libheif: 1.23.7
- runtime: MT
- dynamic_plugins: false
- files: array of relative path and sha256 objects covering all SDK files
- libraries: ordered array of relative lib/*.lib paths

Required license paths: licenses/libjxl-LICENSE, licenses/libjxl-PATENTS and
licenses/libheif-COPYING. Required headers include jxl/decode.h,
libheif/heif.h, libheif/heif_sequences.h and libheif/heif_security.h.
The SDK must provide static HEVC and AV1 decoders; the manifest hash must come
from an independently trusted build/verification record, not be generated
from an untrusted SDK directory and treated as authentication.

The worker uses a static CRT. A .lib filename alone does not prove a static
closure. Check the linked PE import table, retain the transitive dependency
lock and license obligations, and independently verify the SDK and its
configuration. LGPL relinking obligations and patent considerations require
separate release review. Do not distribute an extended worker until these
gates pass.

## Real encoded corpus

Use validation/image_precision/verify_real_sequence_corpus.py with --cli,
--worker, --manifest, --corpus and --output. The manifest must have schema 1
and a samples array. Every sample must include format, path, sha256,
provenance (HTTPS), license, attribution, oracle_method, real_encoded (true),
repeat_model, repeat_count and frames. Every frame must include width, height,
duration (null for independent TIFF pages), and rgba16le_sha256.

At least two distinct source hashes per GIF, APNG, WebP, JPEG XL, HEIF, AVIF
and TIFF are mandatory; all frames must match independent decoded oracles.
The corpus verifier does not itself supply licensed files or prove that a
declared oracle was independently produced. The current worker admits sources
up to 32 MiB; this does not qualify the separate >512 MiB acceptance gate.

## Remaining boundaries

The new double-precision color and binary64 primitives are separately tested
mathematical components. They are not wired to full typed codec IPC.
OpenEXR deep/multipart/multilevel, proprietary compressed RAW block access,
complex ICC transforms, full CICP coverage, original camera/exposure samples,
large-file streaming, semantic model integration and signed desktop release
remain independently open until implementation and evidence are available.
