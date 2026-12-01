# Guest pthread keys

Shared-v1 provides `pthread_key_create`, `pthread_key_delete`,
`pthread_getspecific` and `pthread_setspecific`. Legacy declarations remain
compile-time unavailable. The profile publishes `PTHREAD_KEYS_MAX=128` and
`PTHREAD_DESTRUCTOR_ITERATIONS=4`; the corresponding `sysconf` queries return
those values. Stack/thread queries report the existing 16-KiB minimum and
64-thread process bound, checked against the kernel's configured bound.

Definitions belong to the process image; values live in libc's compiler TLS.
New threads see empty values. Reusing a physical definition slot cannot expose
an earlier key's values: opaque 32-bit handles include a nonzero generation and
an eight-bit slot index. A 24-bit image-local serial never wraps; exhaustion
returns `EAGAIN`. The image has 128 live-key slots plus room for 64 retired
definitions, one per possible concurrently executing destructor. Callers must
treat key handles as opaque, including slots beyond the live-key count.

Creation initializes the caller's output only after publication. A destructor
definition retains its code with an engine callback lease, admitted outside
the registry lock. Failed publication releases that temporary lease. Allocation
failure returns `ENOMEM`; key/resource/ID exhaustion returns `EAGAIN`. These
APIs preserve errno. Invalid/deleted handles return `EINVAL` from set/delete
and NULL from get; they never name a reused generation. Changing or deleting
a value does not free its application-owned object or call its destructor.

Retain through definition publication uses the shared callback-admission
boundary with fork, preventing a copied lease without a key definition.
An active once initializer uses its existing kernel fork protection instead
of blocking on the mutex held by a fork waiting for that initializer.
The forced key-creation schedule verifies the child can use/delete the copied
definition and recover the full lease pool; see
[callback admission](guest-callback-lifetimes.md#process-atexit-integration).

The image binds libc's dispatcher to the engine's
[resumable finalization phase](guest-thread-finalization.md). Before a call it
clears the thread's value and retains an invocation interest in the definition.
The callback runs outside the lock and can block, delete keys or install more
values. Four passes permit repopulation, including the restore-thread-pointer
pattern used by the pinned OpenJDK. NULL values and NULL destructors produce
no callback. This follows the
[POSIX key destructor contract](https://www.man7.org/linux/man-pages/man3/pthread_key_create.3p.html).

Deleting a key immediately invalidates its handle and releases a live-key
slot. A definition captured by a running callback stays retired, with its
module lease, until all captured calls return. Other threads can admit the
full 128 live keys while such callbacks are suspended. Retired definitions
remain in process data, never in borrowed peer stacks. This permits safe
concurrent deletion and avoids releasing code when only the first of several
callbacks returns. Join/detach publication follows dispatcher completion;
initial-thread `pthread_exit` uses the same dispatcher. Ordinary process exit
and interruption retain their separate process-level behavior.

Fork copies definitions and the calling thread's TLS values. On the child's
first key operation, or before public `dlclose`, the registry discards borrows
from vanished peers and keeps a borrow held by the calling destructor. Repair
precedes a new callback lease admission, so orphan interests cannot prevent
the child from admitting a key. PID observation occurs after entering the
short mutation scope, preventing a caught fork handler from invalidating a
previously sampled PID. The engine permits its read-only `getpid` operation in
that scope. Shared-v1 atfork child repair invokes this registry repair before
user child handlers; broad libc-state consistency remains in progress.

Callback leases retain their immediate table owner. The loader also blocks
final unload while a live process module has a linked function import or a
resolved `GOT.func` handle referring to the provider. A captured handle is
recorded independently of its mutable GOT global; imported function addresses
therefore retain code as well as ordinary imported calls. Fork resolves these
edges in its own graph. Closing an importer releases that ownership when no
callback lease or active frame retains the importer itself. The engine returns
`EBUSY` for a blocked final close; libc retains its existing generic `dlerror`
behavior. This does not establish complete loader transactions, data-import
ownership, cyclic dependency collection or yielding constructors/teardown.
Dynamic-library hooks now run after owner publication, so constructors can
register keys through the ordinary lease checks. Failure after hook entry
retains code and faults the process image. See the
[constructor contract](guest-callback-lifetimes.md#constructor-registration-and-failure)
and its separate compiled acceptance gate.

`make -C src/aux test-java-keys` builds a C executable, a C++ destructor DSO
and a separate imported-address DSO. Canonical WAST checks all 512 observation
bytes in 130 assertions. The production worker adds its launcher assertion
(131 total). Use `--java-keys=build/aux/java/key-probes` with the offline and
standalone embedding gates; they use the same guest bytes and both DSOs.

The gate covers value isolation, stale/deleted keys, all 128 live keys,
admission rollback, finite and persistent repopulation, self-deletion, NULL
values, ordinary/explicit/initial-thread exits and C++ TLS in destructors.
It checks imported-address retention in both fork namespaces, fork inside a
destructor, two suspended callbacks after concurrent deletion, child repair
before admission/close, and release only after the final callback returns.
Legacy/shared declaration probes separately enforce availability boundaries.

[C++ automatic TLS destructors](guest-cxx-tls.md) now drain before keys.
[Cleanup records](guest-pthread-cleanup.md) precede TLS through v2 finalization.
Deferred cancellation and remaining loader work are open. Atfork callback
ordering and selected child repair are implemented; full libc-state repair is
still open.
These key operations do not establish complete pthread conformance or a JVM.
