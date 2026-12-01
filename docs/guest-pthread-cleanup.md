# Guest pthread cleanup handlers

Shared-v1 provides paired `pthread_cleanup_push(routine, argument)` and
`pthread_cleanup_pop(execute)` macros. They create one lexical block and must
be paired at the same nesting level in a function. Routine, argument and
execute expressions are each evaluated once. A nonzero execute value invokes
the removed handler; zero only retires its registration. The macros also work
in the current C++ profile, which does not enable C++ exceptions.

Explicit `pthread_exit` drains pending handlers in reverse registration order,
then C++ TLS destructors and pthread-key destructors, before publishing a join
result or reclaiming detached storage. A handler can block or establish and
pop another handler. Normal process exit does not drain cleanup handlers;
its calling thread's C++ TLS follows the separate normal-exit contract.
`_Exit`, fatal traps/signals, exec and whole-session stops abandon registrations.
Deferred cancellation runs these handlers when delivery reaches `pthread_exit`.
The `test-java-cleanup` acceptance cancels a thread blocked in
`pthread_cond_wait`, verifies cleanup can unlock the reacquired mutex, and
checks join reports `PTHREAD_CANCELED`. It also cancels threads parked in
`pselect`, pipe `read`, a write to a full pipe, and `fcntl(F_SETLKW)` waiting
on another process's record lock, then verifies cleanup and join behavior.
See [deferred pthread cancellation](guest-pthread-cancellation.md) for the
implemented API and remaining cancellation-point coverage.

The semantic targets are the POSIX descriptions of
[cleanup push/pop](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_cleanup_pop.html)
and [thread exit](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_exit.html).
The supported macro scope rules also follow the
[AIX description](https://www.ibm.com/docs/en/aix/7.3.0?topic=p-pthread-cleanup-pop-pthread-cleanup-push-subroutine).
Leaving a macro scope with return/goto, jumping across unmatched scopes, and
recursively exiting a handler already invoked by thread exit remain undefined
uses. This is the documented subset, not complete pthread conformance.

Cleanup lease acquisition and record publication share the callback-admission
boundary with fork. The private paired form used by once initialization keeps
its cleanup and initializer-code interests in one transaction. Forced schedules
pause after the first or both leases, then verify child repair drops pending
peer work without invoking it and recovers the complete lease pool. Nested
once initialization uses the kernel's existing fork protection instead of
waiting on a fork owner that is draining that initializer. See
[callback admission](guest-callback-lifetimes.md#process-atexit-integration).

## Stack and evaluator ownership

The private `waste_kernel.thread_set_finalizer_v2` import has the same
`(i32 table_slot) -> i32` scalar wire shape as v1, but requires a guest-defined
dispatcher of type `(i32 reason) -> ()`. Current reasons are zero for routine
return and one for explicit thread exit. It retains one immutable defining
owner/function/version binding per process and allocates nothing. Repeating
the same binding succeeds; a different target/version returns `EBUSY`.
Profile, memory/table identity and mutation-scope checks match v1. Wrong scalar
import types fail linking; wrong dispatcher types return `EINVAL`.

V1 retains its `() -> ()` dispatcher and fresh-stack behavior. V2 preserves the
selected thread's actual C stack pointer after the exiting evaluator's C calls
have returned. Its new evaluator runs below suspended routine data, so pointers
to that routine's stack arguments remain valid. Owned stack bounds and
16-byte alignment are checked before any frame, wait or run-state mutation.
Compiler TLS and stack backing remain owned until the dispatcher completes.
No host C continuation or C++ exception machinery is retained.

Fork copies the calling thread's finalization reason, version and saved result.
Exec drops all of them, including compatibility WAST-handler replacement.
Checkpoint still refuses a bound dispatcher or active finalization phase.
The existing version-1 application/thread CRT does not need replacement.

## Registration and lifetime

Libc shares a fixed pool of 1,024 process-resident, 32-byte termination records
between cleanup handlers and compiler C++ TLS destruction. Each record owns a
u64 TID, callback, argument, lease and list link. The private once helper uses
the record's remaining word for a second initializer-code lease, released with
the cleanup lease without following a peer stack; see [once](guest-once.md).
Compiler TLS holds separate
pending cleanup, active cleanup and TLS heads. Registry links never borrow peer
stacks. The public macro's private frame is one four-byte token, with a ten-bit
slot and a non-recycled 22-bit generation. It is cleared before a popped handler
runs. Admission publishes both the record and token in one short mutation scope.
Allocation, blocking and callbacks stay outside that scope.

Registrations lease callback code until retirement and completion of a captured
invocation. The argument pointer is borrowed: callers still own heap/DSO
argument storage. The preserved thread stack specifically keeps suspended
routine arguments alive through cleanup. A popped handler retains its record and lease while it blocks, even
though it is no longer pending. Fork retains only its caller's pending/active
records; PID repair drops vanished peer interests before admission or public
`dlclose`, without dereferencing their argument pointers. Parent interests remain
private. A manual pop handler that calls `pthread_exit` abandons its evaluator;
dispatch retires those completed active borrows before draining pending handlers.

Cleanup push has no error result. Invalid private frames, generation/pool
exhaustion or failed lease admission cause a process trap, rather than silently
accepting an unregistered cleanup. A failed admission publishes no token/record
and releases a newly acquired lease. C++ TLS registration retains its nonzero
error result. The shared engine callback-pool limit also bounds admission.

## Verification

`make -C src/aux test-java-cleanup` compiles a C driver, C initial-thread
executable and C++ provider. Canonical WAST checks 152 observations plus six
v2 import/profile boundaries (158 native checks; the browser page launcher
adds one setup check). Legacy headers reject both macros and the legacy
provider exports neither helper. The ordinary observation stream remains 340
bytes; separate cancellation and atfork reports check cleanup dispatch,
`PTHREAD_CANCELED`, callback lease protection and parent/child callback calls.
The tests cover:

- Paired scope/pop suppression and single expression evaluation; reverse calls,
  nested cleanup and cleanup before C++ TLS/key destruction.
- Stack argument canaries on minimum-size stacks, blocking handlers, detached
  cleanup, exit from a manually popped handler and initial-thread exit.
- Fork during cleanup, child repair, callback unload rejection before its first
  invocation, and successful close after pop while the registering thread lives.
- Two complete rounds of 1,000 scoped registrations, bounded exhaustion, normal
  process exit, immediate/fatal stops, successful exec and failed exec retention.

Initial-thread cases preload their TLS-bearing provider before main TLS setup.
Use `--java-cleanup=build/aux/java/cleanup-probes` with the offline page,
direct/Node worker and standalone Blob-worker gates. Private C probes check v1/v2
type separation, actual stack pointers, preflight rollback, fork state and every
measured first-dispatch allocation, including an optional code-buffer shrink.
Broader cancellation-point coverage, C++ runtime synchronization and late-loaded
TLS remain separate requirements.
