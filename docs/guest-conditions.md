# Shared-v1 condition variables

The shared-v1 libc provides process-private condition init/destroy,
signal/broadcast, wait/timedwait/clockwait and clock/process-sharing attributes.
`pthread_cond_clockwait` selects CLOCK_REALTIME or CLOCK_MONOTONIC for an
individual wait, regardless of the condition variable's configured clock;
unsupported clocks return EINVAL before releasing the mutex. Static
initialization selects CLOCK_REALTIME; attributes can select CLOCK_MONOTONIC.
Process-shared attributes return ENOTSUP. Legacy declarations remain
unavailable, with no successful condition stubs.

Objects occupy 32 bytes with four-byte alignment; mutexes retain their separate
32-byte, eight-byte-aligned ABI. Objects contain queue/binding state, while an
allocation-free image-owned guard protects all condition mutations. The guard
uses a short engine mutation scope that defers peer threads and caught handlers
while retaining host pumping, cancellation/deadline checks and other-process
progress. No wait or foreign callback occurs inside that scope.

Each waiting thread owns a stack record and notification word. Publication and
one mutex unlock occur in the same scope. Signal selects the first queued
record, removes it and marks its own word notified before waking it; broadcast
does this for every queued record. A notification before kernel wait enrollment
therefore remains visible. There is no wrapping sequence counter or borrowed
condition pointer in the engine wait queue. The engine retains the backing
identity and validates ordinary word-wait completion.

Timeout/error completion and notification choose one outcome under the image
guard. Notification that claims the record first returns success; a timeout
that removes it first cannot be revived by a later signal. Interrupted and
spurious raw wakes retry against the same absolute deadline. Pthread error
numbers are returned directly and errno is preserved. Valid returning paths
reacquire the supplied mutex before returning, including timeout and raw-wait
errors. Invalid nanoseconds and unrepresentable deadlines fail before releasing
the mutex. Negative absolute seconds represent an expired deadline.

Timed waits, including `pthread_cond_clockwait`, are deferred cancellation
points. Cancellation cleanup runs only after the waiter has been removed and
the caller's mutex reacquired; the focused cleanup fixture cancels a worker
blocked in a monotonic `pthread_cond_clockwait` and checks cleanup ownership
and `PTHREAD_CANCELED`.

Dynamic mutex binding lasts while records remain queued. A concurrent wait
using a different mutex is rejected with EINVAL; once all records are unblocked,
a new binding is allowed even while old waiters reacquire their original mutex.
Destroy returns EBUSY for queued waiters, but unblocked waiters never dereference
the condition again. The condition can be destroyed and reused before those
threads reacquire the mutex. This lifetime requirement is also explained in
[glibc's condition implementation](https://github.com/bminor/glibc/blob/master/nptl/pthread_cond_wait.c).
The WASTE algorithm is an authored per-waiter queue, not a copy of that implementation.

A recursive mutex releases and reacquires one recursion level. At depth greater
than one it retains the remaining ownership, so other threads cannot acquire
it during that wait. Predicate loops remain necessary. Conditions are not
async-signal-safe; deferred pthread cancellation/cleanup and atfork integration
remain separate work. Whole-session cancellation still stops the runtime; it
does not fabricate a pthread cancellation return.

`make -C src/aux test-java-conditions` installs both libc profiles and runs
139 canonical C/C++ assertions (140 with the worker launcher). These cover
attributes, both clocks, mutex ownership/binding, recursive depth, destruction,
errno isolation and four-thread monitor handoff. A private companion stages
instrumented providers under `build/aux/java/condition-schedules/`, without
installing them. Its gates hold a waiter before kernel enrollment and before
mutex reacquisition, forcing early/late notification, timeout arbitration and
condition destruction/reuse while the old thread still needs its mutex.
It passes 61 canonical assertions (62 with the launcher). A staged negative
control deliberately publishes after unlocking; the same WAST detects six
failures, including lost notifications and invalid retention of the condition.
The gates use explicit word handshakes rather than timing assumptions.

Use `--java-conditions=build/aux/java/condition-probes` and
`--java-condition-schedules=build/aux/java/condition-schedules` with the offline
browser gates. `embedding.mjs` accepts space-separated directory arguments and
compares the native 504/236-byte streams with standalone API/worker execution.
The controlled companion uses a staged positive provider with gates; the
functional fixture uses the actual installed production provider. Deferred
cancellation remains open, so these checks do not establish full POSIX pthread
conformance or complete the condition stage's cancellation acceptance.
