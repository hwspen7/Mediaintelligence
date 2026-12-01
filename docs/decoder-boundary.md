# Decoder process boundary

The native BMP worker is launched suspended with an explicit inherited-handle list and minimal Unicode environment, then assigned to a job limiting process count, memory and lifetime. A standalone statically linked MSVC runtime reduces loader dependencies. Before mapping media, the worker enables and checks dynamic-code prohibition, extension point disabling and image loading restrictions, and limits subsequent DLL lookup to System32. A failure exits without decoding.

Earlier creation-time mitigation attributes repeatedly timed out on Windows CI even after static runtime linking. This revision moves supported mitigations into worker initialization; the loader and CRT startup are not covered by these runtime policies. The single-process Job Object remains the child-process bound. There is no fallback to in-process decoding or parsing without the checked runtime policies. Full creation-time mitigation compatibility, restricted identity, filesystem/network isolation and adversarial tests remain unresolved. The executable and installation directory must be independently trusted.

Both directions now use bounded CRC32C frames. A fresh 128-bit system-generated request nonce is echoed by the worker and checked by the parent before accepting dimensions or pixels. This binds a response to the current IPC exchange and detects accidental corruption; it does not authenticate a malicious worker holding the inherited handles. The executable digest and handle isolation are still the trust boundary.

The controller now launches the decoder with a restricted primary token (DISABLE_MAX_PRIVILEGE and LUA_TOKEN) and low mandatory integrity using CreateProcessAsUserW. The worker checks low integrity and restricted identity before reading its input. Failure to construct or launch the token rejects the decode; no ordinary-user fallback is allowed. Low integrity blocks ordinary write-up, but does not itself prevent reading user-accessible files or network access. AppContainer or a comparably isolated identity remains a release gate. Compatibility must be confirmed on Windows CI and real target installations.

A test-only abnormal worker exercises nonzero exits, an empty response, timeout, cancellation, abrupt termination, mismatched nonce, corrupt CRC, and attempted write-up to a synthetic parent-owned workspace sentinel. The normal decoder is exercised again after these failures. The worker validates actual privilege removal rather than assuming IsTokenRestricted reports privilege restrictions. Test workers are not built in release-only configurations.

The initial restricted-token CI exposed ERROR_ACCESS_DENIED while setting the mandatory integrity label. The original token is now opened with TOKEN_ADJUST_DEFAULT in addition to query, duplicate and assign-primary rights, because the restricted token inherits its access rights from the source token handle. The strict launch policy remains unchanged. This correction requires a fresh Windows execution result.

The token adjustment-right fix resolved the access-denied initialization step, but Windows CI then timed out launching the worker. Two explicit inherited event handles (modify-state only) now distinguish entry into main from completed identity/policy/IPC initialization. The parent verifies acknowledgement before accepting an output and reports the stage on timeout. This is diagnostic telemetry from a digest-pinned worker, not an authentication mechanism or proof of isolation. The abnormal worker's timeout must occur after acknowledgement; unrelated launch failures cannot satisfy that fixture. No unprotected fallback is introduced.

Startup diagnostic CI localized the timeout to before worker main. The MSVC worker and abnormal-worker fixture now use the Windows subsystem with the standard static CRT main startup entry, and the launcher requests a detached process rather than CREATE_NO_WINDOW. These workers require no console handles. Unexpected initial suspend counts fail closed. This is a targeted console/loader compatibility change, not a confirmed root cause until Windows execution succeeds. Token restrictions, job limits, handle allowlist and runtime policy checks remain mandatory.

## Explicit AppContainer isolation

The IPC controller now exposes an opt-in no-capability AppContainer policy.
A fresh random profile is created for each invocation, a digest-verified
worker copy is staged in that profile, and the parent checks the actual
AppContainer SID and empty capability list before resuming the child.
The worker independently checks its token before interpreting media. All
previous handle allowlists, timeouts, memory limits, CRC and nonce checks
remain in force. An isolation setup error fails the request, never falls
back to a restricted token. The existing restricted-token default is
retained until the stricter mode is qualified on supported installations.
A profile is removed after execution; crash-time profile cleanup and
independent read/network denial qualification are release gates.

## Adversarial qualification and exceptional termination

The explicit CMake option `MEDIA_QUALIFY_APPCONTAINER` adds an opt-in Windows test with positive parent controls for reading an existing private sentinel and connecting to a live loopback listener. A test-only AppContainer worker must receive explicit access denial for both operations; missing files or unavailable endpoints cannot satisfy the oracle. The test repeats a correct decode following an intentional worker crash. Exceptional parent exits after job assignment now attempt termination and a bounded wait before releasing staged artifacts. This is not a proof of cleanup after a parent process crash or denial of every external network endpoint. The stricter policy remains opt-in until native execution evidence is available.
