# Guest thread finalization

The shared engine owns a resumable finalization phase between a thread's start
routine ending and publication of its join result. The private
`waste_kernel.thread_set_finalizer_v1` and `thread_set_finalizer_v2` imports
bind one process-wide guest dispatcher. Current libc uses v2 to drain
[pthread cleanup records](guest-pthread-cleanup.md), then
[compiler C++ TLS destruction](guest-cxx-tls.md) and
[pthread keys](guest-pthread-keys.md). Deferred cancellation uses this phase;
the supported points and remaining coverage are documented in
[pthread cancellation](guest-pthread-cancellation.md).

Each import takes an i32 function-table index and returns i32 zero or negative
errno, preserving guest errno. It requires a shared-v1 application and the
same live process memory/table identity as callback lifetime admission. Other
runtime profiles return `ENOSYS`; mismatched scalar import signatures fail
linking. Null, out-of-range, foreign, non-function and wrongly typed targets
return `EINVAL`. V1 requires a guest-defined `() -> ()` dispatcher; v2
requires `(i32) -> ()` and passes zero for routine return or one for explicit thread exit.

Binding allocates nothing and copies the resolved defining owner and function
index, so later function-table writes cannot redirect cleanup. Repeating the
same target/version binding succeeds; another returns `EBUSY`. Admission
from a short libc mutation scope returns `EINVAL`, without allocating or publishing state.
The defining module remains retained until executable-image replacement or
process teardown. Its final `dlclose` returns `EBUSY` before teardown, even
when no callback frame is active. Ordinary extra open references can still be
closed. The binding is independent of releasable callback lease IDs.

On ordinary secondary-thread return or explicit `pthread_exit`, the driver
saves the original return value and abandons the ended invocation's evaluator
frames after ordinary C returns. It cancels obsolete waits/join claims and
uses the owned C stack's top for v1. V2 validates and preserves the actual
stack pointer so cleanup arguments in suspended routine frames survive. Its
new evaluator runs below that data. Preflight failure preserves frames, waits
and run state. Both keep compiler TLS, stack backing, thread identity and join
ownership while invoking the dispatcher. A sole thread may
not have enrolled scheduler slots; its provider frames are still checked and
cleared before starting cleanup. Live C activations reject this transition.

The dispatcher runs through ordinary evaluator calls. It may block repeatedly,
call another guest module, create/join peers, fork or exec through the shared
driver. Waiting threads remain alive and joiners remain blocked. The driver
publishes the saved return value only after dispatch returns; detached
reclamation follows completion and selection of another context. A trap stops
the application without publishing a successful join. Calling `pthread_exit`
again from the dispatcher is currently rejected, rather than restarting it.

Initial-thread `pthread_exit` uses this phase too. Normal libc process exit
separately drains the calling thread's C++ TLS before process exit handlers;
other threads and key values retain process-level termination semantics. Fatal
signals and session interruption abandon pending thread cleanup. Fork copies the calling thread's
phase and saved result, and resolves the retained dispatcher through its private
module graph. Exec drops the old binding and phase, including compatibility
WAST-handler replacement. Checkpoint capture/restore rejects registered
dispatchers or an active finalization phase, preserving existing state.

The existing version-1 thread CRT remains unchanged: the driver detects its
routine returning and selects cleanup. Updating a CRT is therefore not required
to finalize existing threaded modules with a future matching libc provider.

`make -C src/aux test-java-thread-finalization` compiles a C executable and C++
DSO and runs 54 canonical observation assertions plus six profile/type boundary
assertions. The DSO holds the dispatcher, has real linker TLS and calls back
into executable TLS. The gate checks ordinary/explicit return values, repeated
binding, retained module ownership, a blocking callback before join, detached
cleanup, private fork state, and private-binding compatibility with empty and
nonempty libc static drains. Its worker scenario adds the launcher
assertion (61 total). Standalone consumers compare all 208 native observation
bytes. Use `--java-thread-finalization=build/aux/java/finalization-probes` with
the offline Chromium and standalone embedding gates.

Private native/browser C checks also cover initial-thread exit, repeated waits,
table replacement, fork during cleanup, exec, process return/traps, checkpoint
boundaries and a sole thread exiting from another provider. Native fault
injection covers every measured first-dispatch allocation and retries in the
same store. Operand/control evaluator buffers retain independent ownership
after partial allocation failure; a retry neither overwrites a retained buffer
nor assumes its partner exists.

Pthread keys now have generation-safe definitions and TLS values, clearing
before calls, iteration/repopulation and ownership of callbacks captured
before deletion. Their dispatcher runs callbacks outside registry locks using
the [callback lifetime operations](guest-callback-lifetimes.md). C++ automatic
TLS destructors now drain before keys through the common libc dispatcher.
Cleanup records precede TLS on explicit thread exit through v2; shared-v1
deferred cancellation uses that same entry path. Remaining cancellation-point
coverage is tracked in [pthread cancellation](guest-pthread-cancellation.md).

Before user cleanup, the common libc v2 entry point retires static-exit
callbacks abandoned by the terminating thread and releases all of its
recursive finalization-dispatch ownership. The driver has already discarded
those evaluator frames. This repair uses no termination-record or callback
lease allocation and leaves untouched pending callbacks available for cleanup
or another finalizer to drain. A nonempty libc static drain installs the common
binding when possible; empty drains do not replace a caller's later binding,
and private custom dispatchers retain their own contract. Nested foreign-code
callback exits, cancellation, stack-backed cleanup arguments, TLS/key ordering
and full lease-pool recovery are covered by the 90-assertion termination case
in `test-java-dso-profile`. Repeated exit from inside an already executing
termination handler remains outside this acceptance.

`make -C src/aux test-java-cleanup` checks the v2 contract through public macros
and real stack-backed arguments, alongside the retained v1 gate above. The
private probe tests both versions, reason preservation through fork and
invalid-SP rollback. Allocation injection covers each measured v1/v2 dispatch
allocation and successful retry; an optional decoded-code shrink failure may
complete successfully while retaining its original buffer ownership.


Committed termination also bars another cancellation delivery while its
dispatcher remains schedulable. Entry drops pending/cancel-wait interests only
after preflight succeeds and starts destruction with cancellation disabled;
the chosen return value remains intact. Accepted explicit/cancellation exits
also disable cancellation at request delivery. Live terminating TIDs accept further requests without queuing a
second exit. Word, join, descriptor and scheduler readiness use the same
predicate, so destructor waits still use their actual readiness/deadlines.
The compiled repeated-cancellation companion has 80 WAST assertions across
return, explicit exit and cancellation, with requests during cleanup/TLS/keys.
Private C checks also cover stale bits, state changes, real wait notification,
actual self-join errors, post-exit ESRCH and cancellation-preserving invalid-SP
rollback. Direct second `pthread_exit` inside a termination handler remains a
separate unsupported operation.

Fork from a cancellation cleanup retains its disabled state, canceled origin
and saved result as well as the dispatcher phase. The child finishes the
surviving stack-backed cleanup, then TLS and key destruction; new requests
cannot restart its exit. `cancellation-fork.c/.wast` exercises this through
the shared-v1 C ABI alongside independent parent/child pending-request cases.
Private C checks separately verify the canceled-origin bit and result in the
cloned capsule.
