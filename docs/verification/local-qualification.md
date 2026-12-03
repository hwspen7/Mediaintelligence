# Local qualification

Run from a clean committed checkout. Windows prerequisites: Visual Studio 2022 C++ desktop tools with Windows SDK, CMake 3.24+, Git, Python 3.12, and .NET SDK for the optional AI package signature verification. Internet access is required for pinned photo/video fixtures and optional dependencies. GPU is not required.

Use a dedicated existing scratch directory outside the source checkout (16 GiB free for quick/soak; 96 GiB for ten million). Each invocation creates a unique child, isolated build, fixtures and report. No real media library is modified. Existing evidence is not overwritten. A failed or interrupted run remains incomplete. The script retains build and log files; inspect them before manually removing the session. The scale benchmark itself removes its own fixtures on normal exit. A killed process may leave its disposable fixture behind.

```powershell
git switch develop
git pull --ff-only origin develop
py -3.12 --version
```

Use the actual Python launcher syntax on Windows:

```powershell
py -3.12 validation/release_readiness/run_qualification.py --profile quick --scratch E:\MediaIntelligence-Test --with-ai
py -3.12 validation/release_readiness/run_qualification.py --profile scale --scratch E:\MediaIntelligence-Test --scale-files 1000000
py -3.12 validation/release_readiness/run_qualification.py --profile scale --scratch E:\MediaIntelligence-Test --scale-files 10000000
py -3.12 validation/release_readiness/run_qualification.py --profile soak --scratch E:\MediaIntelligence-Test --soak-hours 72 --soak-files 10000
```

Create the scratch directory explicitly before use. Change the drive to your actual disposable test storage. Do not run the ten-million-file and soak profiles simultaneously: shared storage pressure would invalidate comparisons. The 72-hour profile exercises one resident native external-scan process, not a complete desktop application. A quick profile without --with-ai explicitly reports omitted model and ANN tests. Passing a profile never automatically qualifies other profiles.

The read-only `media_cli storage-probe <directory>` prints the observed volume identity, available capacity, and physical disk mapping when known. To qualify real multi-device behavior, save probe outputs for directories on two independent physical devices. For hotplug use only an expendable external test device, finish all writes and safely eject through the OS; probe again after removal and reconnect. This is an observation test, not destructive fault injection or proof of safe recovery during active writes.

## Release blockers not closed by these profiles

Full Windows read/network sandbox, independent trusted transaction anchor, OS point-in-time snapshot, Windows hard quota, additional codecs and production UI/inference integration still require implementation or dedicated acceptance. Actual archived user databases and physical power-loss tests need separately authorized disposable equipment and backups. Do not unplug an active system or production disk or simulate power loss on a real user library.

## Windows bounded-volume fault test

Build `media_windows_capacity_tests` and run it only on a newly provisioned, empty, disposable 128–256 MiB NTFS virtual disk labeled `MEDIA_TEST_CAP`. The fixture requires the volume root, fixed drive type, exact label, capacity of 96–256 MiB, at least 80 MiB initially available, and no other visible content except standard NTFS system folders. It rejects the Windows system volume. It creates its own unique child, writes until Windows reports disk-full, then verifies rollback and recovery. The program does not create, format, attach, detach or resize any volume; use Windows Disk Management to provision a disposable VHD and verify the drive letter yourself. This intentionally consumes capacity on the disposable volume, not a real media disk. It is not a per-workspace hard quota implementation and is not automatically executed in ordinary CI.

The resident soak Release thresholds are unchanged. The instrumented CTest smoke bounds the AddressSanitizer quarantine only for that test while retaining leak/error detection. Instrumented working-set samples are not performance evidence.

## Archived database qualification

`python validation/library_integrity/verify_archived_database.py <media_cli> <closed-offline-archive.sqlite> <scratch>` checks an explicitly archived, sidecar-free database using a unique private workspace copy. It validates source bytes before and after, checks the copied database integrity, records canonical typed row counts and digests, invokes the real native migration twice, and compares every original table. Only the copy is opened by the native migration code. The actual original must already be closed; do not point at an active cache or remove SQLite sidecars. The retained workspace contains user data and must remain private. The CI fixture is generated from historical schema, not an actual user's database or a physical power-loss test.

## Targeted native media upgrade (Windows)

Use `--profile media` to build and exercise only the upgraded image
preprocessing, temporal matching, recovery, native video codec and strict
AppContainer fixtures. The six-color MP4 is a repository fixture; no
personal photographs or videos are required. The profile includes a
restricted-token video run and a separate zero-capability AppContainer
run, plus actual private-file read and loopback network denial probes.
A failed isolation probe is a failure, not a reason to downgrade.
The `quick --with-ai` profile separately verifies decoded-image CPU
embeddings against an independent area-resampling and PyTorch oracle.

### Additional generated media transform gates

The Windows `media` profile can additionally exercise image and video CLI decoding in both restricted-token and AppContainer modes using an explicitly trusted FFmpeg fixture encoder with libx264. FFmpeg is not the production decoder.

```powershell
$ffmpeg = (Get-Command ffmpeg -ErrorAction Stop).Source
py -3.12 validation/release_readiness/run_qualification.py --profile media --scratch E:\Personal_Project\MediaIntelligence-Test --native-media-ffmpeg $ffmpeg --jobs 8
```

Without FFmpeg the generated transform checks are explicitly reported as not run; the existing pinned H.264 pixel, isolation and strict video gates remain mandatory. Generated evidence includes positive, negative, short-clip and malformed-input checks, source/executable digests and repeat-after-failure checks. No broad codec accuracy, general network denial or parent-crash profile cleanup is implied.
