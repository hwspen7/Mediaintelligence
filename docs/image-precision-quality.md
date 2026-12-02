# Image precision and quality (P0/P1/P2)

No semantic search, object detection, OCR, scene classification or generative content editing.

| Priority | Scope | Implementation / remaining boundary |
|---|---|---|
| P0 | High-resolution local matching | RootSIFT, 384/768 native tiles, MAGSAC, independent pixel evidence; real crop/overlay/collage/repeated texture corpus pending |
| P0 | Regional candidate retrieval | Opt-in --trusted-image-precision on existing library index, separate containment edges |
| P0 | Classical restoration | NLM, known PSF deconvolution, deblocking, destriping, explicit mask repair, exposure, white balance, bounded sharpening |
| P0 | Reference and color fidelity | ICC to sRGB, SSIM/MS-SSIM/GMSD, linear RGB MSE, CIE76, conservative reference restoration gate |
| P1 | Dense deformation | Bidirectional flow evidence after global registration |
| P1 | Learned local features | Actual pretrained descriptors/matchers pending |
| P1 | Deep restoration and SR | Tiled ONNX execution; actual restoration weights pending; bicubic is not recovered detail |
| P1 | Deep IQA | ONNX scalar inference; pretrained scoring and actual MOS calibration pending |
| P1 | Artifact diagnostics | Edge width/overshoot, resampling and block evidence; no definitive AI origin or compression history |
| P1 | Same-source fusion | Registered linear-light median; robust alignment and motion rejection pending |
| P2 | Advanced color | 8-bit SDR sRGB only; HDR, high bit depth, RAW and wide gamut pending |
| P2 | Blind deblurring and real degradation | Explicit PSF only; blind estimation pending |
| P2 | Independent production tests | Real matching precision/recall, restoration accuracy, large image library, stress, sandbox integration pending |

New Python paths are trusted-corpus only. Existing native sandbox remains
authoritative for unknown media. No automatic deletion or archive approval.
Restoration writes new sRGB ICC PNG; original details and metadata retention
are not certified. Run Python 3.12 with requirements-image-engineering.txt,
then verify_image_precision.py --repo ... --scratch ... --output ... .
No synthetic result qualifies real restoration or model accuracy.
