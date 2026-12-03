# Desktop integration
The existing Qt workspace remains the entry point. Analysis is read-only and never authorizes archival.

| Qt entry | Backend evidence |
| --- | --- |
| Analyze / Selected media or Open media | Native image, audio or video quality |
| Analyze / Library files | Completed image/video SQLite catalog, paged |
| Analyze / All video frames | Full decoded visible-frame quality and cadence summary |
| Analyze / Reference image quality | Registered full-resolution luma comparison |
| Sequences / Native frame quality | Raw sequence JSONL |
| Sequences / Color-managed frame quality | Ordinary image-quality managed sequence route |
| Sequences / Semantic comparison | Per-frame model and color provenance |
| Sequences / Library match evidence | Persisted edge records including sequence and partial frame matches |

Quality tabs reflect the engine's actual JSON fields. Null values are not fabricated; incomplete analysis is explicitly identified. The source fingerprint is required for live quality evidence. Historical catalog evidence is displayed as recorded, not a new validation. Native EXR, RAW, HDR and Alpha data appear only when provided by the engine. An unsupported format or decoder failure is not treated as success. The heatmap path retains its existing RGB8-specific contract.

Existing scan, archive, recovery, rename, audio audition and heatmap engines are retained. Sequence and partial match categories must not enter archive approval. Model dimensions are shared between scan and sequence comparison.

## Verification
Run on Windows with the professional codecs, ONNX and Qt dependencies provisioned:
- Build `media_desktop`, `media_cli` and `media_library_review`.
- Run `ctest -C Release --output-on-failure -R "desktop_smoke|desktop_review_self_test"`.
- Run complete native and professional-codecs qualification.
- Independently verify mixed media, ICC and HDR samples and check every displayed value against the corresponding CLI evidence.

Not a delivery certificate: waveform/spectrogram browsing, frame thumbnail playback, calibrated real-world accuracy, installer packaging and license/runtime dependency deployment require separate implementation or qualification. A successful commit does not imply a successful desktop build.
