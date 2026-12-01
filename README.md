# MediaIntelligence

A native Windows media management project designed around safety, accuracy, and efficiency. The intended desktop application runs locally on CPU hardware without requiring a GPU.

## Development status

The native C++ foundation currently provides read-only recursive media inventory, extension-based classification, deterministic ordering, cancellation support, error reporting, and link avoidance. It does not yet detect duplicates, rename files, perform archival operations, or provide a native GUI. Classification by extension does not establish file contents or decoder support.

## Build and test

Install a C++23-capable compiler and CMake 3.24 or newer. On Windows, use Visual Studio with the Desktop development with C++ workload. Run from the repository root:

```powershell
cmake --preset native
cmake --build --preset native --parallel
ctest --preset native
.\build\native\Release\media_cli.exe "D:\Photos"
```

On Linux, the default single-configuration build normally places the CLI at `build/native/media_cli`. The scanner returns a nonzero status on errors and performs no file modifications.

## Product direction

- C++: desktop application, media recognition, indexing, parallel runtime, safe file operations and batch renaming.
- Python: model export, evaluation and experimental tools.
- Go: optional future download and background utilities.
- Qt Widgets: planned minimal desktop interface with navigation, operation controls and result review.
- Video library management and link downloads: deferred.

Safety takes precedence over accuracy, which takes precedence over throughput. Near-duplicate matches will require independent evidence and review before any destructive operation. See [architecture](docs/architecture.md) for the intended boundaries.

## Original project

The existing Python implementation remains unchanged as a reference for the migration, including its bundled model assets. The original imported README identified [duplicate_image_detection](https://github.com/jeffRao/duplicate_image_detection) as the upstream project. Source and model redistribution permissions must be confirmed before public distribution. The original scripts have not been audited for safe production file operations; do not use them on irreplaceable media.
