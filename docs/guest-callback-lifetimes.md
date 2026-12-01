# Guest callback code lifetime

The shared C engine provides private `waste_kernel.callback_retain_v1` and
`callback_release_v1` imports for libc/JNI registrations that outlive an
ordinary function call. Both have signature `(i32) -> i32`. These imports
own code lifetime. Shared-v1 [pthread keys](guest-pthread-keys.md), process
`atexit` callbacks and [C++ TLS destructors](guest-cxx-tls.md) use these
leases. Dynamic FFI and closures
remain open.

Retain takes a process function-table index and returns a positive lease ID,
or negative errno. It checks the caller's process memory/table identity, the
target's function-reference kind and function index, and ownership by the live
process namespace. Null, out-of-range, non-function and foreign targets fail
with `EINVAL`. The guest boundary requires a shared-v1 application; other
contexts return `ENOSYS`. Raw mismatched scalar signatures fail linking.
Neither operation changes guest errno.

A lease retains the defining module's code lifetime. The ordinary typed
`call_indirect` path still performs invocation and signature checking; the
lease is not a copied call descriptor or permission to use a function after
release. It does not own caller arguments, result buffers or callback context.
Those lifetimes remain requirements of their registering API.

The process image owns a bounded, dynamically grown record pool, currently
`NATIVE_CALLBACK_PIN_MAX=1024`. Each 16-byte record stores an ID, stable code-owner and data-home library
slots (zero for permanent image providers), and lifecycle flags. It stores no engine
pointer that could borrow a parent's graph after fork. Growth occurs only at
admission, outside libc mutation scopes; failed allocation returns `ENOMEM`
without consuming an ID or changing existing records. A full pool returns
`ENOSPC`. Release clears one record without allocating, and is permitted in
the engine's short libc mutation scopes. Retain is prohibited in those scopes.

IDs increase monotonically within a PID and are never reused, even after
physical record reuse or executable-image replacement. Reaching `INT32_MAX`
returns `EAGAIN`. Invalid or already released IDs return `EINVAL`.
Fork privately copies records and the current serial; child release/unload
does not alter the parent. Exec discards the old image's records while retaining
the process serial. This includes both ordinary image transactions and the
compatibility WAST-handler replacement path. Teardown frees the pool without
invoking abandoned callbacks.

A final `dlclose` that would unload a leased module fails with the existing
kernel `EBUSY` policy and preserves its reference count. The current libc
`dlclose` adapter reports a generic -1/EINVAL; the registration APIs themselves
preserve the kernel errno distinction. Releasing a lease does not
implicitly close a library: its owner can retry the final close. Ordinary
multiple-open references can still be closed while another reference retains
the module. Suspended/active guest frames and thread entry routines keep their
existing separate unload guards.

The loader marks a library as unloading before invoking its teardown hook.
Ordinary callback retains, reopen and recursive close are refused while
unloading. Scoped exit registrations have the stage-zero exception described
below so a draining finalizer can register more work for its own home.
The loader reacquires its library record after the hook, since a hook may grow
the metadata by opening another library. Guest dlopen/dlclose activations now
retain explicit transaction state across constructor/destructor waits; see
[dynamic lookup](guest-dynamic-lookup.md). Arbitrary fork/exec inside loader
transactions, complete recovery after interrupted teardown and full concurrent
loader semantics remain open. Function-import and
`GOT.func` ownership now prevents final unload of a provider still referenced
by a live importer, including inherited process bindings.
A hook without a matching resumable guest activation cannot wait. A trap or
terminal hook failure retains its code and propagates through `dlclose`;
process discard skips that failed hook. Guest cancellation of a suspended
loader owner marks its affected library failed and wakes waiters; reclamation
of all retained dependency interests remains open.

## Constructor registration and failure

After instantiation, GOT patching, hook signature validation and thread-context
admission, the loader publishes the namespace entry and stable library slot
before invoking `__wasm_apply_data_relocs` or `__wasm_call_ctors`. Both hooks
must have type `() -> ()`. A constructor can therefore register a callback
using the same live-owner checks as ordinary guest code. It can reopen itself,
resolve its own exports or load another library. Closing an extra reference is
allowed; final close, fork and checkpoint capture are refused during a hook.
A nested load restores its caller's relocation context. Guest `dlopen` returns
the requested library's handle even when its constructor loads another library.
Reference-count overflow is refused without rerunning initialization.

Decode, link, signature and admission errors before publication return an
ordinary load failure. Discarding a partial instance clears its references
from imported tables before freeing code. Trap instances retained by the
ordinary Wasm instantiation API keep their separate live-instance contract.

Once a hook starts, callbacks, allocations and nested loads cannot generally
be rolled back. A trap, resource failure, interruption or explicit exit keeps
the published module and registrations owned until process-image teardown and
propagates the process failure. The first hook error is retained on the image;
new loads, initialization, driver entry, fork and checkpoint cannot resume that
failed image. Failed modules cannot unload, even after their leases are
released, and their incomplete teardown hooks do not run. Nested hook failures
also fail their enclosing hook rather than becoming an ordinary NULL result.

Guest loader transactions preserve the caller, thread, depth and activation
token while a hook waits, then resume the same evaluator frames and dependency
cursor. A hook without such an activation cannot yield, and a nonlocal escape
remains unsupported. Arbitrary Wasm start-function registration, late-loaded
TLS, cyclic dependency collection and complete concurrent loader recovery
remain open. The direct/GOT data-provider lifetime probes and current Java
constructor/unload gates are recorded in [dynamic lookup](guest-dynamic-lookup.md).

`make -C src/aux test-java-constructor-keys` checks actual C/C++ constructors,
key registration, nested/self loads, handle identity and unload protection.
A worker destructor blocks during cleanup and observes its own TLS and errno.
The positive run has 112 observation bytes; four negative runs check exact
pre-failure output and statuses for trap, wait, exit and nested trap. Canonical
WAST has 50 assertions; the page launcher adds one. Use
`--java-constructor-keys=build/aux/java/constructor-key-probes` with the offline,
Node and standalone Blob-worker gates. Private C probes separately check
metadata failure, retained failure state, context restoration, overflow and
all loader allocation failures.

Before freeing a module, unload clears references in the active process's
tables after resolving canonical owners through its fork bindings. Clearing
only entries whose raw owner equals the child clone would leave callable
references to freed code. Registration likewise verifies live namespace
ownership before reading target metadata, so stale mappings cannot cause a
host read through a freed owner.

Checkpoint capture/restore with live callback leases returns unsupported and
preserves the existing checkpoint and registrations. Once all leases are
released, checkpoint restore does not rewind the process ID serial.

`make -C src/aux test-java-callback-pins` runs a compiled C executable and C++
DSO through canonical WAST. Its 78 assertions cover real typed and blocking
calls, multiple leases, unload rejection before callback activation and after
return, mutation-scope release, teardown admission rejection, stale table/lease
IDs, private fork ownership, and exec replacement with monotonic IDs. Child
observations travel through a pipe; cross-fork shared regular-file offsets
remain the separate capability documented in [architecture](architecture.md).
Eight additional assertions check runtime profile rejection and strict import
types. The production worker scenario adds its launcher assertion (87 total).

Use `--java-callback-pins=build/aux/java/callback-pin-probes` with the offline
Chromium and standalone embedding gates. They execute the same guest bytes;
the standalone consumers compare all 304 observation bytes with native output.
Private engine checks cover pool exhaustion, ID exhaustion, checkpoint
boundaries and all allocation failures in admission/growth and fork copying.

## Process atexit integration

Shared libc's plain `atexit` acquires a code lease before publishing a callback
and holds it through invocation, including waits. Removing the entry from the
pending list does not release the lease. The owner-tagged running node survives
until return, when registry removal and lease release commit inside one short
mutation scope; allocation/free and calls remain outside that scope.
Invalid function-table targets fail with EINVAL and pool exhaustion maps to
ENOMEM. Publication failure releases its provisional lease.

A fork child keeps pending callbacks privately and releases running callbacks
belonging to vanished threads without invoking them. It preserves running
callbacks owned by the surviving thread. The compiled `exit-pin-runtime.wast`
probe covers pending inheritance, a peer suspended inside a dlsym callback,
child unload after peer retirement, parent ownership and final unload after
drain. Its 38 assertions pass in native Bash; standalone, Node worker and
offline Chromium agree on all 144 observation bytes. The gate is
`make -C src/aux test-java-exit-browser`; evidence is in
`build/java-process-atexit-{native,command,browser}.log` and the `exitPins`
record of `build/engine/logs/embedding-offline-results.json`.

The DSO CRT's local `atexit` binding instead calls the private libc
`__waste_dso_atexit(callback, &__dso_handle)` registrar. It records the original
typed callback directly, giving both plain and C++ exit registrations the
code/home ownership contract below. The common libc dispatcher also retires
abandoned running registrations on thread exit as described below.

`callback-admission.c` supplies one guest mutex for exit-node allocation,
callback retain/publication, pthread-key creation, and TLS/cleanup termination
registration, including both interests of a paired cleanup. Exit retirement/free
uses the same boundary. It spans no callback; acquisition and allocation occur
outside short mutation scopes. Fork holds it through snapshot and child repair
of all callback registries, then releases it before application callbacks.

An active once initializer already owns kernel fork protection. The private
`waste_kernel.once_owned_v1() -> i32` query returns one for the caller's own
initialization, zero otherwise, or `-ENOSYS` outside a shared application. It
never changes counts and cannot borrow a peer's ownership. Callback admission
returns a stack token recording whether the mutex was acquired or the caller
was already protected. This allows nested once cleanup registration while a
fork owner waits for that initializer to drain; taking the mutex unconditionally
would deadlock. Release consumes the same token without querying changed state.

The staged gate now covers seven windows: C/C++ exit, key creation, TLS
destruction, cleanup, and paired cleanup after its first and second leases.
Fork must enter the real mutex queue before publication is released. The child
keeps process/key registrations, discards pending peer termination records,
and recovers all 1,024 lease slots; the parent independently completes once.
`test-java-callback-fork-schedules-browser` checks 140 canonical assertions and
native/standalone/worker/Chromium parity for seven 72-byte streams. Its staged
unserialized provider fails 31 assertions and exposes orphaned leases. An
additional always-mutex provider must time out in the real nested-once/fork
probe, while production completes under the same deadline. The original
`test-java-exit-fork-schedules*` target names remain aliases for this gate.
Evidence is under `build/aux/java/exit-fork-schedules/` and in
`build/engine/logs/embedding-exit-fork-schedule-browser-results.json`.
Broader libc/loader snapshots remain open.

## Scoped C and C++ exit registrations

The private shared-application imports are:

| Import | Signature | Effect |
| --- | --- | --- |
| `callback_retain_exit_v1` | `(slot: i32, home: i32, finalizing: i32) -> i32` | Retain callback code and optional live module data home, initially unpublished. |
| `callback_publish_exit_v1` | `(id: i32) -> i32` | Commit an exit registration as pending. |
| `callback_claim_exit_v1` | `(id: i32) -> i32` | Mark published pending work running before invocation. |

The finalizing argument accepts only zero or one. Libc supplies one only when
the caller owns its recursive finalization dispatcher. Publication/claiming
change bounded engine metadata without allocating or yielding and commit
inside the same short mutation scope as the corresponding registry change.
Ordinary leases cannot be published or claimed as exit registrations. A second
claim fails. Release uses the existing lease operation after callback return.

A published pending registration may be drained by final close only when its
home is exactly the LLVM module-data base (`__dso_handle`) and the home exports
a valid `__wasm_call_dtors()`. Provisional, running, opaque sub-tag and
hook-less interests still refuse final close with EBUSY. Callback code in a
separate library keeps that provider retained throughout pending and running
work. A running callback also retains its home even if its current guest frame
belongs entirely to the foreign code provider.

During stage-zero teardown, the unloader and an already serialized finalizer
may register reentrant work for that home. This also permits a process
finalizer to finish while another thread's home close waits on its dispatcher.
Unrelated registrars get EBUSY; no new interest is admitted after teardown
advances to dependency release. After the hook returns, the engine verifies
that no code/home lease still refers to the closing image. An incomplete drain
traps and retains the failed image, its table entries and dependencies; later
loads and forks cannot resume the partially finalized process.

`test-java-dso-profile` compiles separate code-provider and home DSOs plus a
root executable through the real target compiler. Canonical WAST has 53
assertions for explicit/automatic draining, foreign plain and C++ callbacks,
reentrant registration, pending/running unload protection, stale lookup and
full 1,024-slot recovery; another 30 assertions cover overlapping process and
home finalization. Another 35 assertions isolate plain-only and C++-only
registrations so a correct lease cannot mask a missing lease in the other
path. Seven boundary assertions check raw contexts and import
types. Another 90 assertions cover nested finalizer thread termination and
cancellation, with a 352-byte observation stream.
`test-java-dso-profile-browser` compares all four streams (204/112/132/352
bytes) in native, standalone, Node worker and offline Chromium execution.
Reports are in `build/aux/java/dso-profile/` and
`build/engine/logs/embedding-exit-scope-browser-results.json`.

This owns callback code and the declared module home, not arbitrary pointers
hidden inside callback arguments. Other DSO producers still need compatible
teardown. Complete failed teardown recovery and deferred retry after EBUSY
remain open.

### Thread termination during static finalization

A nonempty shared-v1 `__cxa_finalize` drain installs the common v2 thread
finalizer if the caller has no private custom dispatcher. Empty drains do not
claim the process binding, and an existing custom v1/v2 binding is left intact.
At common thread-finalizer entry the driver has already discarded the exited
routine's evaluator frames while preserving its C stack arguments and TLS.
Libc can therefore retire every claimed exit node owned by that thread,
release its code/home leases, and drop all recursive dispatch-lock interests
without calling either abandoned callback again. Allocation/free stays outside
short mutation scopes; callback admission still protects retirement against
fork. User cleanup then runs before TLS and key destruction and may drain the
untouched static registrations itself.

The compiled fixture first exits a bare thread from two nested foreign-code
callbacks before any key/TLS/cleanup binding exists. Subsequent cases add a
stack-backed cleanup argument, TLS/key destructors and either explicit exit or
cancellation during a callback wait. The cleanup drains pending plain/home
callbacks; claimed callbacks do not restart. Join results, ordering, successful
final close and complete lease-pool recovery have 90 WAST assertions. The
current native sanitizer runner passes all 352 bytes; the prior provider times
out under the same executable and deadline. Evidence is in
`build/aux/java/exit-termination/report.json`.

This does not make arbitrary private custom dispatchers run libc cleanup, or
support a second thread exit from inside an already running termination
handler. Loader transaction failure recovery, nonlocal escapes and process or
session stops retain their separate contracts.

## Thread cleanup integration

OpenJDK's pinned `threadLocalStorage_posix.cpp` registers a destructor that
restores its thread pointer with `pthread_setspecific`. Key cleanup therefore
must clear a value before invoking its destructor, permit repopulation and run
the specified destructor iterations. The process owns key definitions; each
thread owns values in its libc TLS. Deletion/reuse must never expose an old
generation's values through a new key.

A key's module lease must survive an invocation captured before another thread
deletes the key. The registry must retain that invocation's ownership while
running the callback outside its lock, including when it blocks, reenters key
APIs or repopulates a value. Its final release can use the allocation-free
mutation-safe import above.

Cleanup must also run for explicit `pthread_exit` and ordinary worker return,
including existing version-1 CRT trampolines. Updating only the new CRT would
silently omit cleanup for existing threaded modules. A resumable driver-owned
[thread-finalization phase](guest-thread-finalization.md) now precedes join
publication and stack/TLS reclamation, including initial-thread `pthread_exit`.
Returning from `main`, process exit, exec and fatal/session stops retain their
distinct process-lifetime behavior. The shared-v1 key registry now uses this
path, including destructor iteration and ownership of calls captured before
deletion; see [pthread keys](guest-pthread-keys.md). C++ automatic TLS
destructors now drain before keys, with independent code/home DSO interests;
[Cleanup handlers](guest-pthread-cleanup.md) also retain code until popped
invocations finish; deferred cancellation remains open.
