# Java fork consistency audit

Updated 2026-11-28. Workstream K is complete for the reviewed admitted-snapshot
contract below. Cancellation/resource capabilities and final whole-checkout
acceptance remain separate open requirements. This inventory separates
coherent libc/kernel state from application-owned bytes: a fork does not make
another thread's unsynchronized writes to its own buffers or objects atomic.
The remaining requirement covers libc's internal publication, locks, borrowed
references and loader ownership at every admitted snapshot.

## Finite source inventory

`src/aux/libc/sources.mk` plus `allocator.c` select 61 C translation units.
Clang's shared-v1 AST inventory records 99 file/static variables, including
constant tables and TLS, in `build/aux/java/fork-inventory/globals.json`.
`fork-source-inventory.py` obtains the production flags and source list from
Make, records source hashes in `source-audit.json` alongside that inventory,
and includes the flush-snapshot registry added after the earlier 98-variable
discovery. This is discovery evidence, not a consistency test. The additional
`llvm-math/math.cpp` wrapper uses staged upstream math with `LIBC_ERRNO_MODE=6`
and fixed Wasm floating-point behavior. `java-fork-math-audit` captures the
actual production compile command and emits LLVM IR with those flags. Its 17
constant objects have no mutable ownership. The one writable object is the
upstream `quick_get_round` volatile float initialized to `0x1p-24`: every use
is a direct volatile load, with no write or escaped address. There are no
global constructors, and the only non-intrinsic external declaration is
`__errno_location`, which uses the caller's TLS. The audit rejects a changed
profile, additional writable state, new external facilities, escaped probe
address or dynamic initialization. The receipt and IR are
`build/aux/java/fork-inventory/math-audit.json` and `math.ll`. CRT/bootstrap reset routines run
before thread publication and are outside concurrent mutation admission.

| State owner and mutating entry points | Snapshot/admission/repair rule | Evidence and remaining work |
| --- | --- | --- |
| `allocator.c`: malloc/calloc/realloc/free and aligned allocation; heap links, break and counters | Heap mutex plus engine mutation scope; child repairs private mutex with survivor ownership. | Environment/fork churn and allocation-refusal gates cover usable private heaps. Check provisional allocations owned by vanished peers in each registry below. |
| `stdio-streams.c`: fopen/fdopen/fmemopen/fclose, stream state, setvbuf, fflush, registry pins, I/O-result journals | Registry and state publication use mutation scopes. Blocking I/O retains only the stream lock. Flush snapshots carry TID owners/cursors, with private child retirement of vanished peers' vectors/pins. Fork admission covers stream creation, synchronous descriptor open/close, buffer replacement and retirement. `waste_kernel.io_result_v1` checks and prepares receipt/read-buffer storage before descriptor effects and publishes the signed result and `completed=1` in the same host call; each `FILE` owns an I/O journal that child repair commits when a vanished peer completed or discards when unfinished, while preserving a surviving caller's continuation. | The 50-assertion flush/fork gate and 132-assertion `test-java-stdio-publication-fork` gate pass in native, ASan/UBSan, worker and offline Chromium. `test-java-stdio-io-fork` adds 220 assertions across ten forced schedules (completed read/EOF/EBADF, write EBADF, seek, failed pipe seek, caller fork, unfinished pipe read and cancellation races); the unrepaired control fails all six completed peer-fork schedules. Native ASan/UBSan (`stdio-io-fork-sanitize`), worker and offline Chromium (221 checks including launcher) pass, as do `thread-lifecycle` (4,465 checks in native ASan/UBSan, browser Wasm and Chromium) and `thread-failures` (8,867 checks including `io_result_v1` COW/buffer allocation refusal for read/write/seek). |
| `environment.c`: environ reset/set/unset/putenv and owned strings/vector | Environment mutex plus mutation scope protects publication; fork admission spans candidate/vector allocation, publication and retired-vector free. Interned strings remain stable, and the child repairs its mutex. Returned exec snapshots and putenv strings have explicit caller ownership. | The 112-assertion environment gate and forced candidate/retired-vector/putenv schedules pass. Both setenv allocation points reject with unchanged state/heap and then retry. Clearenv is not an exported API in this profile; it has no additional hidden state. |
| `identity.c`: account/service fixtures, enumeration cursors and hostname publication | Identity mutex plus mutation scope; immutable interned records and TLS result structs. Fork admission spans record/hostname allocation through publication and retired or duplicate storage free. Child mutex repair preserves caller ownership. | Forced passwd/group/service and hostname allocation/retirement schedules verify published fields, member/alias vectors, copied cursors, parent independence, exact child heap ownership and allocation refusal/retry. Account/reentrant compatibility passes. |
| `locale.c`: textdomain selection and intern list | Domain mutex plus mutation scope; fork admission covers copied-domain allocation, publication and duplicate free. Interned names and fixed C.UTF-8 locale data remain immutable. | The forced copied-domain schedule verifies fork queues before snapshot, child/parent selection, heap ownership and allocation refusal/retry. Existing locale/libc-state and once/fork compatibility passes. |
| `exit.c`, `callback-admission.c`: atexit/on_exit/__cxa_atexit/finalize and code/home leases | Callback admission serializes allocation/retain/publication/retirement against fork. Short registry scopes; child repairs private mutexes and running callback ownership. | Seven controlled callback/fork schedules, scoped C/C++ lifetime and cancellation-fork cleanup cover the enumerated paths. |
| `atfork.c`: pthread_atfork and fork wrapper | Freeze handler registry and callback admission across snapshot, preserve survivor recursion, repair then run child callbacks. | Ordering, capacity, failed fork, registration in child handler and DSO callback leases have compiled native/browser gates. |
| `pthread-key.c`: key create/delete/setspecific/destructor dispatch | Short mutation scopes, generation identities and callback admission; child drops vanished-peer borrows, keeps caller values/active destructor. | Key and callback/fork gates cover retained-before-publish, active definition, deleted/inflight borrow, survivor dispatch and first-child-key admission with a full lease pool. The transition review below records retirement and refusal rules. |
| `thread-finalize.c`: cleanup/TLS node admission, claim/drain/retirement | Short mutation scopes and callback admission; child keeps caller nodes and drops vanished-peer leases before public dlclose. | Cleanup, C++ TLS, callback schedules and cancellation-fork cover nested/forked dispatch. |
| `condition.c`: condition wait queues and private coordination lock | Mutation-scoped linked-list updates; child clears vanished stack waiter links and repairs private lock. | `test-java-condition-fork` now forces queued, notified-before-retirement and retired-before-reacquisition snapshots, with a second queued peer, child destruction/reuse and unchanged parent wake/join. Caught-handler fork is rejected by the current synchronous-handler contract before snapshot; it is not an admitted survivor-wait case. |
| `rwlock.c`: reader owners and waiter registry | Mutation-scoped updates and PID repair; application lock ownership stays copied. | Reader/writer fork ownership, vanished waiters and parent isolation have compiled gates. |
| `mutex.c`, `once.c`, `semaphore.c`, pthread objects in `pthread.c` | Application objects retain caller synchronization obligations. Private mutex repair preserves survivor ownership and clears vanished waiters in both locked and unlocked states; once initialization drains before fork; semaphores lazily clear copied waiter counts by PID. | The condition/fork companion exposes the previous unlocked-private-mutex waiter leak with a real contending thread. Once, pthread, semaphore and rwlock gates cover the other recorded transitions; see the review below. |
| `stdlib.c`: rand/srand and temporary-name counter | Shared-v1 uses single atomic state updates. Engine VFS exclusive creation owns temporary-file name admission. Returned names/descriptors are caller-owned. | `test-java-counter-fork`: seven forced schedules, 182 assertions natively and under ASan/UBSan; worker/offline Chromium pass 183. Covers stale rand CAS retry, completed rand/seed/counter publication before return, wrapping counter, competing increments, collision admission and 256 real exclusive-open refusals followed by retry. Lost-update and nonexclusive controls fail the expected schedules. |
| `string.c`, `time.c`, `calendar-text.c`, `termcap.c`, `dlfcn.c`: saved parser/error/calendar/terminal/dlerror results | Mutable result/scratch state is TLS; immutable messages/tables need no repair. | `saved`/`error_text`, `tm_value`, `date_string`, `buf` and `dl_error_set` are the enumerated scratch variables. They use compiler TLS and the existing caller-TLS clone/rebind rule; none is a process registry or borrowed peer result. |
| `termcap.c`: exported BC/UP/PC/ospeed; `unistd.c`: tty_path; `inet.c`: in6addr_any | Compatibility data initialized once; library reads it without internal multiword publication. Applications modifying exported compatibility data own synchronization. | Source review finds only initializers for BC/UP/PC/ospeed, only the static initializer and ttyname return for tty_path, and a const in6addr_any. No hidden library writer or dynamic publication exists. |
| Engine kernel state reached by wrappers | Ordinary host calls finish kernel mutations before returning/yielding. Clone retains inode data, descriptor status and pipe/terminal identity; descriptor tables, pathname metadata and regular/directory wrappers are private. Regular/directory cursors copy across fork (cross-fork shared offsets remain the separate capability recorded in architecture notes). Caller context survives with empty child waits and cleared pending signals. | `java-fork-inventory-audit` assigns all 102 installed function imports to 13 explicit clone rules in `src/engine/test/java-runtime/fork-import-policy.json`, rejecting missing, duplicate or obsolete assignments. The receipt identifies the provider, signatures and engine sources. Existing process/descriptor/wait/signal/credential/resource/mapping gates retain their owned scope; the inventory alone is not acceptance of missing resource classes or libc schedules. |
| Engine loader source capture, validation, linking and TLS preparation | No guest scheduling between internal preparation steps; pre-hook failures restore the journal. | Loader graph/staging refusal sweeps and late-TLS 102-point sweep cover rollback. |
| Engine loader starts, relocation, constructors and dependency waits | Resumable transaction records own modules and dependency interests. Fork refuses before any once barrier or evaluator capture: guest `EAGAIN` for peers' work and `EDEADLK` for the caller's own hook; host snapshots retain `EBUSY`. Captured unpublished plans participate, scoped to their capsule. | Native sanitizer, browser Wasm and offline Chromium pass 4,441 lifecycle checks. Real start, relocation, constructor and dependency suspensions retain their continuation through refusal; fork succeeds after commit. Compiled atfork constructor/refusal/retry passes; the previous engine traps on the same bytes. |
| Engine loader unloading, abandoned teardown and successor close | Fork refuses suspended or ownerless journals before snapshot. An active successor owns its new destructor frames even while abandoned-stage metadata remains. Stable handles, callback/code/home/provider interests and cursors stay unchanged on refusal. | The lifecycle gate includes interrupted dependency teardown, retained callbacks/active calls, ownerless journals, successor waits and repeated cancellation. The compiled destructor schedule verifies atfork parent callbacks, distinct-peer admission after refusal and successful fork after retirement. No provisional close journal is cloned. |
| Engine loaded TLS and committed library graphs | Fork clones caller TLS values and rebinds late arena/module owners; parent state stays private. Exec disposes old image state. | Current 4,297-check lifecycle gate includes late TLS/fork/peer exec; compiled lookup and cycle-fork cases cover committed namespaces. |

The other C translation units contain no additional file/static variables in
the shared-v1 inventory. They still mutate caller-owned data or engine state:
`stdio.c`, `wchar.c`, `wide-format.c`, `credentials.c`, `math.c`, `fenv.c`,
`quad.c`, `integer.c`, `abort.c`, `immediate-exit.c`, `pattern.c`, `misc.c`,
`clock.c`, `termios.c`, `dirent.c`, `netdb.c`, `sched.c`, `process.c`, `spawn.c`,
`signal.c`, `alarm.c`, `sysconf.c`, `mman.c`, `memory-probe.c`, `realpath.c`,
`sys/random.c`, `sys/resource.c`, `sys/select.c`, `sys/poll.c`, `sys/ioctl.c`,
`sys/socket.c`, `sys/uio.c`, `wait.c`, `scalar-call.c` and `thread-info.c`.
`floating.c` contains immutable format descriptors. Pointer/length updates in
caller-owned directory, multibyte, parsing, formatting and spawn-action objects
are not private libc registries. Shared internal allocation uses the allocator
rule above. Unsupported host capabilities must keep their explicit errors.

## Closure evidence

The counter/temp-file schedules and condition/mutex boundary unit now pass.
The transition review below maps the remaining source paths to existing gates.
Composed current-provider acceptance now passes for callback/key/TLS/cleanup,
once/semaphore/rwlock, environment/libc-state and loader/stdio rules. The receipt
is `build/aux/java/fork-current-acceptance/audit-report.json`. Its native matrix
runs loader/fork, flush ownership, registry and stream publication, I/O-result
journals, callback admission and controlled condition/rwlock schedules through
both native runners: 16 successful runs, including each script's negative
controls. The matching production worker and actual offline Chromium matrix
passes 16 runs, 910 checks in each browser runtime. Before/after fingerprints
agree across both matrices and still match all 934 recorded source/artifact
inputs. The additional counter, condition/private-mutex and semaphore schedule
receipts above retain their native/sanitizer/worker/Chromium scope.

The compiled registry fixture batch passes 1,562 canonical assertion executions
in each native runner, plus the expected recursive-once timeout control. It
includes both memory profiles, environment churn, TLS scratch, keys, C++ TLS
destructors, cleanup, once, rwlocks and semaphores. Standalone API, Node worker
and actual offline embedding execution preserve the native byte streams;
`registry-browser-results.json` retains the browser results separately from the
global test log. See `build/java-fork-registry-{probes,probes-sanitize,command,
chromium}.log` and `build/aux/java/fork-registry-probes{,-sanitize}/report.json`.
K's source inventory has no unexplained private-state publication or ownership
gap under the admitted contract. This does not make unsupported caught-handler
fork resumable, add cross-fork shared regular-file cursors, implement the
remaining cancellation APIs or close final acceptance of the whole checkout.

Refreshing these gates exposed two stale fixtures, now corrected. The semaphore
instrumentation used the newly assigned PID word and a nonunique source marker;
its gates now occupy only unused reserved words 1/2, with a scoped post marker.
The positive 69-assertion and late-wake negative control pass natively and with
sanitizers; worker/Chromium pass 70 checks. The key fixture closed its explicit
provider handle, then its last static importer, and attempted to reuse the
retired destructor address. It now reopens the provider for the next independent
case. Canonical assertions distinguish successful explicit-handle close while
an import edge keeps code live from invalid use of that old handle after the
last importer closes. All 134 key assertions pass without the former pipe hang.

## Counter and waiter boundary evidence (2026-11-28)

`counter-fork-schedules.py` stages only the stdlib object and test controls;
installed providers retain their production algorithm. Seven schedules force
fork while rand has a stale loaded state, after rand's successful CAS, after a
seed store, after a temporary-counter increment, across unsigned wraparound,
after choosing an occupied pathname, and before a competing increment. Each
child advances its private copy, and the parent checks its own subsequent
sequence/name and the suspended operation's return. Collision checks retain
the original inode, contents and mode, check the new file's mode, position and
close-on-exec flag, and reject invalid patterns without modification. A private
hook resets the counter before each attempt to force 256 real O_EXCL failures
against one existing inode without exhausting the bounded VFS pathname table;
the observer checks the exact attempt count, unchanged descriptor count and
successful retry after releasing the hook. This is bounded-retry evidence,
not a claim of 256 simultaneously created files. Dropping rand's CAS retry or
splitting the increment loses updates in modes 0 and 6 (six assertions);
removing O_EXCL fails all seven modes (45 assertions).

`condition-fork-schedules.py` keeps two real waiters at controlled publication,
notification and retirement boundaries. Child repair drops the vanished peer
stack links before condition destruction/reuse; the parent keeps its queue and
both threads return with the mutex reacquired. An additional real mutex
contender registers its waiter reference and pauses before acquisition. The
caller unlocks and forks with the mutex free and the reference still live.
A staged wrapper invokes the actual private repair helper on that test object;
the child must have zero waiters and be destroyable, while the parent retains
one waiter until its peer resumes. Application mutexes are not automatically
repaired. The former helper returned early for an unlocked mutex, leaving that
copied reference; it now clears references in that state too. The condition
control retains peer nodes (four failed assertions), and restoring the former
mutex repair fails six assertions. All three positive schedules pass 108
assertions natively and with ASan/UBSan, and 109 checks in the worker and actual
offline Chromium. Reports and source/artifact hashes are under
`build/aux/java/{counter-fork,condition-fork}{,-sanitize}/report.json`;
browser logs are `build/java-fork-{counter,condition}-{worker,chromium}.log`.
The production once/fork and contended C/C++ mutex compatibility gates also
pass after the repair; the finite inventory remains 61 C sources, 99 variables
and 102 host imports.

## Registry transition review

- Key creation holds callback admission through retain, finite-slot/generation
  checks and publication, rolling back its pin on refusal. Delete marks a
  definition inactive under the same mutation-scoped registry lock used by
  dispatch. Inflight calls retain their definition/pin; claim clears the TLS
  value before invoking a destructor, and return retires the borrow under the
  lock. Child repair drops peer borrows, retains the caller's active borrow and
  releases inactive definitions before the child's first new lease admission.
  The key fixture covers self-delete, iteration bounds, stale IDs, capacity,
  fork during foreign destructor borrows and first-child-key admission; the
  seven callback/fork schedules cover retain-before-publication.
- Cleanup and C++ TLS records use the fixed process-owned array. Admission
  covers both code/home retains, slot/token refusal and publication. Short
  scopes unlink/claim records before invocation and retire pins after return;
  callbacks run outside both registry lock and admission. Manual cleanup pops
  move to the caller's running list before invoking user code, so nested exit
  can retire abandoned calls. Child repair releases only peer-owned records,
  without following their stack arguments, and preserves the caller's pending
  and active work. Cleanup/TLS, callback/fork, cancellation-fork and scoped DSO
  lifetime fixtures own these transitions; no new provisional heap node exists.
- Once publishes its engine initializer admission, control state and cleanup
  ownership in one mutation scope. Commit or abort clears that ownership and
  ends admission in the same scope. Fork drains admitted initializers; nested
  owners may finish, unrelated entrants park, and self-fork refuses. Before
  admission, a cleanup record follows the termination-record rule. The once
  fixture forces initializer exit/retry, nested initialization during fork,
  new admission after fork and paired initializer-code lease cleanup.
- Semaphore token/reference changes are atomic, with mutation scopes spanning
  registration, final combined consumption/retirement and post/wake. PID repair
  removes peer references but retains the copied token count. Init/destroy
  require application lifetime synchronization; public checks reject dead,
  process-shared, overflowing or invalid objects/deadlines. The semaphore
  schedule gate covers publication-before-enrollment and last-reference
  lifetime, while once/fork checks child destruction and independent parent
  post/join. Mutex recursive overflow, timed admission and application ownership
  remain covered by their compiled fixtures; the unlocked private repair edge
  above is an additional rule, not a reset of application objects.
- Rwlock reader ownership and queued/granted wait records live in fixed process
  arrays. Their mutation scopes include reservation, grant publication,
  timeout arbitration and retirement; child PID repair drops peer waits and
  unclaimed read slots while preserving copied application ownership. Existing
  writer/reader fork and lost-grant schedules own this contract.
- `pthread.c` has no hidden process registry: thread lifecycle, finalizer,
  cancellation and signal state live in the engine rules assigned by the host
  import inventory. Attribute objects, wait outputs and returned vectors have
  caller ownership. No wrapper owns a provisional heap allocation across fork.
- Caught handlers are currently synchronous. `exec_invoke_managed` in
  `src/engine/op/execute.c` rejects an attempted yield with `EXEC_ERROR_UNSUPPORTED`
  ("blocking operations in signal handlers are unsupported"). Compiled fork
  from a caught handler therefore does not admit a snapshot or preserve a
  caller condition/semaphore/mutex wait. A raw kernel clone used to test signal
  mask inheritance is not evidence for that compiled path. If resumable caught
  handlers are introduced, survivor waiter retirement must be reviewed before
  admitting their fork; the current all-peer condition/semaphore repair depends
  on this existing limit.

The provisional-registry repair uses the same admission helper as callbacks,
including its existing once-owner bypass; no registry mutex spans allocation.
`test-java-publication-fork` stages nine schedules: candidate and retired
environment storage, putenv vectors, copied domains, passwd/group/service
records, and provisional/retired hostnames. The worker pauses at each real
boundary and a distinct fork thread must enter the admission mutex queue
before release. Child observations check values, cursors and exact live guest
heap bytes against the completed parent; another peer proves admission can be
reacquired. The 180 canonical assertions pass natively with ASan/UBSan and in
the production worker/offline Chromium (181 with the launcher). Removing only
the new admission guards fails all nine schedules, with 29 failed assertions.
The receipt is `build/aux/java/publication-fork/report.json`.

`test-java-stdio-publication-fork` uses the same staged harness for memory
streams, fdopen, fopen's provisional descriptor, buffer allocation/replacement
and close after unpublication. Both allocation points in fopen must return
their storage and descriptor, and retry must succeed. Pending entry
cancellation and a request after raw open both join as PTHREAD_CANCELED with
no heap/descriptor leak. Its 132 assertions pass with native sanitizers and
133 with the launcher in the worker/offline browser; the guard-free control
fails 20 assertions across all six schedules. Receipts identify source,
provider/object, observer and runner hashes under
`build/aux/java/stdio-publication-fork{,-sanitize}/`. Ordinary environment,
account, locale/libc-state, stdio, once and cleanup compatibility also passes.

`test-java-stdio-io-fork` closes the I/O-result completion boundary using
`waste_kernel.io_result_v1` and per-`FILE` I/O journals without holding fork
admission over blocked reads or writes. The ten forced schedules cover
completed read, EOF and EBADF, write EBADF, regular seek, failed pipe seek
(ESPIPE), caller fork, unfinished pipe read before descriptor I/O, completed
read with cancellation and unfinished pipe read with cancellation. Its 220
canonical assertions pass natively, under ASan/UBSan
(`build/aux/java/stdio-io-fork-sanitize/report.json`), in the production
worker and offline Chromium (221 checks with launcher); the unrepaired
control fails all six completed peer-fork schedules. Private
`thread-lifecycle` (4,465 checks in native ASan/UBSan, browser Wasm and
offline Chromium) and `thread-failures` (8,867 checks including single- and
cross-page `io_result_v1` COW and buffer allocation refusals for read, write
and seek) pass, as do `libc`/`system-libc` under `wasm-sanitize` and
`stdio-probes`.

Loader refusal/retry is reproducible with `test-java-loader-fork` and
`test-java-loader-fork-browser`. The 42-assertion compiled observer checks
constructor and destructor hooks: the owner's fork returns `EDEADLK`, a peer's
fork returns `EAGAIN`, prepare and parent callbacks run on each refusal, a
distinct thread acquires callback admission, and registration/retry/child
repair/reaping succeed. The worker and offline Chromium add the launcher
assertion. `build/aux/java/loader-fork/report.json` identifies engine sources,
provider, guest bytes and native runner; logs use
`build/java-fork-loader-*.log`. The allocation sweep passes 8,629 checks.
Waiting in fork is avoided because libc already holds callback admission,
which a suspended hook can need to finish. This is an explicit admission
contract; another thread's uncommitted transaction is never copied.

`java-fork-inventory-audit` combines the source/static and math checks above
with the installed host-import assignment. The 13 families cover mutation/once, credentials,
terminals, files/descriptors, processes, signals/readiness, memory, clocks/
entropy/limits, callbacks, thread/wait lifecycle, loader, scalar continuations
and bootstrap. Each imported signature has exactly one explicit clone rule;
unsupported wrappers that never import a host capability cannot add hidden
host state. The artifact-specific receipt is
`build/aux/java/fork-inventory/host-import-audit.json`. The source audit also
corrects the earlier blanket claim that all OFDs remain shared: regular and
directory wrappers rebase into copied pathname metadata and retain shared
status flags and inode content, while their cursors currently copy. The
existing same-process dup/offset gate does not prove cross-fork cursor sharing.
