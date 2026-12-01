# Guest deferred pthread cancellation

Shared-v1 implements deferred pthread cancellation in the engine-owned thread
record. `pthread_cancel` marks a live peer's request pending; the scheduler makes
an enabled target runnable at its next supported cancellation point. Disabled
requests stay pending. New threads start enabled and deferred. Asynchronous
cancellation is unsupported and `pthread_setcanceltype` returns `EINVAL` for
it. `pthread_testcancel` consumes an enabled pending request and exits through
`pthread_exit(PTHREAD_CANCELED)`.

Fork preserves the selected caller's enabled/disabled state and pending
request after application prepare handlers have run. Parent and child then own
independent requests; neither delivery nor a new request in one process changes
the other. A request owned by a vanished peer is not inherited. This differs
from pending POSIX signals, which are cleared in the child. A fork during
cleanup retains the committed exit origin, disabled state and saved result.
The logical C cancellation-point scope follows its continuation; kernel word,
descriptor and join wait records start empty in the child.

The native-libc reference in `src/aux/libc/test/cancellation-fork-host.c`
checks a single-threaded parent's disabled pending request. On this glibc host,
the child remains disabled and delivers that request after enabling and testing
cancellation. This agrees with the inherited thread record in glibc's
[`fork`](https://raw.githubusercontent.com/bminor/glibc/master/posix/fork.c)
and [`_Fork`](https://raw.githubusercontent.com/bminor/glibc/master/sysdeps/nptl/_Fork.c)
implementations; it is the reference for WASTE's pending-request policy.
The broader guest probe intentionally exercises WASTE's child capabilities
after a multithreaded fork; it does not establish portable POSIX permission
to call arbitrary pthread or libc functions before exec.

`test-java-dso-profile` includes `cancellation-fork.c/.wast`: 158 canonical
assertions and 624 observation bytes cover a noninitial caller, disabled and
pending state, prepare-time changes, independent delivery, vanished peers and
fork inside a stack-backed cleanup followed by TLS/key destruction. The
callback pool recovers every transient lease; three permanent atfork leases
remain. The saved pre-fix engine fails 12 observations with the same guest
artifact; the updated native and sanitizer runners match every expected word.
Standalone, worker and actual offline Chromium match the same stream through
`--java-exit-scope`; the private lifecycle gates additionally verify independent
scalar fields, canceled origin/result and empty child wait records.

The current cancellation points are `pthread_testcancel`, `pthread_join`,
`pthread_cond_wait`/`pthread_cond_timedwait`/`pthread_cond_clockwait`, `sem_wait`/`sem_timedwait`,
`sigwait`, `sigwaitinfo`, `sigtimedwait`, blocking `wait`/`waitpid`/`waitid`, `open`, `openat`, `creat`, `close`,
`pread`/`pwrite`, `fsync`/`fdatasync`, `tcdrain`, blocking stdio input/output,
`fclose`, `fflush`, `fseek`/`fseeko`, `ftell`/`ftello`, and `rewind`, `select`, `pselect`,
`poll`, `sleep`, `nanosleep`, `clock_nanosleep` and `usleep` (which use `pselect`), blocking
descriptor `read`/`write` and `readv`/`writev`, `pause`, `sigsuspend`, and
blocking `fcntl(F_SETLKW)` record-lock waits, System V `msgsnd`/`msgrcv`, and
POSIX `mq_send`/`mq_receive`/`mq_timedsend`/`mq_timedreceive`.
`aio_suspend` and `lio_listio(LIO_WAIT)` also enter the cancellation scope;
their [AIO ownership contract](guest-aio.md) preserves the underlying request
when a canceled waiter releases its copied selection. `LIO_NOWAIT` and the
other AIO submission/query/cancellation operations are not cancellation points.
The [message queue contract](guest-message-queues.md) records copied wait
ownership, queue-removal errors, cancellation races and native/browser gates.
`lockf(F_LOCK)` uses the same
blocking record-lock path and inherits its cancellation delivery; `F_TLOCK`,
`F_TEST` and `F_ULOCK` use the nonblocking, query and unlock forms. The
unsupported socket stubs also check
cancellation at `accept`, `connect`, `send`, `sendto`, `sendmsg`, `recv`,
`recvfrom` and `recvmsg` before returning `EOPNOTSUPP`; they do not provide a
network capability. The engine's versioned word wait reports
cancellation to the pthread wait operations, while descriptor waits
are canceled through their resumable imports; neither path unwinds the C
evaluator stack. The scheduler makes a cancellation-enabled thread runnable
from a descriptor wait, and the resumed import drops its pinned wait record
before libc delivers cancellation. `sigwait` removes its signal-wait record
and reports cancellation through the pthread return-value convention before
libc delivers the pending request. Condition wait removes its waiter and
reacquires the caller's mutex before delivery. Semaphore wait drops its waiter
reference before delivery. Thread exit then uses the ordinary finalizer to run
cleanup handlers, C++ TLS destructors and pthread-key destructors in order.

Whole-session cancellation remains a runtime stop. It does not set pthread
requests or run cleanup handlers. Java `Thread.interrupt` is also separate and
uses Java's interrupt status and wait behavior.

`make -C src/aux test-java-cleanup WASM_RUNNER=../../build/cli-rt/wasm` tests a
thread canceled in `pthread_cond_wait` and another canceled in a monotonic
`pthread_cond_clockwait`; both verify that cleanup sees and unlocks the
reacquired mutex and that `pthread_join` returns `PTHREAD_CANCELED`. It also
cancels threads parked in `pselect`, pipe `read`, a full-pipe `write`, a
record-lock wait held by a separate process, `sigwait`, `waitpid`, and
`waitid(WNOWAIT)`, then checks cleanup and canceled join behavior. It also queues
cancellation while disabled and verifies deferred delivery at `open`, `openat`,
`close`, `pread`, `pwrite`, `fsync`, `fdatasync`, and `tcdrain`; it also cancels `sleep`
through its `nanosleep` path. Separate blocked `readv` and `writev` cases check
cleanup and canceled join results. Canceled stdio reads and writes verify that cleanup releases
the per-stream lock. Self-canceling worker checks confirm delivery at `msync`,
`clock_nanosleep`, `pause` and `sigsuspend` entry. Process-alarm cases interrupt
`nanosleep`, `pause` and `sigsuspend`, checking `EINTR`, the remaining-time
result and caught-handler delivery. An isolated `creat` scenario
checks deferred cancellation, cleanup execution, the canceled join result and
that the call does not return. Native acceptance passes; offline Chromium
passes 231 checks including these cases. The fixture also
checks deferred delivery at each unsupported socket cancellation point.
The standard stream positioning/flush/close entry points now check for pending
deferred cancellation before touching a stream and after releasing stream
state; `fclose` defers delivery until the descriptor and stream registry have
been updated. The native cleanup fixture now passes 263 assertions. The offline
Chromium gate separately runs queued cancellation at `fseek`, `ftell`, `fflush`,
and `fclose`; each returns `PTHREAD_CANCELED`, calls its cleanup handler once,
does not return from the operation, and leaves the stream lock usable.
The [finite cancellation audit](java-cancellation-audit.md) adds 80 public
entry points with enabled and disabled pending requests, for both file-offset
widths. Known-EOF reads, one-byte `fgets`, empty writes/formatting and zero
`sleep`/`usleep` calls deliver an enabled request too. Formatted output owns
its temporary buffer and outer recursive FILE lock through cleanup; canceling
a descriptor-blocked formatter releases both locks and the buffer before user
cleanup. Five full-pipe formatter cases independently check lock recovery and
quiescent live allocation totals. The remaining deterministic wake/cancel and
resource-handoff work is recorded in that audit.
After successful `pthread_join` reclamation, semaphore-token consumption or
descriptor creation by `open`/`openat`/`creat`,
the wrapper returns success before delivering a later request. The request
stays pending until the next cancellation point, when caller cleanup can
observe the resource it now owns. Entry/parked checks continue to deliver
requests before commit. Exact-boundary staged-provider schedules verify both
immediate and slow semaphore paths, real join reclamation and descriptor reuse;
the former late checks fail all eight resource-consistency observations.
This is a defined WASTE subset, not complete POSIX pthread conformance.


Static `__cxa_finalize` callbacks can also reach a cancellation point. The
common libc dispatcher now repairs an abandoned static drain before user
cleanup: it retires claimed callbacks, releases code/home leases and every
recursive dispatch-lock interest after the engine has discarded their
evaluator frames. Untouched pending entries remain available to cleanup or
another finalizer. `test-java-dso-profile` adds 90 assertions for nested foreign
callbacks, explicit exit with and without prior cleanup bindings, deferred
cancellation, stack argument preservation, TLS/key order, join values and full
lease-pool recovery. This does not establish interrupted loader graph recovery
or repeated exit from an already executing termination handler; custom private
thread dispatchers continue to own their cleanup contract.


Once an exit is selected, cancellation cannot select another exit from its
cleanup dispatcher. This boundary includes a pending explicit exit, an acted-on
cancellation request and active finalization. Requests to a still-live
terminating TID return success without queuing another delivery; requests after
termination return ESRCH. Accepted explicit exit and acted-on cancellation disable
cancellation immediately; successful ordinary-return dispatcher entry also
starts disabled. This follows the cleanup-entry requirement referenced by
[glibc's cancellation entry](https://raw.githubusercontent.com/bminor/glibc/master/sysdeps/nptl/pthreadP.h).
The runtime supports deferred type only. Successful entry retires pending and
cancellation-wait interests while preserving the chosen return value; failed
preflight preserves its input fields. The termination guard defensively
rejects stale or reenabled delivery bits too. Direct second `pthread_exit`
from an active termination handler retains its unsupported contract.

The `finalization-cancel.c/.wast` companion to `test-java-dso-profile` covers
normal return with a disabled pending request, explicit exit and cancellation.
The main thread repeats requests twice during each cleanup, TLS and key stage;
destructors verify and retain disabled cancellation, wait and call
`pthread_testcancel`.
All stages complete in order, stack arguments survive, join retains the chosen
value, and all 1,024 callback leases become available again. Its 80 canonical
assertions produce 312 observation bytes. The prior engine exposes enabled
cleanup state after explicit/canceled exits; the updated engine starts disabled.
An earlier enable-during-finalization stress also reproduced a recursive-exit
trap; it is defensive evidence rather than the public conformance case.
This is WASTE's termination boundary, not a claim of full POSIX cancellation
conformance or of new cancellation points.
