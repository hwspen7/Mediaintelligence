# Media format coverage

Discovery is provisional: a recognized filename extension does not establish decoder support.

## Native Windows workers

The image worker uses explicit Microsoft WIC CLSIDs and content signatures, not arbitrary codec discovery. It routes BMP, JPEG, PNG, single-frame GIF, single-page TIFF, single-entry ICO, JPEG XR, WebP and HEIF/AVIF-family input. The latter formats require the corresponding trusted system codec and successful operation inside the existing AppContainer. Multi-frame images remain rejected; the single RGB8 result cannot represent an animation or a multi-page document. Camera RAW files are not qualified, even if a TIFF-compatible preview is decodable. Alpha, orientation, ICC/HDR fidelity and high-bit-depth quality are separate qualification requirements. Encoded and decoded image IPC budgets remain 32 MiB each.

The audio worker routes WAV, MPEG audio, MP4-family, FLAC, ADTS AAC, EBML/Matroska, Ogg and ASF by signature. Native audio stream enumeration precedes selection. Explicit PCM, float, AAC, MPEG, FLAC, ALAC, Opus, WMA and Dolby codec routes still depend on OS decoder availability. Quality results use decoded PCM16; high bit depth is not preserved. Ogg/Vorbis, AIFF, APE, WavPack, DSD, other specialty containers and encrypted content are not qualified by this change.

Video picture decoding is unchanged.

## Qualification

- `bmp_decode`: known PNG/JPEG/BMP and new single-frame GIF, TIFF and indexed BMP pixels and output bounds.
- `audio_format_native`: mandatory AppContainer WAV and FLAC checks against independent PCM geometry, duration and amplitude oracles; malformed input rejection and original file preservation.
- `desktop_review_self_test`: extension discovery and existing analysis behavior.
- Optional platform codecs, broad audio/video container and codec combinations, multi-frame/high-bit-depth images and a bundled multi-codec backend require further qualification. No unisolated external decoder fallback is authorized.

## Extended static build

`MEDIA_ENABLE_EXTENDED_CODECS=ON` selects a statically linked FFmpeg backend in the existing workers. Requires MSVC and vcpkg x64-windows-static (FFmpeg avcodec, avformat, swscale, swresample). Inputs are shared memory or inherited read-only IStream; the demuxer allowlist rejects playlists and nested opens are denied. Software decode uses one thread and existing process budgets. The extended build routes audio to FFmpeg and routes images with no native decoder (or unavailable optional native codec) to FFmpeg. It still returns RGB8 and PCM16, rejects multiple image frames, and does not expand video picture decoding. Exact format/codec combinations must pass independent fixtures before being declared supported. The expanded dependency profile is not the default build and has not yet been qualified on Windows. Static FFmpeg redistribution requires compliance review (including license and relinking/source obligations).

The extended configuration adds real lossless RGB pixel oracles for PPM, WebP, JPEG 2000 and TGA 2.0, and AIFF PCM sample evidence. The dedicated Extended codec qualification workflow builds the static profile and requires all decoder, audio and isolation tests to pass. The vcpkg checkout SHA is logged; a reproducible pinned supply-chain manifest and license review remain release prerequisites. TGA without the 2.0 footer is not qualified. JPEG XL depends on whether a decoder was actually compiled into the linked FFmpeg. Animated PNG is explicitly rejected rather than silently analyzed as a still image.

## Shared discovery registry and reproducibility

The Qt browser, image/video inventory and dedicated audio inventory use the shared format registry. Candidate routes are not runtime support claims. The legacy inventory intentionally continues returning `MediaKind::other` for audio; dedicated audio inventory handles it. The extended CI pins vcpkg commit `ba33ef1a2fb3c6519e819cd767bb8fd1677f1323` and the checkout action. The first extended CI identified a missing Radiance HDR codec enum and a repository directory-depth violation; the source layout and codec detection were corrected. A new run must verify the fix. License review, an SBOM and redistribution compliance are not completed.

## Precision update

The static audio backend converts decoded samples to interleaved float64 at the original sample rate, without PCM16 quantization, and uses a shared normalized-sample analysis path. The existing evidence range requires explicit limiting to [-1,1], and authenticated wire metrics retain micro-unit resolution. The native Media Foundation path still returns PCM16. A new pure math test checks a single PCM24 LSB, and a worker test checks a sub-PCM16 PCM24 signal against its independent expected amplitude. This is not a lossless full-range floating-point wire protocol; that remains unqualified.

## Extended SDR video route

The existing native H.264/HEVC/AV1/VP9 path remains unchanged. Extended builds add a software route for non-ISO/EBML containers and native readers that report an unsupported codec. It emits the same authenticated sample and page structures, using actual presentation timestamps and full-pixel SDR quality analysis. It explicitly rejects high-depth, unqualified color metadata and unsupported crop rather than pretending to preserve HDR. An independently constructed uncompressed AVI fixture exercises exact RGB values, content-relative time, page boundaries and all-frame quality. The AVI bytes were independently checked with FFmpeg before adding the C++ fixture. This route is not yet qualified on Windows and does not replace the native HDR path.

The standalone desktop UI target also consumes the shared registry header, with no dependency on the native core target. The extended workflow includes video-only changes in its trigger and requires the new AVI oracle.

## Audio evidence protocol 14

Supersedes the temporary precision policy above. RMS, peak, channel diagnostics and correlation now use explicit IEEE-754 binary64 little-endian wire fields, independently validated for finiteness, extent, domain and consistency. The authenticated observation declares PCM16 or normalized float64; the CLI reports this actual worker field rather than inferring it from its own build. The float64 domain preserves over-full-scale values within a finite +/-16 sample budget; larger or non-finite values are rejected, not clipped. The existing near-full-scale counter retains its threshold and is not a subjective clipping detector. Tests cover a single PCM24 LSB, a float32 WAV at 1.25, exact wire roundtrip, and NaN rejection. This is still limited to the existing 8-192 kHz, eight-channel and time/fingerprint budgets, and native Media Foundation still converts to PCM16. New Windows qualification is required.

## P0-04: camera RAW development

Extended builds statically link the pinned vcpkg LibRaw 0.22.3 port, with lossy DNG decoding enabled. A bounded content classifier identifies DNG/CFA TIFF directories (including SubIFDs), CR2, CR3, RAF and selected other RAW signatures before ordinary image decoding; a recognized RAW never falls back to an embedded preview. The worker uses memory input, unpacks sensor data and develops a full-resolution RGB8 sRGB rendering with automatic brightening disabled. It rejects unsupported or multi-shot data and preserves the existing AppContainer/Job Object limits. The CLI explicitly labels image quality as rendered RGB8. Independent synthetic CFA DNG fixtures have no JPEG preview and exercise sensor geometry, different known exposures, deterministic rendering, output bounds and truncated data. The ordinary build must reject recognized RAW instead of analyzing its preview.

This implements a RAW development route, not sensor-native high-bit-depth quality or comprehensive camera qualification. Current 32 MiB IPC and 16-megapixel sensor preflight bounds exclude many modern camera originals. Orientation, RAW color calibration validation, high-resolution streaming, multi-shot RAW and independent real-camera CR2/CR3/NEF/ARW/RAF/ORF/RW2 fixtures remain open. No distribution license approval is implied. Windows extended qualification must pass before marking the new route verified.

## P0-04 / P0-08: independent precision evidence path

The precision command `image-precision-appcontainer <workspace> <image-worker> <worker-size> <worker-sha256> <source> [frame-index]` uses an inherited read-only file handle (up to 512 MiB encoded), not an encoded shared-memory copy. The isolated worker returns 200 bytes of validated binary64 sample evidence. Geometry is limited to 100 Mi pixels and the job defaults to 1 GiB, 120 s. LibRaw unpacks actual sensor planes (integer16 or float32 storage; not original ADC bit count) with explicit shot selection, reports storage geometry including margins and basic uncorrected black/white/flip metadata, and never develops or normalizes the samples. Native PNG/TIFF/JPEG/BMP exact pixel layouts are handled with row blocks; unsupported layouts fail explicitly. Integer statistics remain in code units, floating values are not clipped or gamma-corrected. The reported variance is population variance. It is not a full perceptual-quality report. Existing rendered RGB8, preview and similarity paths are unchanged; Qt is not yet wired to this separate command. A 4200x4200 CFA DNG exceeds legacy encoded IPC size; independent 16-bit and float32 TIFF oracles and exact sensor fixtures exercise the new path. Actual camera corpus, multi-shot fixtures, ICC/EXIF application, additional high-depth formats and genuinely tiled RAW decompression remain separate work. Latest Windows tests are required.

Extended precision builds additionally use pinned LibTIFF 4.7.2 for classic TIFF. The decoder reads exact signed/unsigned 8-, 16-, 32-bit or float32 code samples from strips and tiles, contiguous or separate planes. Tile padding is excluded, allocations and directory counts are bounded, and no path or external resource is passed to the library. BigTIFF, packed samples, subsampled YCbCr, ICC transforms and unqualified color layouts are not claimed. LibRaw float-to-integer conversion is explicitly disabled on the sensor route. Independent tiled signed/unsigned 32-bit oracles use values near the numerical extremes and partial edge tiles; latest CI must verify them.

The desktop Details scheduler now requests precision evidence for selected PNG/TIFF and known RAW filename candidates, through the same authenticated image-worker invocation. A Precision tab appears only after a valid report, and ordinary successful 8-bit quality reports do not gain a duplicate tab. The existing Quality tab still reports rendered RGB8 evidence or its actual failure. The desktop does not yet expose RAW shot selection; the CLI accepts the frame index. X3F and MRW were added to discovery. The ordinary build can produce WIC precision results, while LibRaw/LibTIFF require the extended build.
