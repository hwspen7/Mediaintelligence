# Dependency and release evidence

The native build generates a direct configured-component manifest and an SPDX 2.3 report for the CLI. Each native CI job retains the report and the built CLI SHA-256 in a named evidence artifact. The manifest identifies compiler and CMake versions; Windows system libraries are OS-managed rather than falsely assigned a package version. The report is not a complete transitive SBOM.

The imported Python requirements are not installed by the native build. Their inventory distinguishes exact pins and unresolved ranges. The manually triggered dependency-review workflow queries the public OSV API for exact PyPI pins without installing the packages. A failed query is recorded as unavailable, not clean; a no-finding response does not certify security. This workflow is evidence collection, not release authorization.

Production distribution remains blocked until dependency source and model redistribution permission, transitive inventory, reproducible dependency locking, vulnerability/patch review, license obligations, and production artifact signing have been independently verified. No signing private key is embedded in the repository. A SHA-256 checksum is not a distribution signature.

The extended foundation workflow exercises generated files and coverage-guided parser tests. Run the local soak harness against an explicitly built native benchmark in a disposable environment with adequate space. Its output is exclusive-create JSON Lines; a successful completed marker is evidence of that specific run only.
