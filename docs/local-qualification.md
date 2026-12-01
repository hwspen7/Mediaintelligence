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
py -3.12 tools/run_qualification.py --profile quick --scratch E:\MediaIntelligence-Test --with-ai
py -3.12 tools/run_qualification.py --profile scale --scratch E:\MediaIntelligence-Test --scale-files 1000000
py -3.12 tools/run_qualification.py --profile scale --scratch E:\MediaIntelligence-Test --scale-files 10000000
py -3.12 tools/run_qualification.py --profile soak --scratch E:\MediaIntelligence-Test --soak-hours 72 --soak-files 10000
```

Create the scratch directory explicitly before use. Change the drive to your actual disposable test storage. Do not run the ten-million-file and soak profiles simultaneously: shared storage pressure would invalidate comparisons. The 72-hour profile exercises one resident native external-scan process, not a complete desktop application. A quick profile without --with-ai explicitly reports omitted model and ANN tests. Passing a profile never automatically qualifies other profiles.

The read-only `media_cli storage-probe <directory>` prints the observed volume identity, available capacity, and physical disk mapping when known. To qualify real multi-device behavior, save probe outputs for directories on two independent physical devices. For hotplug use only an expendable external test device, finish all writes and safely eject through the OS; probe again after removal and reconnect. This is an observation test, not destructive fault injection or proof of safe recovery during active writes.

## Release blockers not closed by these profiles

Full Windows read/network sandbox, independent trusted transaction anchor, OS point-in-time snapshot, Windows hard quota, additional codecs and production UI/inference integration still require implementation or dedicated acceptance. Actual archived user databases and physical power-loss tests need separately authorized disposable equipment and backups. Do not unplug an active system or production disk or simulate power loss on a real user library.
