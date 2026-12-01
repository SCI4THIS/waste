# Guest once initialization

The shared-v1 provider implements `pthread_once` with a four-byte, four-aligned
`pthread_once_t` and `PTHREAD_ONCE_INIT` equal to zero. Legacy declarations
remain unavailable. Controls must have static storage duration, be initialized with
`PTHREAD_ONCE_INIT` and remain live for every caller, including blocked callers. Application code must
not copy, reset or access an active control directly.

An acquire load of completed state returns without registering a callback or
entering the kernel. On the slow path a short libc mutation scope publishes
initializer ownership. The initializer runs without that scope and can block,
create threads and initialize other controls. Release publication follows its
normal return; every successful caller observes the initialized data. Contending
callers use the engine's compare/enqueue word wait and retry after notifications
or caught signals. `pthread_once` itself is not a cancellation point. Entering
the same control recursively waits indefinitely; it cannot report completion
or invoke the initializer a second time.

An initializer that calls `pthread_exit` leaves its control incomplete. Its
cleanup record resets the word and wakes contenders, which can attempt
initialization again. This uses the stack-preserving v2 thread dispatcher from
[pthread cleanup](guest-pthread-cleanup.md). Deferred pthread cancellation is
still unavailable; implementing its delivery remains a separate stage. Guest
traps, exec, process exit and whole-session cancellation discard the image
without attempting to resume its initializers.

Each slow attempt retains a cleanup record and two callback interests: its
libc cleanup routine and the proposed initializer. The second interest lives
in process-owned registry data alongside the first. Normal completion, retry
failure, explicit thread termination and child repair release both. Child
repair never follows a vanished peer's borrowed stack argument. The record
remains 32 bytes and shares the existing 1,024-record termination pool; both
interests count against the existing 1,024-callback process limit. Exhaustion
of the void cleanup-registration helper traps explicitly before claiming the
control. It cannot turn a failed initialization into successful completion.
Null/misaligned controls, null routines and invalid control states return
`EINVAL` defensively; these do not expand the valid POSIX input contract.

## Fork admission

The engine counts live initializer claims per thread and process. Fork from
inside an initializer returns `-1` with `EDEADLK`, before allocating a child.
A fork by another thread waits for all active claims to finish or reset. Its
wait closes admission to new initializers. Already active initializers may
nest on other controls while the barrier drains. Completed controls always
retain their fast path. Multiple waiting forks keep admission closed until
each has taken or abandoned its snapshot.

Four private, strictly typed `waste_kernel` imports implement this protocol:
`once_begin_v1`, `once_end_v1`, `once_wait_v1` and `once_owned_v1`, each
`() -> i32`. Begin/end
require a short mutation scope and maintain checked counts without allocation.
Begin returns `-EAGAIN` when a fork bars fresh admission; wait suspends outside
the scope. The driver reevaluates the predicate and maps an idle internal wait
to host `PARK`, or `SELECT` when a process timer is pending. No new host ABI wait
or browser primitive is required. Caught signals remain deliverable and fatal
signals stop the whole process. Exec/stop discard all counts and wait kinds;
checkpoint rejects live once accounting. Direct native fork APIs reject an
active caller with `EDEADLK` and active peers with `EBUSY`.

The read-only ownership query reports whether the calling thread already owns
an initializer claim, without consuming a count; a peer's claim does not count.
It returns `-ENOSYS` outside a shared application and `-EINVAL` for bad arity.
Callback admission uses this existing fork protection instead of waiting on a
mutex held by a fork that is draining the initializer. A stack token records
the selected protection through publication and release. The controlled
callback/fork gate includes an always-mutex negative provider which deadlocks
the existing nested-once fixture while production completes.

The snapshot therefore contains completed controls and no peer initializer in
progress. Ordinary application mutexes retain their separate fork semantics.
This barrier does not implement `pthread_atfork` or general libc child repair.

## Verification

`make -C src/aux test-java-once` builds C/C++ callers and a DSO, then executes
the canonical `test/system/java-runtime/pthread-once-*.wast` observations.
They cover shared publication, preserved errno, repeated calls, retry after
`pthread_exit`, stack cleanup, self-fork failure, foreign-fork draining, fresh
admission, nested admission and independent child/parent callback interests.
The private paired-interest probe holds an initializer lease before calling it
to force child repair of a vanished peer; it is not another public pthread API.
Malformed import signatures and legacy-provider admission have separate checks.

The native/browser C thread-lifecycle probe covers scope, arity, count
overflow/underflow, checkpoint/finish guards, barrier readiness and process
stop. The compiler harness also checks native timeout of recursive entry after
its first `ONCE` marker. `--java-once=build/aux/java/once-probes` selects the same
guest bytes in the standalone Node/worker and actual offline browser gates.
The standalone consumers check recursive timeout/cancellation and reuse before
comparing the successful observation stream with native.

The shared once/fork fixture also locks an application mutex in the forking
thread. The child observes `EBUSY` from `pthread_mutex_trylock`, unlocks its
copied ownership, and exits; the parent independently unlocks its copy. This
checks that child repair changes libc-private coordination state while
preserving application mutex state owned by the surviving thread.
