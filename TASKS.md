# Dashboard integration and qualification tasks

Candidate branch: `integration/engine-qt`. Inspected application baseline: [`469cca0`](https://github.com/hwspen7/MediaIntelligence/commit/469cca0af85c77a2b2b678bdfe35ac742299d63d). Do not merge into the release branch until all gates pass.

## Completion contract

Only mark **已集成并验证** when the same candidate commit satisfies all four: (1) real application entry point, signal/slot, configuration and build integration; (2) actual Windows production executable builds and starts; (3) actual operation and module-specific runtime evidence; (4) all related tests, including the original 30 algorithm/boundary tests and the full existing regression inventory, pass. The only permitted status values are 未开始 / 进行中 / 已集成并验证. Independent modules, core-only tests, UI placeholders, and unexecuted patches do not qualify.

Read this file at the start of each continuation. Work in ID order; if blocked, record the condition and continue other executable work. Attach evidence to each status change with commit SHA, build and command, exit code, test report, operation and evidence path/link. No unverified release or merge.

## Repository and environment audit

- Complete recursive tree inventory inspected: 588 tracked blobs, not truncated. Production entry points, Home, Quick Scan, grant/worker boundaries, CLI, native decoder protocols, review DB, inventory, watcher, build files and CI workflows inspected. A full line-by-line review of all 588 files has **not** been completed.
- Local cumulative source package from prior work exists, but is not applied to this branch. Its independent tests cannot be attributed to the production application. In particular 09 and 10 are 进行中, not verified.
- Current execution environment is Linux x86-64; git, CMake and GCC available; no Windows/MSVC/Qt SDK or accessible user desktop. Attempted `git ls-remote https://github.com/hwspen7/MediaIntelligence.git refs/heads/integration/engine-qt` failed: `Could not resolve host: github.com`. GitHub connector supports remote source reads/writes, not a local checkout or Windows shell.
- Baseline Actions runs: [Native build and tests #47439939250](https://github.com/hwspen7/MediaIntelligence/actions/runs/47439939250) and [Qt desktop workspace #47439939256](https://github.com/hwspen7/MediaIntelligence/actions/runs/47439939256) both queued, conclusion null at inspection. Qt workspace workflow builds `media_desktop_ui` fixture target, not the complete professional production binary; professional-codecs job of Native build is needed as well.
- No fresh actual application runtime evidence for any of the 22 at this revision. No fresh original 30-case regression result attributable to this revision. Previous 68/68 result was from an earlier revision and cannot be transferred.

## 22 tasks

| ID | Name | Status | Integration points | Verification method | Evidence / current limitation |
|---|---|---|---|---|---|
| 01 | Volume Utilization | 进行中 | home.cpp: HomePage::refresh/finish/render; quick_scan.hpp: devices; storage_charts.hpp | Real filesystem free/capacity; alias dedup; All Storage and per-drive switches; compare rendered values | Production E2E entry added (normal storage acquisition, volume switch, Windows capacity oracle and JSON/screenshot); not executed; verified runtime evidence: none. |
| 02 | Media Composition | 进行中 | quick_scan.hpp: Totals/scan; home.cpp: finish/render; storage_profile_qt.hpp | Authorized fixture tree; count/byte oracle for each family; per-volume reconciliation; revoke | Existing metadata-only path; current commit not run; verified runtime evidence: none. |
| 03 | File Size Distribution | 进行中 | quick_scan.hpp: SizeDistribution; home.cpp: size filters; storage_charts.hpp | Files at every 1/10/100 MiB and 1/10 GiB boundary; all family filters and counts/bytes | Added count/size selector in actual per-volume histogram; not executed; verified runtime evidence: none. |
| 04 | File Format Treemap | 进行中 | storage_profile_qt.hpp; home.cpp: metadata_profile_card; dashboard_charts_qt.hpp | Actual extension mix; verify areas, hover, zero-sized files and sum | Candidate branch now integrates painted proportional tiles and tooltip hit-testing; not executed; verified runtime evidence: none. |
| 05 | Directory Footprint | 进行中 | quick_scan.hpp: root_footprint; home.cpp: folder_footprint_card; dashboard_deep_qt.hpp; library.cpp | Nested folders, disjoint authorized roots, reject junctions/overlap, navigate actual folder | Root-level totals only in pinned source; deep candidate unapplied; verified runtime evidence: none. |
| 06 | Media Age Heatmap | 进行中 | storage_profile.hpp; storage_profile_qt.hpp; home.cpp; dashboard_charts_qt.hpp | Known mtimes at interval edges; compare per-family cells; unknown timestamps | Candidate branch now integrates per-family painted heatmap in All Storage and per-volume tabs; not executed; verified runtime evidence: none. |
| 07 | Storage Redundancy | 进行中 | compute/similarity_search; library_review.cpp; overview.cpp: refresh_dashboard; home.cpp | Hash equal/unequal files; hard-link alias exclusion; changed file invalidation; rendered counts | Existing review summary is separate from actual Home scoped scan; verified runtime evidence: none. |
| 08 | Media Quality Profile | 进行中 | command_line/main.cpp: isolated quality commands; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp; quality_mos_calibration.py | Native quality reports from real degraded/reference media; evidence scope; calibrated rating only with qualified model | No Home production collection or qualified subjective model verified; verified runtime evidence: none. |
| 09 | Storage History | 进行中 | home.cpp: finish/render; quick_scan_authority.hpp: grant lifecycle; dashboard_history_qt.hpp | Two comparable complete real scans across restart; delta oracle; partial/revoke tests; chart | Candidate branch now connects encrypted complete-scan snapshots to actual Home finish path and global/per-volume history charts; no restart operation evidence; verified runtime evidence: none. |
| 10 | Scan Intelligence | 进行中 | quick_scan.hpp: budget/checkpoint/scan; quick_scan_process.hpp; directory_watcher.hpp; inventory/index; home.cpp: progress/cancel | Actual progressive worker output; coverage/throughput; restart/incremental changes; cancellation/revocation/timeout | Candidate branch publishes provisional root snapshots, validates live scope, clears on failure and displays measured rate; full incremental enumeration and resume still absent; verified runtime evidence: none. |
| 11 | Resolution Profile | 进行中 | command_line/main.cpp: image/video quality; native workers; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Actual image/video decoding of known dimensions; malformed input unknown; visible bins | Native report path exists outside Home; candidate not applied; verified runtime evidence: none. |
| 12 | Codec Distribution | 进行中 | video_decode.cpp/audio_decode.cpp; video/audio wire protocol; command_line/main.cpp; dashboard_intelligence_qt.hpp | Same extension with different actual codecs; misleading extension negative; validated decoder IDs | Codec-wire changes only in local candidate; no runtime evidence; verified runtime evidence: none. |
| 13 | Duration Distribution | 进行中 | command_line/main.cpp: duration_estimate_seconds/decoded_seconds; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Known-duration clips and audio; measured vs estimated distinctions; boundary bins | Existing CLI evidence; no verified Home integration; verified runtime evidence: none. |
| 14 | Audio Profile | 进行中 | audio_decode.cpp; audio_intelligence.hpp; audio_fingerprint.hpp; command_line/main.cpp; dashboard_intelligence_qt.hpp | Known source rate, channels, bit depth; reject output-PCM-depth substitution | Source-depth protocol candidate unapplied; no runtime evidence; verified runtime evidence: none. |
| 15 | HDR Profile | 进行中 | video_decode.cpp; image color routes; native report normalization; dashboard_intelligence_qt.hpp | Real SDR/PQ/HLG and professional image fixtures; explicit unknown; no bit-depth inference | Partial native transfer evidence; broader coverage and Home runtime absent; verified runtime evidence: none. |
| 16 | File Integrity | 进行中 | native worker/CLI; FileReader; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Valid/corrupt/truncated/unsupported samples; distinguish full decode, sampled and partial | Existing native decode evidence; full-format audit and Home runtime absent; verified runtime evidence: none. |
| 17 | Cross-volume Redundancy | 进行中 | FileReader identity; exact duplicate engine; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Equal contents on two distinct verified volumes; alias and same-volume negatives | Local aggregation candidate; no two-volume execution; verified runtime evidence: none. |
| 18 | Similarity Clusters | 进行中 | library_review.cpp; ANN/embedding and audio comparison; dashboard_index.hpp; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Real similar/negative image/video/audio pairs; content-bound edges; scale and stale invalidation | Existing separate engines; bounded candidate search not complete global retrieval; verified runtime evidence: none. |
| 19 | Metadata Coverage | 进行中 | native image/AV evidence; dashboard_header_probe.hpp; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | EXIF/ICC/tags fixtures; present/absent/unknown/not-applicable; denominator oracle | Partial candidate extraction; native coverage not complete; verified runtime evidence: none. |
| 20 | Reclaimable Storage | 进行中 | FileReader/metadata; exact grouping; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Keeper retained; physical allocation/shared extents/link-state evidence; read-only; unknown excluded | Local logical/conditional allocation candidate only; no physical recovery validation; verified runtime evidence: none. |
| 21 | Media Density | 进行中 | home.cpp: render; dashboard_analytics.hpp; dashboard_intelligence_qt.hpp | Actual logical media bytes/used capacity; zero denominator; partial scope and allocated distinction | Candidate branch adds scoped logical media / used capacity metric; no runtime evidence; verified runtime evidence: none. |
| 22 | Size Outliers | 进行中 | dashboard_analytics.hpp; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Real per-family distributions; known robust outliers and small-sample negatives; display | Local core logic only; no production execution; verified runtime evidence: none. |

## Explicit known blockers

| Gap | Missing condition | Can be completed in current environment? | Affected tasks |
|---|---|---|---|
| Professional media evidence collection | Complete original-format codec, HDR, metadata and full-integrity evidence; qualified independent subjective quality model if ratings are required; real media fixtures | Source work possible through connector; full professional decode and model qualification require Windows native runtime and actual independent data | 08, 11–16, 19 |
| Native engine integration | Apply cumulative code to inspected source, audit actual Qt/CLI/worker build and ABI, use isolated runtime and verified content-bound search; no mutation authority | Remote source changes possible; local patch application and build blocked by failed checkout and absent Windows SDK; existing CI queued | 07–08, 10–20, 22 |
| Complete incremental scanning | Persistent identity-bound index, watcher invalidation, removal pruning, checkpoint/resume and reconciliation after overflow; actual NTFS/exFAT behavior | Portable/source work possible; real Windows filesystem and event validation unavailable here | 09–10 and all dependent aggregate views |
| Windows Qt runtime acceptance | Accessible Windows/MSVC/Qt/professional codecs/ONNX/HNSW environment, actual application operation and 22 E2E tests plus original 30 and full regression | Cannot execute locally; existing CI has no completed result. A usable Windows runner or operator-provided current build logs, CTest XML, and module-specific screenshots/operation logs are needed | 01–22 |
| Cross-volume and physical allocation | Two separately verified real/test volumes, allocation and hard-link/shared-extent evidence | Cannot validate in Linux container or by assuming C: and D: differ physically | 17, 20 |

## Release evidence rules

- Run all 22 production operations against isolated authorized fixtures with actual app binary. Do not inject final aggregate values as a substitute for acquisition.
- Retain CTest inventory, JUnit XML, per-case logs and screenshots under a commit-bound evidence directory. Run all existing tests, not just a count threshold.
- Verify the original 30 algorithm and boundary cases by their actual names and results. Prior standalone aggregate tests are supplementary, not release evidence.
- Never use unknown-only data or an unqualified MOS score to pass a positive fixture. No auto-deletion or broadened Privacy permission.
- Keep candidate commits on the designated branch; no release-branch merge until all 22 meet the contract.

## Current continuation

01 has a production `--dashboard-e2e 01_volume_utilization` operation registered in CTest; it executes the real storage helper, selects real drives, verifies actual UI values and writes JSON/screenshot evidence. It has not been run. Continue with 02–22 in order. The shared runtime blocker prevents verifying even currently wired capabilities. Maintain the distinction between source preparation and verified completion. No item is marked complete.

## Candidate change record

Implemented real Home chart and histogram binding changes for 03, 04, 06 and 21; registered a production CTest entry for 01. Source anchors checked against the parent. No runtime evidence exists yet, and no status is upgraded. Remaining 21 production E2E entries are not registered. Do not treat the new test as a pass. The local cumulative patch's original base is now stale and requires reconciliation before use.

Integrated 09 and 10 candidate paths: DPAPI history on accepted final scan, grant-change removal, live root snapshot frames and validation, throughput display. These changes have not been compiled or exercised on Windows. In particular 09 and 10 remain 进行中. No verified evidence is claimed.
