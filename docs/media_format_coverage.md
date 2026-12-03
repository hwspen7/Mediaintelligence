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
