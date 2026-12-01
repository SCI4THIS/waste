# Thread signal ownership

Shared-v1 guest libc provides `pthread_sigmask`, `pthread_kill` and `sigwait`.
It also provides `sigwaitinfo` and `sigtimedwait` with optional sender metadata.
Their versioned engine imports have exact scalar signatures:

| Import | Parameters | Result |
| --- | --- | --- |
| `thread_sigmask_v1` | i32 operation, i32 input address, i32 old-mask address | i32 |
| `thread_kill_v1` | i64 local TID, i32 signal number | i32 |
| `thread_sigwait_v1` | i32 set address, i32 output address | i32 |
| `thread_sigwaitinfo_v1` | i32 set address, i32 optional info address, i32 optional timespec address | i32 |

The first three imports return zero or a negative error number; their public
libc APIs return a positive error number on failure without setting errno.
The info import returns a signal number or negative error; `sigwaitinfo` and
`sigtimedwait` return `-1` with errno on failure. Their legacy
declarations are unavailable, and raw calls outside a shared-memory application
return `-ENOSYS`. `pthread_t` remains u64 in shared-v1 and the existing guest-long
type in the legacy profile; signal declarations can obtain it from `sys/types.h`.

Each kernel thread owns its mask, directed pending set, interrupted-wait signal
and synchronous wait selection. The process owns dispositions, action masks,
handlers, its pending set and alarm. A new thread inherits only its creator's
mask. A directed occurrence is visible only to its target. A process occurrence
can be consumed by one eligible thread. `sigpending` exposes blocked members of
the union of the calling thread's directed set and the process set.

Repeated occurrences of one signal coalesce within each pending set. A thread
occurrence and process occurrence of the same number remain independent; this
implementation chooses the directed occurrence first. Installing `SIG_IGN`
discards that number from every queue. Blocked default notifications, including
`SIGCHLD`, remain available to `sigwait`; unblocked default ignored notifications
are discarded without interrupting a syscall. Masks cannot block `SIGKILL` or
`SIGSTOP`, including during a temporary pselect mask or a caught handler.

A signal claimed during `pselect` carries a copy of that wait's effective
temporary mask. Cancelling the wait restores the interrupted caller's mask;
handler entry separately combines the claimed mask with the action mask and
self bit. Handler return restores the caller's mask. Taking a delivery consumes
its mask along with its number, so a later nested handler cannot inherit stale
temporary state. All four mask words participate in this scope transition.

`pthread_kill(thread, 0)` queries a live thread in the caller's process without
queuing anything. Unknown, joined, detached-reaped or completed thread handles
return `ESRCH`; invalid signal numbers return `EINVAL`. Handles are never
recycled within a kernel lifetime. A blocked directed signal remains pending
until that target unmasks or accepts it. `raise` targets the calling thread;
`kill` targets a process or process group. An unmasked self-directed signal is
handled before its generating call returns.

Runnable threads encounter signals at bounded engine opcode checkpoints.
Read/select, libc word waits, joins and once barriers include the selected
thread's pending set in readiness. Readiness checks never consume an occurrence
for an evaluator that has not yet been selected. A caught handler on a Wasm
atomic waiter can run while preserving the language wait: it does not invent an
EINTR result or turn the handler into a notification. Fatal dispositions stop
every thread and produce one process wait status. `SIGKILL` has process-wide
effect even when a different thread owns a libc mutation scope.

`sigwait` copies its 128-bit selection into the existing kernel wait record.
It accepts one matching directed/process occurrence without invoking a handler
for that occurrence. It checks output storage before consumption. A caught
unrelated signal runs normally, then the wait resumes with its original copied
selection regardless of `SA_RESTART`; `sigwait` does not expose EINTR. It uses
the ordinary SELECT wait/resume boundary, so host timeout and session
cancellation work without guest polling or an additional browser primitive.
The engine also exposes an absolute-monotonic-deadline variant of this
pointer-free wait primitive. Its scheduler timeout resumes with `EAGAIN` and
clears the retained wait; a matching signal accepted before the deadline takes
precedence. Shared-v1 `sigtimedwait` and `sigwaitinfo` expose this primitive through the
versioned `thread_sigwaitinfo_v1` import.
The private lifecycle gate also verifies that a resumed wait cannot replace
its copied selection or deadline, `UINT64_MAX` retains its full width, a caught
unrelated signal releases the deadline with `EINTR`, and a missing clock returns
`ENOSYS` without registering a wait.
Native ASan/UBSan, Node Wasm and actual offline Chromium pass all 3,574
lifecycle checks with these cases. The focused logs are
`build/java-timed-signal-{native,node,chromium}.log`; Chromium records the
result in `build/engine/logs/embedding-thread-lifecycle-browser-results.json`
and reports no external runtime requests.

Fork clears both pending sets and the alarm, retains the caller's mask and
dispositions, and drops peer threads. Exec retains the caller's directed set,
process pending set, mask and alarm, drops peer sets, and resets caught actions.
Exec preflight uses a fork-style candidate kernel; the live retained state is
copied at commit after temporary wait masks are restored. A rejected preflight
leaves the old process untouched.

Pending occurrences now own bounded sender metadata alongside their bits.
The first occurrence in each queue retains its code, PID, real UID and child
status when repeated standard signals coalesce. Directed and process
occurrences remain independent. `kill` records its caller, `pthread_kill` and
`raise` record the calling process with the thread-directed code, and SIGCHLD
records the child's PID, real UID and exit status or terminating signal.
Engine-generated alarms, terminal and resource notifications use the kernel
origin code. Consumption, explicit clearing and ignore transitions retire the
metadata with its bit. Fork clears both; exec preserves the surviving queues,
including the candidate-image commit path. The internal wait-with-info API
copies output only on acceptance and retains no output pointer across a wait.
The public functions return the signal number, or `-1` with `errno`. A null
output discards metadata and a null timeout waits indefinitely. The import
prepares all 128 output bytes before consumption and writes zeroed reserved
fields. A malformed output leaves the occurrence pending. Invalid timespec
returns `EINVAL`, timeout returns `EAGAIN`, and an unrelated caught signal
returns `EINTR` after running the handler even with `SA_RESTART`. Both functions
use the shared-v1 deferred cancellation scope. Their common `sys/siginfo.h`
layout preserves the existing `waitid` ABI.
With sender ownership and process integration cases, the current lifecycle
gate passes 3,590 checks under native ASan/UBSan, Node Wasm and actual offline
Chromium. Allocation-failure coverage remains 3,026 checks and the native
process lifecycle gate passes 204. Evidence is in
`build/java-signal-metadata-{native-final,node-final,chromium}.log`,
`build/java-signal-metadata-native.log` and the lifecycle browser JSON above.

The public-function fixture now passes 271 canonical assertions (272 including
the launcher): 259 compiled observations and 12 import-boundary checks. Native,
standalone, worker and actual offline Chromium agree on all 1,028 bytes.
Both functions cancel while parked, accept directed notifications, and return
`EINTR` after an unrelated handler installed with `SA_RESTART`. The complete
257-word stream also matches under the native ASan/UBSan runner with no
diagnostics (`build/java-sigwaitinfo-sanitize.json`). The current installed
Java launcher passes `-version` against the refreshed provider.
Evidence is in `build/java-sigwaitinfo-{signals,command,chromium}-restart.log`,
`build/java-sigwaitinfo-jvm-version.log`, and
`build/engine/logs/embedding-offline-results.json` (`threadSignals`).

This remains a bounded signal profile, not full POSIX signal conformance.
Signals use coalescing bit sets; queued real-time payloads, `siginfo_t` handlers,
alternate signal stacks, native fault contexts and stop/continue job-control
scheduling are unavailable. Default stop requests return `ENOSYS`. Handlers
remain synchronous guest callbacks and cannot block. `sigsuspend` supports an atomic
temporary mask, and shared-v1 `sigwait`, `sigwaitinfo`, `sigtimedwait` and `sigsuspend` support deferred pthread
cancellation through the existing cancellation-point scope. Session cancellation is distinct from pthread
cancellation and Java interruption. Zero's safepoints and frame anchors remain
part of its OS port.

The kernel context-creation gate verifies inheritance of a handler's effective
temporary/action mask. This is an internal ownership check: public pthread
creation from synchronous handlers remains unavailable, as do blocking handler
operations. The gate does not establish resumable signal callbacks.

## Verification

`make -C src/aux test-java-signals` installs matched libc snapshots, builds the
C observer and C++ DSO, and runs canonical system WAST under
`src/vfs/root/test/system/java-runtime/`. Observations cover mask aliasing and
errors, inherited masks, targeted/process separation, handler identity,
simultaneous synchronous waiters, coalescing, CPU-bound delivery, stale handles,
fork clearing, process-wide fatal actions and exec retention of pending signals
and alarms. Legacy declaration and import-type boundaries are checked too.

The native/browser C lifecycle probe checks queue ownership, copy/exec rules,
copied synchronous selections, default notifications and a real parked Wasm
atomic waiter. It also checks pselect delivery before admission and after
suspension, nested mask scopes, context inheritance and fork inside the handler.
The canonical `engine-regressions/signal-masks.wast` checks real guest handler
entry under a temporary mask and restoration of every original word. Native
sanitizer allocation injection continues to cover
existing thread/exec/loader rollback paths. Standalone consumers use
`--java-signals=build/aux/java/signal-probes`, compare the native byte stream,
and verify parked `sigwait` timeout/cancellation followed by session reuse.
The actual offline Bash page runs the matching authored WAST scenario.

The requirements trace to The Open Group's
[`pthread_kill`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_kill.html),
[`pthread_sigmask`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_sigmask.html)
and [`sigwait`](https://pubs.opengroup.org/onlinepubs/9799919799/functions/sigwait.html)
contracts. These focused regression probes do not establish certification.
