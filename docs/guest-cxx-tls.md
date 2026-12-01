# Compiler C++ TLS destruction

Shared-v1 libc provides the compiler ABI functions `__cxa_thread_atexit` and
`__cxa_thread_atexit_impl`, both with signature
`int (void (*)(void *), void *, void *)`. Legacy libc does not export them.
Compile native TLS with the documented shared-v1 flags and matching CRT/provider.
This implements termination registration for initialized compiler TLS. The
[engine TLS loader](guest-tls.md#late-library-admission) separately initializes
late templates. These contracts do not provide a complete C++ runtime.

Clang's actual Wasm output registers nontrivial namespace/function-local
`thread_local` objects through `__cxa_thread_atexit`. The registry is independent
of pthread keys: C++ destructors drain in reverse registration order before
pthread-key destructor iteration. A destructor may construct another TLS object;
its newly registered destructor becomes the next call. This avoids the ordering
and unload shortcomings of implementing C++ cleanup as an ordinary key. See
[LLVM's ABI implementation and rationale](https://llvm.googlesource.com/libcxxabi/+/refs/heads/master/src/cxa_thread_atexit.cpp).

`thread-finalize.c` owns 1,024 fixed process-resident termination records,
shared with cleanup handlers, each 32 bytes in wasm32. Compiler TLS holds
separate cleanup/TLS head indices and a drain flag. Records contain a
non-recycled u64 TID, callback, argument, lease and next index. They never borrow
peer stack/TLS links. Node and lease exhaustion return nonzero (`-1`, `ENOMEM`);
invalid callbacks/DSO identities return `EINVAL`. Success preserves errno.
Admission failure publishes no node and releases any newly acquired lease.
The compiler ABI does not promise recovery by a constructor that ignores that
failure result. Registry mutation uses a short engine scope; no allocation,
blocking call or destructor runs under the registry lock.

Lease acquisition through record publication now uses the shared callback
admission boundary with fork; paired cleanup interests commit together.
The child repairs all callback registries before releasing that boundary.
An already active once initializer uses its kernel fork protection to avoid
blocking nested cleanup on a fork waiting for the initializer itself.
See [callback admission](guest-callback-lifetimes.md#process-atexit-integration).

A claimed node stays occupied and leased until its destructor returns, including
across waits and fork. Claiming removes it from the pending list before calling,
so reentry cannot repeat it. Fork keeps only the calling thread's pending and
active nodes. Before a new lease admission or public `dlclose`, PID repair drops
vanished peer nodes and their copied leases without calling their arguments.
PID and survivor TID are observed inside the mutation scope, after caught
handlers are deferred. Parent interests remain private and unchanged.

The private `waste_kernel.callback_retain_dso_v1` import has signature
`(i32 callback_slot, i32 dso_address) -> i32`. It uses the ordinary callback
identity/live-owner validation and one lease ID to retain both callback code
and the home DSO. A nonzero home address must lie in live library data or the
executable's permanent static module region; stack, heap, TLS and unknown
addresses are not DSO identities. Zero requests no additional home interest.
LLVM places its `__dso_handle` at the start of module data. An unloading/failed
home is refused. Final close checks both retained owners. The existing
allocation-free release, fork copy, checkpoint refusal and exec identity rules
apply unchanged. The shared engine lease record now occupies 16 bytes: ID, code owner, home
owner and lifecycle flags used by scoped exit registrations.

The common libc dispatcher first drains cleanup handlers on explicit exit,
then TLS destructors and pthread keys through
the existing resumable driver phase. Join publication and detached reclamation
follow the complete dispatcher, including blocking destructors. Normal libc
`exit`, including CRT main return and exit from a secondary thread, drains the
calling thread's TLS before process exit registrations and stdio flushing.
Other threads' TLS is abandoned by process exit. `_Exit`, fatal traps/signals,
exec replacement and session stops abandon registrations. These rules do not
change the existing version-1 thread trampoline. TLS objects first constructed
after the TLS phase, such as from a pthread-key or static exit destructor, do
not restart that phase. [Cleanup records](guest-pthread-cleanup.md) now use the shared registry;
deferred cancellation remains separate work.

`make -C src/aux test-java-tls-dtors` compiles a C driver, a C++ executable and
C++ DSO. Canonical WAST checks 140 observation assertions plus six runtime
profile/signature boundaries. The worker adds its launcher assertion (147).
The ordinary success stream is 324 bytes. Tests cover:

- Reverse cross-module order, construction during destruction, exactly-once
  local initialization, nonzero executable/DSO TLS templates and errno/TID.
- Ordinary/explicit/initial-thread exit, two blocked callbacks, detached
  cleanup, retained code, independent home DSO data ownership and capacity reuse.
- Fork during a destructor, child repair before closing vanished peers' DSO,
  private parent ownership, all 1,024 nodes, invalid identity and exhaustion.
- Main return, exit from main/worker, TLS before process exit handlers, immediate
  exit, fatal trap and exec, checking exact output lengths and statuses.
- Loader teardown traps retain their owner and fault the process. A matching
  guest dlclose activation now resumes a waiting destructor and completes close;
  the fixture requires the 654/655 markers and exit zero after its sleep.
  Hooks without a resumable activation retain their unsupported-wait contract.

Initial-thread/normal-exit tests use an imported dependency so main TLS is
prepared before C++ initialization. Loading a new TLS DSO and reading a zero
base is not evidence of initialization. The separate `test-java-late-tls` gate
now loads after peers exist and checks initialization and destructor lifetime.
Use `--java-tls-dtors=build/aux/java/tls-dtor-probes` with the
offline page, direct/Node worker and standalone Blob-worker acceptance gates.
Private C probes separately test home-owner validation and fork/unload lifetime.
