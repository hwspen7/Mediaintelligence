# Semantic classification deployment

The desktop discovers the packaged interpreter at `runtime/python/python.exe`,
the analysis script at `intelligence/library_intelligence/semantic_classification.py`,
and the pinned CLIP assets under `models/semantic`. No user-entered model path,
hash, or inference device is necessary. Automatic selects CUDA when supported
by the shipped runtime and a compatible GPU, otherwise CPU.

## Release preparation

The release builder must supply a relocatable Windows Python distribution
containing the dependencies in
`infrastructure/dependencies/requirements-semantic-classification.txt`.
Select a CPU or CUDA PyTorch wheel appropriate to the intended release.
A regular virtual environment is not a portable interpreter.

After staging desktop binaries in a fresh payload directory, run:

```powershell
python infrastructure/system_services/prepare_semantic_bundle.py --runtime <portable-python> --payload <release-payload>
```

This downloads the immutable CLIP revision, validates asset identities,
executes a CPU inference pass using the staged runtime, relocates the bundle,
and repeats the CPU inference pass from the final payload location.
Only then generate the trusted release manifest covering every file and
complete the existing release qualification and installer workflow.
Do not ship an incomplete payload as an offline-ready release.

## Desktop

Settings / Model inference / Semantic classification provides the model
identity, Automatic / CPU / CUDA, and Prepare / Verify. Verify performs an
actual inference pass. Installed assets are not described as verified until
the check succeeds. A development build without bundled assets may prepare
the default model once after explicit download consent; it does not require
manual SHA-256 entry. No source media is uploaded.

The current classifier identifies visual themes from native image previews
and representative video frames; audio is explicitly unsupported. Scores
are relative model scores rather than calibrated probabilities. Independent
accuracy and Windows release qualification remain separate gates.

## Complete Windows distribution

Build a qualified Release directory first. With a portable Python runtime containing the pinned requirements, reviewed third-party notices and a fresh output location, run:

```powershell
python infrastructure/system_services/build_windows_distribution.py --release build/professional-codec-qualification/Release --runtime <portable-python> --licenses <reviewed-notices> --output <new-candidate-directory> --version <version>
```

Alternatively provide `--python-archive`, `--python-sha256`, `--wheels`, `--wheel-manifest` and `--wheel-manifest-sha256` to construct an embedded interpreter from a trusted official archive and an independently hashed offline wheelhouse. The customer does not need these inputs. The build host must have PyTorch, torchvision and ONNX for MobileNet export. The candidate stages both models, runs real native parity and all four Scan workflows with the packaged interpreter, and records evidence. It intentionally cannot be installed as an authorized release by the standard installer until the independent clean Windows, licensing, signing and existing release gates have passed. A CPU build cannot promise CUDA; ship a compatible CUDA runtime variant and qualify it independently.

## Independent clean Windows and installation

On a Windows host with Windows Sandbox installed, run the candidate's
`qualify_windows_sandbox.ps1 -Output <new-evidence-directory> -Launch`.
The generated sandbox maps the candidate read-only, disables networking and
GPU virtualization, copies the payload to a fresh path, checks its hashes and
runs the four actual Scan engines. Review the result files, not merely the
sandbox launch. CUDA requires a separate real-GPU qualification.

The candidate also includes `install_windows_distribution.ps1`, a native
PowerShell bootstrap that checks the independent manifest and app signer,
verifies every payload file before executing the bundled Python installer,
and rejects qualification-only manifests. A final signed publisher wrapper
must supply the trusted manifest digest and signer automatically; no manual
SHA entry is expected from an end user. Signing keys and release authorization
are not generated or bypassed by these build scripts.
