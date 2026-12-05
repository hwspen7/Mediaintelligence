# Dashboard integration and qualification tasks

Candidate branch: `integration/engine-qt`. Inspected application baseline: [`469cca0`](https://github.com/hwspen7/MediaIntelligence/commit/469cca0af85c77a2b2b678bdfe35ac742299d63d). Do not merge into the release branch until all gates pass.

## Completion contract

Only mark **已集成并验证** when the same candidate commit satisfies all four: (1) real application entry point, signal/slot, configuration and build integration; (2) actual Windows production executable builds and starts; (3) actual operation and module-specific runtime evidence; (4) all related tests, including the original 30 algorithm/boundary tests and the full existing regression inventory, pass. Current status values (per owner revision): 未开始 / 进行中 / 已集成，待本地验收 / 已集成并验证. Only the owner-provided local run evidence can authorize the final verified status. The new pending-local-acceptance status requires complete production source integration, not a partial component. Independent modules, core-only tests, UI placeholders, and unexecuted patches do not qualify.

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
| 02 | Media Composition | 进行中 | quick_scan.hpp: Totals/scan; home.cpp: finish/render; storage_profile_qt.hpp | Authorized fixture tree; count/byte oracle for each family; per-volume reconciliation; revoke | Real authorized fixture scan and composition oracle registered in the actual desktop CTest; not executed; verified runtime evidence: none. |
| 03 | File Size Distribution | 进行中 | quick_scan.hpp: SizeDistribution; home.cpp: size filters; storage_charts.hpp | Files at every 1/10/100 MiB and 1/10 GiB boundary; all family filters and counts/bytes | Added count/size selector and real sparse-file scan / rendered family filter oracle; not executed; verified runtime evidence: none. |
| 04 | File Format Treemap | 进行中 | storage_profile_qt.hpp; home.cpp: metadata_profile_card; dashboard_charts_qt.hpp | Actual extension mix; verify areas, hover, zero-sized files and sum | Candidate branch integrates proportional tiles, tooltip hit-testing and actual file-scan painted area oracle; not executed; verified runtime evidence: none. |
| 05 | Directory Footprint | 进行中 | quick_scan.hpp: root_footprint; home.cpp: folder_footprint_card; dashboard_deep_qt.hpp; library.cpp | Nested folders, disjoint authorized roots, reject junctions/overlap, navigate actual folder | Bounded multi-level directory totals now originate in the normal classified metadata traversal; actual folder selection and Library navigation connected; positive nested fixture E2E registered; observed content-analysis directory hierarchy also connected to paged Home Intelligence navigation; verified runtime evidence: none. |
| 06 | Media Age Heatmap | 进行中 | storage_profile.hpp; storage_profile_qt.hpp; home.cpp; dashboard_charts_qt.hpp | Known mtimes at interval edges; compare per-family cells; unknown timestamps | Candidate branch integrates per-family heatmap and actual file modification time oracle; not executed; verified runtime evidence: none. |
| 07 | Storage Redundancy | 进行中 | compute/similarity_search; library_review.cpp; overview.cpp: refresh_dashboard; home.cpp | Hash equal/unequal files; hard-link alias exclusion; changed file invalidation; rendered counts | Home Intelligence now groups locked, byte-verified exact contents with distinct object identities; local runtime operation pending; verified runtime evidence: none. |
| 08 | Media Quality Profile | 进行中 | command_line/main.cpp: isolated quality commands; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp; quality_mos_calibration.py | Native quality reports from real degraded/reference media; evidence scope; calibrated rating only with qualified model | Home Intelligence invokes real native isolated quality reports and aggregates measured objective diagnostics; digest-pinned qualified model inference now connected for visual and general audio domains; actual independent calibrated model artifact not supplied; verified runtime evidence: none. |
| 09 | Storage History | 进行中 | home.cpp: finish/render; quick_scan_authority.hpp: grant lifecycle; dashboard_history_qt.hpp | Two comparable complete real scans across restart; delta oracle; partial/revoke tests; chart | Candidate branch now connects encrypted complete-scan snapshots to actual Home finish path and global/per-volume history charts; no restart operation evidence; verified runtime evidence: none. |
| 10 | Scan Intelligence | 进行中 | quick_scan.hpp: budget/checkpoint/scan; quick_scan_process.hpp; directory_watcher.hpp; inventory/index; home.cpp: progress/cancel | Actual progressive worker output; coverage/throughput; restart/incremental changes; cancellation/revocation/timeout | Candidate branch publishes provisional root snapshots, validates live scope, clears on failure and displays measured rate; NTFS identity/change-time-bound digest reuse and index revisions connected; durable per-file pending checkpoints and atomic per-root inventory publication now connected; NTFS USN journal-driven per-directory listing reuse now connected with full-enumeration fallback for unsupported/expired/unavailable journals; verified runtime evidence: none. |
| 11 | Resolution Profile | 进行中 | command_line/main.cpp: image/video quality; native workers; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Actual image/video decoding of known dimensions; malformed input unknown; visible bins | Home Intelligence now schedules native image/video reports and aggregates returned dimensions; runtime validation pending; verified runtime evidence: none. |
| 12 | Codec Distribution | 进行中 | video_decode.cpp/audio_decode.cpp; video/audio wire protocol; command_line/main.cpp; dashboard_intelligence_qt.hpp | Same extension with different actual codecs; misleading extension negative; validated decoder IDs | Home Intelligence now consumes native source codec metadata from actual isolated worker reports; runtime validation pending; verified runtime evidence: none. |
| 13 | Duration Distribution | 进行中 | command_line/main.cpp: duration_estimate_seconds/decoded_seconds; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Known-duration clips and audio; measured vs estimated distinctions; boundary bins | Home Intelligence distinguishes primary decoded audio duration from video duration estimates; runtime validation pending; verified runtime evidence: none. |
| 14 | Audio Profile | 进行中 | audio_decode.cpp; audio_intelligence.hpp; audio_fingerprint.hpp; command_line/main.cpp; dashboard_intelligence_qt.hpp | Known source rate, channels, bit depth; reject output-PCM-depth substitution | Home Intelligence now consumes source depth, sample rate and channels from native worker reports; runtime validation pending; verified runtime evidence: none. |
| 15 | HDR Profile | 进行中 | video_decode.cpp; image color routes; native report normalization; dashboard_intelligence_qt.hpp | Real SDR/PQ/HLG and professional image fixtures; explicit unknown; no bit-depth inference | Native source transfer and HDR side data now consumed by Home; image native sequence color plus bounded container transfer declarations now included; unresolved primary-item and unsupported formats explicitly unknown; verified runtime evidence: none. |
| 16 | File Integrity | 进行中 | native worker/CLI; FileReader; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Valid/corrupt/truncated/unsupported samples; distinguish full decode, sampled and partial | Home distinguishes full visible-frame, primary audio, full image, native-only, sampled and unavailable decoder evidence; professional AV packet walk and per-track isolated decode now connected; non-AV ancillary streams explicitly packet-only, unsupported formats unavailable; verified runtime evidence: none. |
| 17 | Cross-volume Redundancy | 进行中 | FileReader identity; exact duplicate engine; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Equal contents on two distinct verified volumes; alias and same-volume negatives | Home native exact groups now aggregate distinct observed volume identities and per-drive counts; two-volume local operation pending; verified runtime evidence: none. |
| 18 | Similarity Clusters | 进行中 | library_review.cpp; ANN/embedding and audio comparison; dashboard_index.hpp; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Real similar/negative image/video/audio pairs; content-bound edges; scale and stale invalidation | Home now enumerates all distinct same-family content pairs instead of size-neighbor window; native comparison and digest-bound cache connected; native signature summaries now feed safe indexed RGB-mean and coverage-count necessary-condition filters; dense candidate sets may remain quadratic, unavailable pairs explicitly partial; verified runtime evidence: none. |
| 19 | Metadata Coverage | 进行中 | native image/AV evidence; dashboard_header_probe.hpp; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | EXIF/ICC/tags fixtures; present/absent/unknown/not-applicable; denominator oracle | Home now aggregates native demuxer tag states and image ICC/EXIF projection evidence; bounded original JPEG/PNG/WebP/TIFF/ISO image container metadata reader connected under locked source; format-specific metadata outside supported structural paths remains unknown; verified runtime evidence: none. |
| 20 | Reclaimable Storage | 进行中 | FileReader/metadata; exact grouping; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Keeper retained; physical allocation/shared extents/link-state evidence; read-only; unknown excluded | Home now obtains current Windows allocation size for verified distinct exact content candidates; sparse/compressed/encrypted/shared-extent-capable/linked/unknown objects excluded; retrieval pointer extents and non-overlap validation now required for NTFS allocation candidates; no guarantee of device-level reclaim; verified runtime evidence: none. |
| 21 | Media Density | 进行中 | home.cpp: render; dashboard_analytics.hpp; dashboard_intelligence_qt.hpp | Actual logical media bytes/used capacity; zero denominator; partial scope and allocated distinction | Candidate branch adds scoped logical density and actual scan/volume denominator oracle; not executed; verified runtime evidence: none. |
| 22 | Size Outliers | 进行中 | dashboard_analytics.hpp; dashboard_deep_qt.hpp; dashboard_intelligence_qt.hpp | Real per-family distributions; known robust outliers and small-sample negatives; display | Production content traversal computes per-family log-size outer Tukey fences and displays outlier counts/bytes in Home Intelligence; local execution pending; verified runtime evidence: none. |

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

01 has a production `--dashboard-e2e 01_volume_utilization` operation registered in CTest; it executes the real storage helper, selects real drives, verifies actual UI values and writes JSON/screenshot evidence. It has not been run. 02, 03, 04, 06 and 21 now also have registered actual restricted metadata-scan operations; continue the remaining entries in order, without upgrading status before runtime evidence. Local Windows acceptance is delegated to the owner; it is not a reason to stop source development. Maintain the distinction between source preparation and verified completion. No item is marked complete.

## Candidate change record

Implemented real Home chart and histogram binding changes for 03, 04, 06 and 21; registered a production CTest entry for 01. Source anchors checked against the parent. No runtime evidence exists yet, and no status is upgraded. At this checkpoint the remaining 21 production E2E entries were not registered. Do not treat the new test as a pass. The local cumulative patch's original base is now stale and requires reconciliation before use.

Integrated 09 and 10 candidate paths: DPAPI history on accepted final scan, grant-change removal, live root snapshot frames and validation, throughput display. These changes have not been compiled or exercised on Windows. In particular 09 and 10 remain 进行中. No verified evidence is claimed.

Registered 6 of 22 production E2E entries (01, 02, 03, 04, 06, 21). New metadata cases use an isolated qualification settings namespace, actual normal consent, restricted worker, generated sparse fixture files, independent count/byte/time expectations and actual painted UI. Native CI retains runtime JSON, screenshots and CTest JUnit XML. Fixed standalone Qt test target's missing classifier dependency and required Win32 link libraries. No E2E has run yet; no status has changed. The remaining 16 cases have no registered production E2E entry. Portable standalone package was rebuilt locally with GNU C++ 14.2 and CMake 3.31.6: 3/3 umbrella suites and 15 gate methods passed, supplemental only; these are not current branch runtime evidence or proof of all original 30 named tests.

## Runtime blocker checkpoint

Source revision: [9ea8cb0](https://github.com/hwspen7/MediaIntelligence/commit/9ea8cb05729b6ecf75edb81f5095fd467d8d502f). The current source changes are on the existing candidate branch, not merged into the release branch.

- [Native build and tests](https://github.com/hwspen7/MediaIntelligence/actions/runs/47464186248): queued, conclusion null.
- [Qt desktop workspace](https://github.com/hwspen7/MediaIntelligence/actions/runs/47464186279): queued, conclusion null.
- Verified production E2E evidence: **0/22**. Registered production E2E entry points: 6/22 (01, 02, 03, 04, 06, 21); none executed. Sixteen remain unregistered. 09 and 10 have candidate runtime-path changes but no actual restart/scan/cancellation evidence. Full incremental filesystem enumeration is still missing.
- Original 30 algorithm/boundary test inventory: exact list or original report has not been located in accessible repository/history. The local supplementary package has 22 named core cases plus two multi-assertion test suites and 15 gate-method tests; this is not proof of the requested original 30. Preserve every existing project regression and obtain the original named test inventory/report for exact reconciliation.
- All tasks remain 进行中. No source-level change or standalone test result is counted as an integrated and verified capability.

To clear the shared runtime blocker: provide access to an actual Windows checkout/build environment (MSVC, Qt MSVC SDK, professional native workers/codecs, ONNX/HNSW), or allow completion of the currently queued Windows CI and provide access to its operation artifacts. For cross-volume/recovery cases use distinct verified volumes and actual allocation evidence; for calibration use qualified independent media evidence. Do not merge or certify any feature without its own fresh execution evidence. The complete local cumulative candidate package is still not fully reconciled/applied to this updated source branch; remaining professional collection, global similarity search, deep directory analysis, full incremental enumeration and physical allocation evidence require additional source work as well as runtime validation.

## Continuation: local acceptance ownership

Windows execution is now assigned to the user, not a source-development blocker. Status `已集成，待本地验收` may be used only after the source path is complete; do not mark verified without the user's result. The current 05 implementation retains at most 20 hierarchy nodes per root and accounts for all classified bytes at the nearest retained ancestor; it is explicitly capped and not the complete directory-index requirement. Registered E2E count is now 7/22. Current branch tree contains 592 blobs before this change. Git clone still fails DNS; authenticated ZIP endpoint is rejected by the connector (HTTP 400), and 20-file parallel read attempt exceeds the tool-call limit. Individual file reads/writes work; a complete checkout ZIP is needed to conduct a reproducible whole-repository content audit, reconcile the existing local patch against the latest branch, and perform local cross-file analysis. No Windows execution is required to supply that ZIP. No status upgraded.

## Test inventory reconciliation

`validation/release_readiness/dashboard-test-inventory.json` records 68 unique explicit/loop CMake test names and 7 dashboard cases from b1538229bb8d7095eafc96b5fa2e75ed3c458670. Conditions may change the configured set; the original 30-case subset is not identifiable without the original test report. Compare with `ctest --show-only=json-v1` on the user's actual build. Directory hierarchy validation additionally rejects unsafe components and case-fold collisions and folds capped branches into their retained ancestor. Source-only; no new verified status.

## Full source audit intake (current owner instruction)

- Candidate revision 9f2d615e67af708f4fe2922b5c4672ddfa9309c7 has 594 tracked blobs (complete recursive tree, truncated=false). See `docs/verification/dashboard-repository-inventory.json` for every path, size, and blob SHA. This is a file-by-file **inventory**, not a full content audit. The requested line-by-line audit has not been completed.
- Full source checkout intake failed: `git ls-remote` DNS failure; authenticated GitHub `/zipball/<revision>` rejected as an unsupported endpoint; 20-file parallel content retrieval failed with `Code Mode exceeded the maximum number of tool calls`. Individual source reads/writes remain available. Request a tracked-files ZIP of the current candidate branch so the audit and cumulative patch reconciliation can be performed locally without manual file transfer. A repository ZIP is not a Windows dependency.
- 05 production directory-tree scan and Library navigation changes are committed, but bounded tree and incomplete exhaustive index keep it 进行中. Seven E2E entry points exist. Other native evidence, incremental scan and integration tasks still require development. Do not call the candidate a complete build-ready delivery.
- Corrected static test inventory: 67 non-dashboard declared names, 7 dashboard test declarations. The exact original 30-case admission list is still unconfirmed. Configured CTest inventory is distinct.

## Native evidence continuation (audio)

Integrated stable source-codec IDs, source bit depth and demuxer tag presence into the versioned audio worker protocol, native WAVE/FLAC/professional AV/Media Foundation decoder paths and CLI output. Unknowns remain explicit; decoded PCM depth is not used as source depth. All worker and CLI binaries must be rebuilt together. Source-only changes; no Windows test result claimed, no status upgrade. Professional video transfer evidence and desktop aggregation follow. Files modified: interfaces/storage_engine/media_codec.hpp, interfaces/professional_media/av_decode.hpp, interfaces/audio_processing/audio_fingerprint.hpp, interfaces/audio_processing/audio_intelligence.hpp, applications/media_workers/audio_decode.cpp, applications/command_line/main.cpp, TASKS.md.

## Native evidence continuation (video)

Updated versioned video observation wire protocol, worker parser, professional AV and Media Foundation decoder paths, and CLI JSON to expose original codec, tags, transfer characteristics and declared source bit depth, independently of decoded RGB/P010 depth. Professional decoded frame side-data flags retain actual mastering, content light, HDR10+ and Dolby Vision evidence; they are not universal HDR format certification. These flags are unknown when not observed, notably the Media Foundation path. The aggregate retains a mask of observed transfers, not an assumed SDR classification. Source-only, no build/runtime evidence; no status upgrade. Files: interfaces/video_processing/video_intelligence.hpp, compute/video_processing/video_intelligence.cpp, applications/media_workers/video_decode.cpp, applications/command_line/main.cpp, TASKS.md.

## Production native evidence bridge

Integrated an explicit content-analysis entry in Home, with a background scheduler, retained authorization, read-only source locking, native digest-bound isolated decoder commands, per-drive/aggregate reporting, exact byte comparison, conservative allocation evidence and all distinct same-family pair comparisons. The DPAPI-protected SQLite cache uses source digest plus decoder/CLI identity, and records complete inventory revisions; it does not yet eliminate full directory enumeration. The UI presents actual evidence and unknown states, not placeholders for positive observations. Remaining limits: calibrated subjective quality, comprehensive image metadata/transfer and ancillary stream audit, efficient exhaustive large-library retrieval, full filesystem incremental enumeration and guaranteed physical recovery are not claimed. No status upgraded to verified; no Windows test executed. Changed: applications/desktop/services/dashboard_evidence_qt.hpp, applications/desktop/views/home.hpp, applications/desktop/views/home.cpp, TASKS.md.

## Directory and size outlier source integration

Added actual observed folder hierarchy, paginated navigation, robust per-family size outliers and NTFS change-time/file-ID-bound digest reuse. Non-NTFS falls back to content hashing. Full directory reconciliation remains required. No local compilation or execution performed. Changed: dashboard_evidence_qt.hpp, home.cpp, TASKS.md.

## Image container evidence

Added bounded read-only original container evidence under the same locked file as content analysis; PNG, JPEG, WebP, TIFF/BigTIFF, ISO BMFF/JXL boxes and recognized signature routes. Exposes positive metadata tags, native sequence color domains, observed HDR transfer and structural extent errors. Does not claim universal tag absence, entropy integrity or primary-item HDR from unassociated boxes. Native image format routes without full structural parser remain partial. No local execution. Files: dashboard_image_evidence.hpp, dashboard_evidence_qt.hpp, TASKS.md.

## Calibrated quality inference

Native audio CLI exports the exact 24-feature calibration schema from authenticated decoded observations. Desktop evaluates existing qualified ridge/tanh + isotonic calibration models for original visual domains and general audio, validates model identity, heldout thresholds and independent groups, and abstains outside training support. Model configuration: MEDIA_DASHBOARD_VISUAL_MOS_MODEL / MEDIA_DASHBOARD_VISUAL_MOS_SHA256 and MEDIA_DASHBOARD_AUDIO_MOS_MODEL / MEDIA_DASHBOARD_AUDIO_MOS_SHA256. No qualified artifact manufactured. Actual independent calibrated models are still required for numeric ratings. No local tests executed. Files: audio_mos_features.hpp, main.cpp, dashboard_mos_qt.hpp, dashboard_evidence_qt.hpp, TASKS.md.

## Professional AV integrity audit

Added an isolated native worker request for complete demuxer packet traversal and separate EOF decode of every allowlisted audio/video stream. Bounded stream/packet/frame budgets and wire validation; no new file/network authority to the worker. Home reads digest-bound results and exposes packet-only ancillary streams separately from successful and failed decode. Unsupported SDK/container/codec and exhausted budgets remain unavailable; no claim of full semantic integrity of subtitle/data/attachment streams. No runtime validation. Files: interfaces/professional_media/av_audit.hpp, interfaces/professional_media/av_decode.hpp, applications/media_workers/av_audit_decode.hpp, applications/media_workers/bmp_main.cpp, compute/image_processing/bmp_worker_ipc.cpp, applications/command_line/main.cpp, applications/desktop/services/dashboard_evidence_qt.hpp, TASKS.md.

## Durable checkpoints and allocation evidence

Persisted per-file pending rows survive cancel/restart; reuse is gated by the current stable identity, and complete per-root reconciliation publishes/prunes atomically. Scope-bound SQLite writes are serialized with a lock; no partial inventory is presented as committed. NTFS allocation candidates additionally require current FSCTL_GET_RETRIEVAL_POINTERS extents to reconcile to allocated bytes, with overlap checks; unsupported and shared-capable filesystems abstain. Complete directory-journal skipping remains open. No Windows testing. Changed: dashboard_evidence_qt.hpp, TASKS.md.

## Indexed similarity candidates

Added authenticated native signature summaries and exact necessary-condition retrieval: 3D RGB-channel-mean cells for full/crop image comparisons, and outward-rounded sample-count range indexing for audio/video 90% coverage requirements. Unknown signatures fall back to the original pair comparator; all surviving candidates are evaluated using the existing isolated native comparison and digest-bound cache. Counters separately report provably excluded pairs. Dense candidate sets can still be quadratic; this is not an unqualified million-media performance claim. No Windows test executed. Changed: main.cpp, dashboard_evidence_qt.hpp, TASKS.md.

## Incremental enumeration

Added original Windows NTFS USN journal reader, scope-bound committed directory listings and per-directory dirty-ID invalidation. Unchanged directories reuse their authenticated direct-child catalog, while dirty/new directories enumerate; current file handles and identity still checked. Journal wrap, replacement, missing privilege, unsupported records or filesystem use full reconciliation. End-of-scope changes prevent publication when they intersect observed IDs. Pending lists and fingerprints are distinct from the atomic committed per-root revision. No local execution; NTFS permissions and fallback require validation. Files: dashboard_journal_qt.hpp, dashboard_evidence_qt.hpp, TASKS.md.

## Source audit hardening

Recheck authorization/root identity and NTFS changes after native pair comparison before publishing committed inventory, not merely after enumeration. Split mixed auto-deduction declaration, add explicit journal headers and unavailable denominators. Added EXR header attributes and PSD/PSB resource metadata. Source coverage remains bounded by native codec and parser support. No local build/runtime claim. Files: dashboard_journal_qt.hpp, dashboard_evidence_qt.hpp, dashboard_image_evidence.hpp, TASKS.md.

## Final snapshot guard and local build handoff

The non-USN enumeration path now arms a subtree change notification before traversing and checks it after comparisons; signaled or unavailable notifications prevent a complete inventory publication. Native audit requests reuse the already validated worker command. Explicit Qt and standard-library dependencies were added. No Windows execution performed. All 22 features now have production data paths, but scope limitations in the preceding sections remain and this is not an all-22 verification or release claim.

## Windows build feedback — 2026-12-04

Owner reported MSVC C4456 at dashboard_evidence_qt.hpp:717, promoted to C2220 by /WX, while building 0d050fea. Renamed the inner allocation verification flag to `allocation_verified` to eliminate shadowing of the outer verified duplicate buckets. No algorithm or compiler warning policy changed. Rebuild pending; no acceptance status upgraded.

## Windows build feedback — Qt member shadowing

Owner reported a diagnostic referencing QWidget::data while compiling 58f3cb5. Source inspection found FormatTreemap's local `data` shadowing inherited QWidget::data. Renamed it to `format_profile`; compiler warning policy unchanged. Build wrapper requests English toolchain diagnostics via VSLANG=1033. Exact diagnostic was not included in the submitted excerpt; rebuild is needed to confirm this fix and reveal any further errors. No acceptance status upgraded.

## Compact Home visualization redesign

Removed nested QTabWidget and separate Intelligence toggle from the Home runtime. Five page-level sections provide exactly 18 panel identities: Overview (1,2,6,9), Storage (3,4,5,7,8), Media (10–13), Quality (14–16), Redundancy (17–18). Original metadata scanner and deep scoped evidence are consumed by independent cards. Added chart-level pagination without tab or scroll containers, scope/unknown labels, and full observed directory navigation when available. Existing UI fixture checks were updated to exercise all 18 panel IDs and navigate to the corresponding page without removing count/byte or chart assertions. Windows build/render and runtime tests pending. No release merge or acceptance status upgrade.

## Compact Home build correction

Source review following the reported failed Windows build of b5628ae identified that `category_names` remained in the composition legend after its declaration was inadvertently removed during the render refactor. Restored the declaration. The actual compiler diagnostic was not included in the owner excerpt; additional errors, if any, require the full build log. No warning policy changed.

## Automatic scan lifecycle

Home no longer exposes manual Refresh or Analyze media controls. New Privacy saves enable automatic metadata scans; a separate persisted content-analysis consent controls automatic native content reads. Legacy metadata-only grants do not silently acquire content authority. Metadata completion (including partial/failure) queues independently validated full-approved-scope content analysis. Stop pauses the session; a completed cycle schedules a 15-minute idle reconciliation, and device identity changes queue a new cycle. Content worker rechecks persisted consent. Existing qualification metadata fixture retains its explicit test-only mode. No Windows execution performed.

## Fixed charts without internal pagination

Single-dimension charts show the five largest categories plus an explicit Other aggregate when necessary. Multi-dimension evidence panels now use a single painted composition matrix with independently normalized observation counts, rather than nested mini charts and page buttons. Full category descriptions remain in accessibility metadata and bounded tooltips. Top-level section navigation and directory navigation are retained. Automatic analysis now collapses nested roots only after identity validation. Local compilation and visual verification pending.

## Single-page Home console

Replaced secondary page switching with eight simultaneous compact panels, original wine accent #771719, vertical file-size histogram, a single media ring, format treemap, heatmap plus history, directory rank, evidence health board and recovery metrics. Professional distributions remain in scoped panel summaries and detailed tooltips; unavailable evidence is not fabricated. Automatic scan lifecycle unchanged. Existing numerical fixture assertions retained; layout assertions now require eight panels and no secondary navigation. Windows build/visual acceptance pending.

## Windows build correction — history chart font

The owner reported MSVC C3530, C2513, C2059, C2144, C2660 and C4091 at dashboard_history_qt.hpp line 136 on e545b75. The local identifier `small` conflicts with the Windows SDK macro expanding to `char`. Renamed it to `chart_font` throughout the statement. Checked the changed Home renderer and dashboard panel header for the same identifier; no other occurrences. No design, functionality or warning-policy change. Windows rebuild pending.

## Asymmetric Home mosaic

Replaced equal-width card pairs with a twelve-column mosaic: volume 3 columns, composition 4, a five-column format treemap spanning two rows, seven-column size histogram and time panel, five-column directory rank, eight-column quality board and four-column recovery metrics. Enlarged the histogram plot and fitted ring text to its interior; compact heatmap count labels retain exact values in tooltips. Health cells show concise evidence categories instead of truncated raw labels, with full distributions retained. Recovery distinguishes not-yet-complete zero evidence from established observations. Added explicit layout-span checks in the existing Home self-test. Original wine palette and automatic authorization lifecycle retained. Windows compilation and visual acceptance pending.

## Go execution scheduler

Added a standard-library-only Go 1.22 planner with bounded opaque job protocol, FIFO waves, CPU slots, per-volume and weighted AV limits. Home prepares up to 12 locked files, authenticates existing cache evidence, deduplicates identical pending native requests, and executes validated waves using existing C++ AppContainer CLI commands in parallel. No media paths cross the Go protocol. C++ retains file locks, consent polling, timeout/output limits, SQLite ownership and final digest validation. Missing/invalid planner explicitly falls back to serial execution. Go CTest checks resource caps, exact job coverage and rejected envelopes. C++ scan traversal, hashing, per-task CLI launch and pair comparison remain unchanged in this iteration; no measured acceleration or Windows acceptance claim. Go toolchain optional at configure, required for the accelerated path.

## Scheduler admission and telemetry

Native execution now refills freed slots without a wave barrier, applies conservative memory admission, shortens AV batches, exposes launched/coalesced jobs, peak admitted slots and batch wall time in Scan intelligence, and retains same-generation previous metadata snapshot while refresh starts. Unregistered suffixes are filtered before isolated classifier IPC; registered candidates still use the original isolated classifier. The candidate build script requires the Go toolchain and deployed executable. Verified the three Go source blobs against the locally tested files: go.mod 21643f8, main.go 40e74c2, main_test.go f98599c. Go 1.23.2 Linux tests passed TestSchedule and TestInvalidRequests; Windows amd64 CGO-disabled cross-build succeeded. Qt integration and throughput remain unverified on Windows. No claim of full multi-volume traversal or persistent decoder process reuse.

## Windows build correction — Qt keyword macro

The owner supplied the complete filtered MSVC log for 296bcab. All reported errors originate in dashboard_scheduler_qt.hpp, beginning with C2440 at line 54 and cascading syntax/type errors at lines 68–117. The C++ identifier `slots` conflicts with Qt's keyword macro. Renamed every C++ use to `concurrency_limit`, preserving the JSON protocol key `"slots"` and all scheduler limits. Verified no bare `slots` tokens remain outside the protocol string. No warning suppression or disabled acceleration. Windows rebuild pending.

## Separate eight-panel storage dashboards

Home now displays distinct global and single-volume metadata layouts. Global: utilization, composition, format landscape, size distribution, volume ranking, approved-folder coverage, age heatmap, scan intelligence. Single volume: utilization ring, composition, format landscape, size distribution, directory footprint, age heatmap, space hotspots, scan intelligence. Removed Quality/Redundancy rendering and the bottom status strip. Full native content analysis is no longer automatically dispatched by Home, because these panels need only metadata. Existing native engine, Go scheduler, protected consent and Library workflows remain in source. Scan coverage is complete authorized roots, not invented disk percentages. Rankings use bounded observed metadata, not whole disk claims. Windows compilation and visual tests pending.

Volume ranking now shows share of observed bytes; approved folders show complete/partial/pending states, and selecting a volume from the ranking synchronizes sidebar selection. Self-test checks both sets of eight panel identities and absence of the obsolete panels. The visible top three ranking rows are bounded for the fixed-height layout; additional observations remain in tooltips. No change to the metadata scanner's safety budgets.

## System settings redesign

Consolidated nine sections into six: Privacy & access, Storage locations, Model inference, Runtime & resources, Transaction history, Diagnostics. Removed duplicate generic Settings heading and vertically stretched surfaces. All functional path controls, independent anchor fields, native workspace/quarantine initialization command targets, model verification, resource editor, format inspection and diagnostic copy remain connected. No synthetic encryption switches, quotas or automatic quarantine. Privacy remains inline and compact. Updated navigation and self-test for six sections, consolidated controls and absence of stretched legacy surfaces. Windows build and visual qualification pending.

## Home visual hierarchy and analysis-only redesign

Both Home scopes now have eight fixed-viewport panels. Removed workspace shortcuts, duplicate actions, and the filesystem count panel; global view uses cross-drive media composition, format treemap and age heatmap, while individual volume uses capacity ring, format lollipop, stacked age columns and subfolder hotspots. Root and child totals are shown separately. Media colors remain consistent, zero-byte families receive no fabricated share, file size bars display both file-count and byte shares, and all age categories remain included. Scan coverage replaces standalone scan and action cards. Existing scan permissions and metadata budgets unchanged. Updated Home layout self-test; Windows build and visual acceptance remain pending.

## Unified twelve-chart Home

Home hides the sidebar and displays one 24-column mosaic with 12 charts and vertical spans. Added calendar hover, depth, density, allocation comparison, attributes, exceptions and restored authenticated history. Inventory is populated by the existing secure metadata pass, not content decoding. Allocation totals are paired entry-level filesystem reports, not unique physical allocation. Partial data remains partial. Updated Home layout and real-fixture assertions. Windows build and visual acceptance pending.

The metadata qualification fixture now independently opens only its own generated files for attribute/AllocationSize oracles, compares all new inventory statistics, and verifies the one-page chart values. No live Windows execution available in this environment. History remains complete-snapshot-only and cannot fabricate an existing trend.
