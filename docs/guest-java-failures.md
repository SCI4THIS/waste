# Java failures and embedding containment

The selected OpenJDK Zero runtime and its JNI libraries execute as wasm32 guest
code in the shared C engine. Guest pointers, threads, signals and descriptors
belong to the engine-owned process/session. A guest trap or `abort` must reach
the session result without invoking the host's signal or termination APIs.
Suspension and termination propagate through ordinary C returns and retained
engine state; this path does not use Asyncify.

## Result contract

| Result | Meaning and caller interpretation |
| --- | --- |
| `exited` | Inspect `exitCode`. Zero is successful completion; a nonzero status can be a requested exit, uncaught Java exception or VM initialization failure. |
| `trapped` | A Wasm or checked guest-memory failure. `signal` carries an associated guest signal when the engine annotated the fault. Generic Wasm traps have no fabricated signal. |
| `signaled` | Guest process signal termination. `signal` is a guest POSIX number, not a host signal delivered to the embedding process. |
| `limit` | An embedding resource policy stopped the session. Resource reports and the diagnostic identify the observed exhaustion. |
| `timed_out` / `cancelled` | Host session controls ended guest execution. These remain distinct from pthread cancellation and Java thread interruption. |
| `failed` or an API error | A handled infrastructure/setup failure. Creation/preparation errors can be returned directly or reject the JavaScript call; failure after starting can become a terminal session result. |

The native C API's successful `waste_session_step` return means that the API
operation completed; inspect `waste_session_result.state` to determine the
guest outcome. The JavaScript command API resolves terminal guest outcomes as
structured results. Its `exitCode` is valid only for `exited`; a missing signal
is `null`. Diagnostics and captured output remain available until destruction.
Use the outcome/code/signal fields for classification rather than parsing
human-readable diagnostic strings as a general protocol.

The session boundary preserves annotated signals for traps. Access to a whole
file-mapping page beyond EOF reports `trapped`, guest SIGBUS (7), and the
mapping diagnostic. C-stack guard/bounds faults report guest SIGSEGV (11).
`abort` and JNI `FatalError` terminate with guest SIGABRT (6). Unreachable,
integer division and invalid indirect-call traps retain their own diagnostics.
The native public-API regression checks SIGBUS without loading Java or libc;
the previous result code dropped the signal while preserving the diagnostic.

## Termination and reclamation

The process driver stops guest threads and cancels waits at termination. A
terminal session also stops every retained process before exposing its final
result. Native reclamation releases continuations, callbacks, file/memory and
provider ownership; it must not restart guest execution from a dead process.

`native_store_release_process_libraries` skips guest destructors for stopped
capsules. Spawn abort stops the unpublished candidate before releasing its
libraries. This prevents reaping a killed/exited child from invoking callbacks
in the waiting parent's context, and prevents host discard from executing
guest destructors after termination. The retained lifecycle regression covers
signal death, ordinary child exit and explicit stopped-capsule release; all
three reproduced an unwanted destructor call before the fix. Explicit
live-owner library release retains its existing behavior; the broader loader
transaction/CRT requirements remain in the loader workstream.

Recovery starts a new Java session with fresh guest state. It does not resume
the failed JVM's heap. The host may reuse its embedding API/runtime after the
failed session is destroyed.

## Acceptance matrix

`java-fault-containment-probe.mjs` shares the same 20-case checks between the
direct command consumer and actual offline Chromium:

- Eleven JNI failures: unreachable, protected read/write, unmapped read,
  truncated file, C-stack guard, C-stack bounds, integer division, invalid
  indirect call, abort and JNI `FatalError`. Another Java thread is parked;
  fatal termination must omit the post-call marker and shutdown hook. The
  C-stack cases use a secondary Java thread with an engine-owned stack/guard.
- Six session quotas: filesystem backing, instructions, process slots,
  resident pages, thread slots and output bytes. Each must reach its marker,
  report the correct limit and stop before its post-operation marker.
- Java heap `OutOfMemoryError` recovery inside the JVM, a missing file-heap
  directory causing VM initialization failure, and a blocked Java deadline.

Every case is followed by successful Java startup in the same embedding
runtime, with a nine-thread cap. The browser gate also rejects external
runtime requests and browser/worker exceptions. The existing Java
ProcessBuilder gate supplies cancellation-during-child-wait and subsequent
Java reuse coverage.

Run the focused commands with:

```sh
make -C src/aux test-java-fault-containment-native
make -C src/aux test-java-fault-containment-native-embedding
make -C src/aux test-java-fault-containment
make -C src/aux test-java-fault-containment-browser
make -C src/cli-rt embedding-check thread-lifecycle process-lifecycle store-checkpoint
```

The native CLI gate checks all eleven JNI fault modes, exact guest exit/signal
status and a subsequent Java launch. The native public-API harness executes
mapped-file SIGBUS and JNI `FatalError`, each followed by Java startup, in one
host process under ASan/UBSan. Its generated asset manifest verifies the
packaged resource hashes. The allocation-injection gate refuses all 90
allocations on its success path and runs a successful fresh session after each
failure in the same native process, checking complete tracked charge release.
These are separate evidence boundaries; a fresh CLI process alone does not
prove reuse of an existing native embedding process.

Evidence is recorded under `build/aux/java/` and `build/engine/logs/`;
the aggregate audit is `build/aux/java/fault-containment-audit-report.json`.
Fresh compilation must match the exercised Java classes/JNI library, and
packaged JVM/engine identities must match the audited artifacts. Preserve
earlier discovery runs and timeouts as diagnostics, not passing receipts.

## Host failure boundary

Handled host allocation failures and configured resource limits are part of
the session contract. An actual native engine bug, host `abort`, OS OOM kill,
or browser-process crash cannot be made recoverable by interpreting a guest
signal number or catching a Java exception. Surviving those failures requires
an external supervisor/process boundary. This implementation does not claim
native register-context recovery, restart of corrupted JVM state, or recovery
from arbitrary host faults. The original plan's "where recovery is supported"
qualification preserves this boundary.
