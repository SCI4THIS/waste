# Shared-v1 pthread lifecycle and mutexes

Shared-v1 guest libc provides pthread create, return/exit, self/equal, join and
detach, plus stack-size, guard-size and detach-state attributes. Compiled C and
C++ probes exercise those operations, per-module TLS and thread-local errno.
This is the lifecycle substrate for the Java port. It does not establish full
pthread conformance or concurrent safety for the remaining libc subsystems.
Normal, error-checking and recursive mutexes also provide real exclusion.
Keys/destructors, deferred cancellation, atfork
handlers and the remaining resource-class/loader state audit remain open.
Shared allocator mutations use a bootstrapped mutex and engine mutation scope.
Shared stream state and complete-call I/O use recursive FILE locks.
Environment APIs synchronize publication; scratch/TLS, locale/domain, calendar
and random-state ownership are described in [libc state](guest-libc-state.md).
Credentials/groups are [kernel-owned process state](guest-credentials.md),
shared by threads and retained across fork/exec. [Account fixtures](guest-accounts.md)
own immutable records and synchronize shared cursors. [Descriptor limits](guest-resource-limits.md)
are enforced process state; other resource classes and loader ownership remain open.
Shared-v1 [condition variables](guest-conditions.md) provide process-private
wait/notify, absolute realtime/monotonic deadlines and safe destruction after
unblocking. Their deferred-cancellation path remains open.

## Cooperative yielding

`sched_yield()` is available in both legacy and shared-v1 libc. The typed
`waste_kernel:sched_yield_v1() -> i32` import admits only a process-owned
application context. A successful call returns through `EXEC_YIELD_PUMP` while
leaving its thread runnable. The common driver rotates processes before each
process's threads; the handoff requires no host thread, descriptor, timer or
wall clock. Success returns zero and preserves errno. Scheduling policies,
priorities and affinity remain unavailable.

The evaluator retains an activation token so a resumed call completes once.
Direct, indirect, reference and tail calls preserve wrapper effects across
continuation capture, thread exchange and fork. After reconstructing that
call chain, the next opcode checks pending signals, including a handler's
non-local return. Synchronous signal callbacks cannot suspend and return
`-1/ENOSYS` from the public wrapper.

`make -C src/aux test-java-zero-yield` builds actual C++ and legacy C callers
against the installed providers. Canonical expectations live in
`src/vfs/root/test/system/java-runtime/zero-yield{,-legacy}.wast`. The probe
checks three-thread data publication, direct/function-pointer calls, errno,
handler rejection, directed signal/`siglongjmp` recovery and subsequent reuse.
The standalone consumers also interrupt an endless yield loop through timeout
and cancellation. See the [Zero target instructions](../src/aux/java/zero/README.md).

## Guest types and startup

Compile every participating object, including the CRT and DSOs, with
`-DWASTE_SHARED_MEMORY_V1 -matomics -mbulk-memory -ftls-model=local-exec`.
Use the matching [shared libc profile](guest-memory-profiles.md) and explicitly
export each TLS-bearing module's [TLS interface](guest-tls.md).
Legacy lifecycle declarations remain unavailable; legacy mutex compatibility
helpers are separate from this interface.

`pthread_t` is an unsigned 64-bit process-local TID, rather than guest `long`
or a host pointer. IDs are monotonic and never recycled. `pthread_attr_t` is
32 bytes, consisting of eight 32-bit words: initialization tag, requested stack
bytes, requested guard bytes, detach state and four zero reserved words.
Attribute init sets a 1-MiB stack, a 64-KiB guard and joinable state. The minimum
requested stack size is 16 KiB. Arenas round to 64-KiB Wasm pages; getters retain
the requested attribute values. Zero guard size is supported. User-supplied
stacks, scheduling attributes and stack-query extensions remain unavailable.
Condition/key layouts and APIs still need their own acceptance gates.

Shared CRT exports `__waste_thread_start_v1(i32, i32) -> i32`. It calls the
supplied guest function-table routine with its argument through ordinary Wasm
`call_indirect`. Kernel admission checks the routine's actual `(i32) -> i32`
type, process-owned memory/control and the root trampoline's signature before
preparing a candidate. The routine can belong to the executable or a DSO.
Its module stays pinned while the thread is live, including before its first
activation. No host executable pointer, native machine stack or host pthread
crosses this boundary.

The engine initializes the candidate's guarded stack and every enrolled module
TLS block before worker entry or successful creation return. Join consumes the
retained pointer result once; normal routine return and `pthread_exit` use the
same result slot. That slot is independent of a host application's optional
Wasm result buffer. Detach publishes its state before the candidate can run;
reaping waits until execution has selected another thread. Stack/TLS addresses
may be reused after reclamation, while old TIDs remain stale. Initial-thread
exit can leave peers running; application main return ends the process.

## Kernel wire interface

All imports live in `waste_kernel`; scalar signatures are checked at load time.
Public pointers are wasm32 offsets. Wire integers are little-endian.

| Import | Signature | Result |
| --- | --- | --- |
| `thread_create_v1` | `(request: i32, bytes: i32, tid_out: i32) -> i32` | Zero and an eight-byte TID on success; negative errno on failure. |
| `thread_join_v1` | `(tid: i64, result_out: i32) -> i32` | Zero and an optional four-byte pointer result; negative errno on failure. |
| `thread_detach_v1` | `(tid: i64) -> i32` | Zero or negative errno. |
| `thread_self_v1` | `() -> i64` | Selected thread's TID. |
| `thread_exit_v1` | `(result: i32) -> ()` | Nonreturning thread exit through the ordinary engine yield path. |

Create requires exactly 32 request bytes:

| Offset | Word |
| --- | --- |
| 0 | ABI version 1. |
| 4 | Guest function-table slot for the start routine. |
| 8 | Routine argument pointer. |
| 12 | Requested stack bytes. |
| 16 | Requested guard bytes. |
| 20 | Zero for joinable, one for detached. |
| 24, 28 | Reserved; must be zero. |

The imports require a shared-v1 application and matching process memory.
Unsupported raw/legacy contexts fail explicitly. Create and join are internal
scheduler waits, never external stdin readiness. Output ranges are prepared
before publication or join consumption. Rejected or abandoned creation releases
an unpublished candidate; an already initialized candidate whose output becomes
invalid is detached. Synchronous callbacks cannot start these blocking
operations or request nonreturning thread exit.

When all threads are blocked indefinitely, the driver publishes
`EXEC_YIELD_PARK` (12) while retaining each thread's actual wait registration.
It does not diagnose a deadlock merely because there is no timer or input
interest: an idle JVM may be waiting for a later signal or host cancellation.
Repeated resumes check host policy and preserve blocked evaluator state;
notification and eligible signals still use the ordinary readiness paths.
The native adapter polls control events without consuming stdin. The browser
worker polls host policy every 16 ms without creating a guest deadline.
Standalone command consumers use the versioned
[session ABI 1.2 parked wait](embedding.md); older session versions fail clearly
if a command reaches this state. True application deadlocks remain parked until
the host interrupts them; this is not automatic deadlock detection.

Before the native adapter sleeps on host descriptors, it also queries shared
internal-wait readiness. An expired process alarm may already have become a
pending caught signal, leaving no timer record; that signal must still wake
a word/join/child waiter. This query retains kernel context selection and
never claims signals or consumes descriptor waits. The guest import owns
delivery and return semantics. Unnamed process-private
[semaphores](guest-semaphores.md) use the same word queues and idle parking.

Kernel operations leave errno unchanged. Libc converts negative errors into
positive pthread error numbers; create maps backing-allocation exhaustion to
`EAGAIN`. It leaves the output TID unchanged on failure. In shared libc,
`__errno_location` selects compiler TLS in the libc module; every thread starts
with zero errno and linked modules share that thread's libc slot. Legacy libc
retains its existing single-thread slot. This does not make unrelated libc
global state thread-safe.

The POSIX lifecycle contracts are recorded in the Open Group specifications
for [create](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_create.html),
[join](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_join.html)
and [attributes](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_attr_init.html).
Cancellation points and cleanup/destructor behavior remain separate work;
session cancellation still stops the complete engine session.

## Mutexes

Shared-v1 provides mutex init/destroy, lock/unlock, trylock, timedlock and
attribute init/destroy/gettype/settype. `PTHREAD_MUTEX_INITIALIZER` initializes
a normal mutex. Mutexes are process-private and non-robust; priority protocols
and cross-process synchronization are not supported. A shared mutex occupies
32 bytes with eight-byte alignment: state/type, a 64-bit owner TID,
depth/waiter count and two reserved zero words. Do not copy a live object.
Legacy keeps its existing 32-byte, four-byte-aligned no-op profile.

Acquisition uses acquire/release atomic state transitions and records the
actual thread owner. Busy trylock returns `EBUSY`; error-checking self-lock
returns `EDEADLK`; recursive acquisition requires matching unlocks and returns
`EAGAIN` on depth overflow. Unlock by a different thread returns `EPERM`.
Destroy rejects a locked or referenced object with `EBUSY`; a destroyed object
or attribute is rejected with `EINVAL` until reinitialized. Concurrent destroy
or initialization of an in-use object remains invalid application behavior.

Contention uses [engine word waits](word-waits.md). Unlock always notifies a
waiter after release, without relying on a possibly stale waiter count. A wake
does not transfer ownership; the waiter retries acquisition, including after a
caught signal. Mutex operations return positive error numbers and preserve
errno. They are not cancellation points or async-signal-safe operations.
Timedlock uses an absolute realtime deadline. It may acquire an available
mutex even with an expired or invalid timespec; validation follows failed
immediate acquisition. A contended invalid nanosecond field returns `EINVAL`,
and a deadline beyond the engine's unsigned-nanosecond range returns
`EOVERFLOW`. No scheduler fairness or priority-inheritance guarantee is made.

This implementation supplies locks for the remaining libc synchronization
work. Other process-wide libc mutation still needs its full audit.

## Allocator mutation scopes

Shared libc serializes malloc/free/realloc, aligned allocation and heap-break
changes with a static mutex requiring no allocation of its own. Internal heap
helpers operate under one acquisition, so realloc and aligned block splitting
do not recursively acquire it. Calloc clears newly owned bytes after allocation.
The engine initializes the main TID/TLS before allocator bootstrap and starts
constructors/workers afterward. Repeated shared allocator bootstrap is rejected.
Legacy retains its single-thread allocator profile.

The private `waste_kernel.mutation_enter_v1() -> i32` and
`mutation_leave_v1() -> i32` imports bracket pure libc mutation. They require
the calling shared application memory/control, return negative errors without
setting errno and allow at most 64 nested levels. Underflow is `-EINVAL` and
overflow is `-EOVERFLOW`; unsupported contexts return `-ENOSYS`. Their typed
scalar signatures are checked by the loader. These imports are not public SDK
functions or application mutex operations.

Within a scope, opcode pumps still return through ordinary C paths so the host
can process cancellation, deadline and resource checks. The scheduler keeps
the same thread selected in that process and defers caught signal handlers
until the final leave. Other processes retain their scheduling share. Fatal
process actions discard all its threads and the incomplete scope. Host
interruption stops the session; it does not pretend to complete the mutation.
Checkpoint/fork/exec and thread lifecycle mutations cannot publish during a
suspended scope. The private ownership probes enforce these boundaries.

Guest-to-guest calls remain valid inside a scope. Host imports are rejected
before invocation except enter/leave, self and word notification, which cannot
block. Direct Wasm atomic waits and nonlocal setjmp/exit paths are rejected too.
A top-level process invocation cannot return with a scope open. Heap acquisition enters the
scope before trylock, closes it before any contention wait, and unlocks before
leaving. This prevents a caught handler from running in the lock-publication
window while keeping all blocking waits outside pure mutation.

The allocator gate checks concurrent byte preservation, calloc zeroing,
realloc, aligned splitting/reuse and per-thread errno through C and C++ DSO
workers. It does not establish async-signal-safe allocation, arbitrary mixing
of sbrk with live malloc blocks, or thread safety of other libc global state.

## Stream locking and buffering

Opaque FILE state is implemented once in `src/aux/libc/stdio-streams.c` for
both guest profiles; formatting remains in `stdio.c`. Shared-v1 adds a
recursive mutex to each stream and provides `flockfile`, `ftrylockfile` and
`funlockfile`. These declarations remain unavailable for legacy guests.
The lock covers a complete fread/fwrite, line read, formatted record or query;
explicit recursive locking also groups multiple calls. See the
[stream lock contract](https://man.openbsd.org/flockfile.3).

A blocked stream retains its lock while the engine runs peers, including
operations on other streams. Only mutex publication and pure buffer updates
use mutation scopes. Descriptor reads/writes, waits and allocations run outside
those scopes. No process-wide stdio lock is held across I/O. Output is eager:
there is no deferred output buffer, `__fpending` remains zero and fflush waits
for complete stream operations. This profile does not promise delayed full/
line-buffered output. Input supports a configurable buffer or one-byte
unbuffered reads. Seeking discards prefetch; ftell and SEEK_CUR account for
unread data and one-byte pushback. Input flush reconciles a seekable descriptor
before discarding its unread buffer; failed seek probes preserve stream state.

A separate registry lock protects publication and reference counts, with no
allocation or stream-lock acquisition while held. `fflush(NULL)` allocates its
snapshot outside that lock, pins output streams, releases the registry and
then locks each stream individually. Close unlinks a stream before dropping
its base reference, retaining its object until pending snapshots finish.
This permits global flush to race stream closure without traversing freed
objects or creating a registry/stream lock inversion. Applications must still
coordinate ordinary FILE use with fclose; concurrent use after close is not
supported. Creation and buffer replacement release unpublished allocations on
failure. Bootstrap publishes standard streams together after all allocations
succeed, and legacy private heap reset discards the previous stream registry.

Shared error-message scratch storage is compiler TLS, so another thread's
strerror/strsignal formatting cannot overwrite it. This remains a partial
C/POSIX stdio profile: unsupported formatting/scanning APIs stay unavailable,
stdio is not async-signal-safe, and deferred cancellation cleanup plus fork
reinitialization remain part of the later pthread interaction work.

## Process environment

Shared-v1 synchronizes environment API readers and writers, retaining immutable
copied values across replacement/removal. Candidate allocation/free and kernel
exec run outside the environment lock; `execv` takes a private vector snapshot.
Direct access to `environ` and borrowed strings still requires application
synchronization. See [the environment contract](guest-environment.md) for
ownership, bounded exhaustion, quiescent fork/exec and cross-runtime gates.
Child repair now resets known libc-private mutexes owned by vanished threads and
repairs key, TLS-finalizer and rwlock registries before `pthread_atfork` child
handlers. See [the shared-v1 atfork contract](guest-atfork.md) and the completed
[finite fork audit](java-fork-audit.md) for concurrent libc state consistency.
Completion of the cancellation API inventory remains open.

## Process exit registrations

Shared-v1 synchronizes C atexit and C++ `__cxa_atexit` registrations in the
process-image-owned guest heap. Allocate and initialize a node before taking
the registry mutex, then publish its link/head inside a mutation scope. A
finalizer selects a matching DSO token, copies and removes the entry under
the same lock, then invokes the copied callback outside that lock. Shared-v1
keeps a claimed node on an owner-tagged running list until the callback returns.
It restarts from the head after every callback, including when new
registrations or recursive finalization occur. No list cursor survives a
callback. Invalid NULL callbacks return -1/EINVAL; failed allocation leaves
the registry unchanged. Legacy retains the same single-thread semantics.

A separate recursive dispatch mutex serializes competing finalizers across
suspended callbacks. It is held outside mutation scopes; registrations use
only the independent registry lock. A callback may allocate, sleep, recurse
into finalization or wait for another thread to register cleanup work. Other
finalizers wait through the engine word queue. This preserves reverse-order
invocation and once-only retirement while permitting callback reentry. The
selector, reverse-order and once-only requirements follow the
[C++ destruction API](https://itanium-cxx-abi.github.io/cxx-abi/abi.html#dso-dtor).
Normal process exit drains remaining callbacks and seals registration under
the registry lock before flushing stdio. A registration racing the empty scan
is either accepted and drained, or rejected with -1/ENOMEM after admission
closes. Explicit `__cxa_finalize(NULL)` leaves registration open. The CRT
routes return from `main` through libc exit without a preliminary stream
flush, so callbacks can release peer-owned streams before exit waits on them.
The private allocator reset discards registrations from the previous image heap.

Shared libc's plain `atexit` retains the callback's code with a private engine
lease before publishing the registration. The lease remains live through
callback suspension and is released after return. Final `dlclose` is refused
while the lease exists; explicit `__cxa_finalize(NULL)` can drain it and allow
a later close. Invalid table targets fail with -1/EINVAL, exhausted lease
storage maps to ENOMEM, and failed list publication releases the acquired
lease. In the fork child, pending entries and leases remain private, while
running entries belonging to vanished peers are discarded without invocation
and their leases released. The surviving thread's running entries remain live.
Allocator repair precedes freeing abandoned nodes, and registry mutation never
spans a callback or allocation. The compiled pin probe verifies pending and
vanished-peer cases.

A shared recursive callback-admission mutex spans exit-node allocation,
callback retain and list publication, plus completed-node retirement/free.
Pthread-key creation and TLS/cleanup registration use the same boundary.
The fork wrapper takes it after application prepare handlers and before the
kernel snapshot. The parent releases it on success or failure; the child
repairs its copied ownership and releases it after repairing all callback
registries and freeing abandoned peer nodes. Neither a callback nor the finalizer's
dispatch mutex acquisition runs while holding admission. This prevents a
snapshot from inheriting a retained callback without its registration node.
`__cxa_atexit` uses the same allocation/publication boundary.

An initializer already protected by the engine once barrier uses a stack token
instead of taking this mutex. Otherwise a fork waiting for initializers could
deadlock nested once cleanup registration. The read-only `once_owned_v1` query
checks only the caller's ownership; release uses the original token.

`test-java-callback-fork-schedules` pauses seven registration paths after
allocation/retain and before publication. The observer sees fork in the real
mutex queue, then releases registration. The child preserves process/key
callbacks, discards pending peer TLS/cleanup records and can acquire all 1,024
leases before draining and registering again. The parent completes its callback
once. All 140 WAST assertions pass; removing admission locking only in staged
registration code fails 31 assertions. A separate always-mutex control restores
the once/fork deadlock and must time out while production completes. No installed
provider is instrumented. The browser target adds standalone, Node and offline
Chromium parity for seven 72-byte streams. Broader libc mutations and loader
transactions retain their separate snapshot requirements.

These process exit callbacks are separate from pthread-key and C++ TLS
destructors. CRT-linked DSOs scope ordinary `atexit` calls to their own
selective finalization; see [dynamic lookup](guest-dynamic-lookup.md#finalization-admission-contract).
Both `__cxa_atexit` and the CRT's plain registrar retain original callback code
and the declared module home; published pending CRT-scoped work drains at
close, while running work refuses close. Cross-DSO and overlapping drains have
453 canonical assertions, including nested callback termination, repeated
cancellation during cleanup/TLS/key destruction and fork cancellation-context
inheritance; see [scoped exit registrations](guest-callback-lifetimes.md#scoped-c-and-c-exit-registrations)
and [cancellation](guest-pthread-cancellation.md).
The common thread finalizer retires abandoned static callbacks and recursive
dispatch ownership before user cleanup, so explicit thread exit and deferred
cancellation do not leave the dispatcher locked. Arbitrary pointers hidden in
callback arguments, private custom dispatchers and broader loader recovery
retain their separate limits.
These functions are not async-signal-safe, and this does not establish full
threaded C++ runtime or process/thread termination conformance.

## Verification

```sh
make -C src/aux test-java-pthread
make -C src/aux test-java-mutex
make -C src/aux test-java-allocator
make -C src/aux test-java-stdio
make -C src/aux test-java-exit
node src/html-rt/test/guest-session/worker.cjs \
  build/html-rt/bash.html build/aux/java/pthread-probes/pthread-browser.json
node src/html-rt/test/offline-browser.cjs --page=bash \
  --java-pthreads=build/aux/java/pthread-probes
node src/html-rt/test/embedding.mjs \
  --java-pthreads build/aux/java/pthread-probes
node src/html-rt/test/embedding-browser.cjs \
  --java-pthreads=build/aux/java/pthread-probes
```

Canonical `pthread-runtime.wast` owns 125 assertions over actual C and C++
observations: attribute widths/values/errors, identities, join values, explicit
exit, detached creation, shared counters, live C frames across sleeps, independent
TLS/errno, DSO unload protection and exactly one process-constructor invocation.
`pthread-abi.wast` adds ten profile/signature rejection checks. The production
worker adds its launcher assertion, for 136 total. Standalone consumers compare
the complete observation stream with native output, including the actual
offline Blob worker. The private native/browser ownership gates separately
cover scheduler, arena, continuation and allocation rollback. High-ID wire
publication, exhaustive malformed-request/COW-output injection, broader libc
concurrency and full cancellation/cleanup acceptance remain further gates.

`pthread-mutex-runtime.wast` owns 98 assertions over compiled C and C++ DSO
workers: ABI layout, static initialization, attributes, busy/destroyed states,
wrong-owner unlock, error-checking self-lock, recursive nesting, expired and
future realtime deadlines, invalid nanoseconds and preserved per-thread errno.
Four workers contend over a counter and complement, sleeping while holding
the lock to force suspended owners and waiting peers. The production-worker
scenario adds one launcher assertion. Use `--java-mutexes=build/aux/java/mutex-probes`
with `offline-browser.cjs` or `embedding-browser.cjs`, or the space-separated
form with `embedding.mjs`, to run these guest bytes through those consumers.

`pthread-allocator-runtime.wast` owns 66 assertions over four compiled workers
performing 16 rounds each against a fragmented heap. Each checks allocation,
alignment, complete payload bytes before/after sleeps, retained realloc data,
zeroing, overflow handling and independent errno; main checks joins, errors and
reuse after thread destruction, including a large allocation from reclaimed
fragments without further heap growth. The production-worker scenario has 67 checks
including the launcher. Use `--java-allocator=build/aux/java/allocator-probes`
with the actual offline/embedding browser gates, or the space-separated form
with `embedding.mjs`. The private native/browser scope gate separately forces
opcode pumps while a nested mutation is open and tests queued caught signals,
cross-process progress, bounded interruption and rejected effects.

`pthread-stdio-runtime.wast` owns 138 assertions over C/C++ workers: recursive
stream exclusion and grouped records, complete shared-input lines consumed
once, global flush racing open/close, independent error-message TLS, buffered
logical offsets and a blocked read while other streams progress. Two 128-KiB
writes share a pipe-backed FILE; its reader verifies complete, noninterleaved
records across backpressure. The production-worker scenario adds its launcher
for 139 checks. Use `--java-stdio=build/aux/java/stdio-probes` with the actual
offline/embedding browser gates, or the space-separated form with
`embedding.mjs`, to compare the same guest bytes. Existing package stdio tests
also check rewind-to-EOF without duplicated prefetch.

`pthread-exit-runtime.wast` owns 130 assertions over four C/C++ workers,
64 initial registrations, callback-created registrations and a real
compiler-emitted DSO destructor. The observer checks once-only invocation,
nonoverlapping dispatch across threads, selective/repeated finalization,
recursive LIFO ordering, preserved errno and callbacks added during normal
process exit. A callback joins a registrar thread while retaining dispatch
ownership, proving registration does not need that ownership. The production
worker adds its launcher assertion for 131. The legacy `exit-registry.wast`
adds 21 checks, including suspended recursive callbacks; its scenario has 22.
`exit-admission-runtime.wast` adds six assertions per execution over a late
registrar holding a stream that exit must flush. The scenario runs both return
from `main` and explicit exit, for 12 assertions plus its launcher. Every
successful registration must have run when registration closes, and the
registrar must release the stream so exit completes. Standalone consumers
also compare the admission executable's 16 observation bytes with native.
Use `--java-exit=build/aux/java/exit-probes` with the offline browser gates or
the space-separated form with `embedding.mjs` for native/standalone parity.

Private [callback code lifetime leases](guest-callback-lifetimes.md) now prevent
final library unload while a registered callback still refers to its code.
The compiled C/C++ gate checks blocking invocation, private fork records, stale
references and exec serial preservation. Shared-v1
[pthread key destructors](guest-pthread-keys.md) now use those leases.
[Resumable driver-owned finalization](guest-thread-finalization.md) now runs
before join publication and stack/TLS reclamation, including ordinary worker
return through existing CRTs and explicit `pthread_exit`. The key registry
and destructor iteration/repopulation are implemented.
[Compiler C++ TLS destructors](guest-cxx-tls.md) now precede keys and normal
process exit handlers. [Cleanup handlers](guest-pthread-cleanup.md) now precede
TLS/key cleanup on explicit thread exit. Deferred cancellation remains open.

Shared-v1 once initialization now publishes completed results, resets after
initializer `pthread_exit`, and serializes fork with active initializers. See
[guest once initialization](guest-once.md) for the control ABI, private
admission imports, callback ownership, recursive waits and verification.
Legacy `pthread_once` and `pthread_atfork` stay unavailable. Shared-v1 provides
atfork handler ordering and partial child repair; broader libc-state consistency
and deferred cancellation remain open.

Shared-v1 now implements process-private [read/write locks](guest-rwlocks.md),
including recursive reads, FIFO writer admission, reader batching, try/timed
operations and fork repair of process-resident wait records. Legacy declarations,
process-shared operation and nonstandard kind selection stay unavailable.

## Processor capacity

Both libc profiles report one configured and online guest processor through
`sysconf(_SC_NPROCESSORS_CONF)` and `sysconf(_SC_NPROCESSORS_ONLN)`. This is the
capacity of a session's current single engine worker, not the host machine's
CPU count. The result is stable across the session's threads and forked
processes and preserves errno. If the engine gains parallel workers within a
session, this provider contract must change with that scheduler. HotSpot's
active processor count uses the online value unless its positive
`ActiveProcessorCount` flag overrides it.
