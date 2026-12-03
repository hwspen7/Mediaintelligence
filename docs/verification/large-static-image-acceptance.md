# Large static image acceptance

Ordinary AppContainer still review uses read-only inherited file handles and a
4 MiB typed block protocol. The old 32 MiB shared-memory message remains bounded.
The still policy admits up to 1 GiB encoded source for handle/mapped still
codecs, 32768 pixels per axis, and 64 Mi pixels (192 MiB RGB8). This is a bounded
review policy, not unlimited format support. The application explicitly budgets
up to 2 GiB isolated decoder process memory and 600 seconds; the lower-level API
honors a caller's smaller limits. The shared worker budget prevents concurrent
large decoder reservations from exceeding that ceiling.

JPEG/PNG/JPEG XR/static GIF use WIC handle-based scanlines; BMP uses strict
24-bit BI_RGB rows; WebP uses a mapped source and full raster decode. HEIF/AVIF
and JXL use a mapped source, preflight dimensions and bounded full-raster output
in chunks. HEIF projects bands rather than allocating a second whole RGBA16
image. RAW demosaiced review uses a mapped source and distinct sample-domain
label. Managed PNG/JPEG/classic TIFF and professional HEIF/JXL use the same
large raster transport; WIC ICC conversion uses device rows.

Qualification requires actual normal-path pixel and quality oracles:
- large common PNG/JPEG/BMP/WebP/GIF, encoded PNG/BMP >32 MiB;
- managed PNG/JPEG plus full-reference comparison;
- AVIF and JXL 24 MP and 48 MP, managed/unmanaged, complete quality;
- high-entropy lossless JXL encoded >32 MiB, no padding;
- source identity, truncated-input rejection and full transport coverage.

The newly registered tests must pass on their exact Windows build before
acceptance. HEIC-specific samples, 64 Mi-pixel boundary, RAW cameras, animated
sequences and codec internal allocation behavior need separate real evidence.
