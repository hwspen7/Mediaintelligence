# Professional codec completeness

The existing branch now uses a pinned static professional build for JPEG XL,
HEIF/AVIF, OpenEXR, LibRaw, Little CMS, TIFF, FLAC, zlib and FFmpeg.
The latter is configured without GPL, nonfree, network, device or hardware
features. Static LGPL redistribution/relinking and patent/license review
remain mandatory before a public release.

## Scope and gates

- PSD and PSB stored RGB/grayscale merged composite: raw, PackBits, ZIP and
  ZIP prediction; 8/16-bit integer and 32-bit float, unknown extra channels
  retained. ZIP decoded extent capped at 512 MiB. No layer rendering, CMYK/Lab
  conversion, indexed color, bitmap or arbitrary Photoshop editing.
- JPEG XR (JXR/WDP/HDP): ordinary WIC RGB review and direct typed native
  decoded integer, half, float and signed fixed-point code evidence for the
  allowlisted layouts. Fixed-point codes are not calibrated physical values;
  packed or non-RGB native layouts need a separate representation.
- RAW: LibRaw routing extended across established camera families; model and
  compression mode support is still determined by actual decoder success.
  Twelve CC0 real files have pinned asset hashes. Single-plane CFA sensor
  data has cross-build rawpy comparison; multilayer sensors remain review
  projection only. Native proprietary random access is not implied.
- Audio: existing WAVE and FLAC native paths are kept; professional MP3 uses the
  same bounded AV backend as other compressed audio. Additional
  professional AV audio supports allowlisted PCM, ALAC, Opus, Vorbis, WMA,
  AAC, MP3, AC3/EAC3/DTS, APE, WavPack and TTA in self-contained containers.
  Decoded normalized PCM is used for fingerprint/quality; float overshoot
  saturates, and integer64 is a binary64 review domain.
- Video: existing Media Foundation H264/HEVC/VP9/AV1 in ISO/EBML preserved,
  including native P010/HDR. Additional AV codecs support bounded CPU SDR
  RGB display projection including common legacy/editing formats. No
  claim of native high-depth or HDR for the additional AV path.

FFmpeg consumes only the inherited read-only source through custom AVIO.
Secondary opens are denied and only explicit self-contained demuxers are
allowed. CPU decoder, packet, pixel, duration, stream count, process memory
and time budgets remain enforced. Decode failure never authorizes mutation.

Acceptance requires actual PSD/PSB native sample oracles, JPEG XR native
lossless samples, the pinned camera matrix, and professional AV actual
encoded audio/video matrix in the same Windows AppContainer build. Synthetic
or encoder-side validation is not sufficient evidence of worker acceptance.
Unsupported variants must remain explicit. The latest CI is not yet accepted.
