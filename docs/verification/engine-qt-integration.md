# Engine and Qt integration candidate

This candidate preserves the Engine native codecs, worker IPC and analysis algorithms. It imports the modular Qt shell, MIT license, UI tests and independent Qt workflow from the Qt branch, and ports native report, sequence and library match entry points to the Engine CLI. The old Qt precision and color request numbers conflict with Engine sequence IPC and are intentionally not enabled; the UI uses the Engine quality evidence instead.

This is not a complete merge. Native codec changes unique to the Qt branch, exFAT snapshot handling, format registries, precision commands, and extended codec tests still require separate reconciliation. Keep both source branches until code review and full Windows native, professional codec, ONNX and Qt qualification pass.
