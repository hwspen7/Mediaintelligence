# Unified image entry acceptance

The shared routing table determines ordinary still, typed raster, sequence and EXR paths.
All display projections are review-only. Exact original file hashing remains independent.
Typed floating and integer projections are not equivalent to native sample quality or
calibrated color management. Deep, multipart and nonvisual EXR channels do not have an
implicit single-image interpretation.

Acceptance requires the same build to pass:
- Portable typed and EXR projection tests and all existing native regressions.
- Actual encoded PSD, JPEG XR, DNG, PFM, RGBE, TIFF, large PNG and JPEG fixtures.
- Ordinary mixed-format quality and RGB oracle, bounded ONNX review and sparse SQLite
  review through verify_unified_image_entry.py.
- Frame-index owner coverage, complete timeline verification and source hash audit.
- Professional SDK integration with real RAW/HEIF/JXL/EXR samples and explicit
  unsupported-structure diagnostics.

The new mixed-format acceptance is registered in native-ai CI. Do not mark it
passed until that exact build produces successful evidence. Professional SDK
and desktop integration are separate gates. No mutation is authorized by visual
or semantic sequence retrieval.

## Structured EXR integration

Ordinary quality analyzes all native part/level/channel blocks, including deep count planes,
with finite/nonfinite statistics and content-bound native block layout equality. Eligible flat
base-level RGB/Y parts and point-sample deep RGBA/Y-A-Z parts have explicit white-background
review projections; arbitrary scientific channels, volume samples and ambiguous display layouts
remain native-only. Every eligible visual part is indexed by the trusted model. Bounded and
sparse review additionally retrieve native-layout equality, without granting deletion authority
or claiming metadata equality or cross-tiling equivalence. The professional CI now builds
ONNX/HNSW and the codecs together and runs the same mixed-format acceptance including real
encoded multipart and deep EXR fixtures. The gate remains unverified until that run succeeds.
