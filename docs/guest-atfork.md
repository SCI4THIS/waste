# Shared-v1 `pthread_atfork`

Shared-v1 provides `pthread_atfork` and a libc `fork` wrapper. The legacy
profile rejects the declaration at compile time.

Registrations are process-owned and kept in registration order. For each fork,
prepare callbacks run in reverse order. The parent and child callbacks run in
registration order in their respective process. Parent callbacks also run when
the fork import fails. The implementation supports 64 registrations and
returns `EAGAIN` when that table or the callback lease pool is exhausted.

Each non-null callback receives a kernel code lease when registered. The lease
prevents a DSO containing a handler from being unloaded while the registration
is live. Registrations and their leases are inherited by the fork child and
are discarded with the process image at teardown.

Before child callbacks run, libc repairs known private state: its heap, stream,
environment, identity, locale, exit-registry, and atfork callback-registry
mutexes; condition-variable waiter queues and their private coordination lock;
rwlock wait metadata; and callback borrows from vanished threads in the
pthread-key and TLS-finalizer registries. A private mutex held by a
vanished peer is released in the child.
If the calling thread held it, its ownership and recursion depth are preserved.
Vanished waiter counts are cleared even when the private mutex was unlocked
at the snapshot, including after release but before its old peers resumed.
`test-java-condition-fork` forces this boundary with a real contender and checks
child destruction/reuse and unchanged parent wait ownership.
Application mutexes and rwlocks are never changed by this repair.
After prepare handlers, `fork` reacquires the registry mutex and holds it across
the process snapshot. A racing registration therefore finishes before the
snapshot or waits until each process has repaired and released the lock.
Callback code leases are retained inside the same registration lock, so a
child cannot inherit an unregistered lease from a paused registrar. Parent and
child callbacks run after the snapshot lock is released.

Fork refuses an uncommitted loader transaction before capturing evaluator
state. A peer's suspended load/close or an abandoned teardown journal returns
`-1` with `EAGAIN`; an active hook attempting its own fork returns `EDEADLK`.
Parent callbacks still run and both private admission locks are released.
Retry after the loader completes uses the ordinary fork path. Captured plans
without published library slots participate, while another process's loader
work does not bar this fork. Direct engine snapshot APIs retain `EBUSY`.
The import cannot wait for a hook while holding libc callback admission:
that hook can itself need admission to finish. `test-java-loader-fork` checks
compiled constructor/destructor schedules, distinct-peer admission after
refusal, callback order and successful fork/child/reap retries;
`test-java-loader-fork-browser` runs the same bytes offline.

The wrapper also acquires the shared callback-admission mutex before the kernel
snapshot. Exit-node allocation, callback code retain, publication, key creation,
termination registration and completed exit-node retirement/free serialize
against this lock. The parent
releases it even if fork fails. The child repairs it with surviving recursive
ownership, repairs the allocator and all callback registries, frees abandoned peer nodes and
releases it before application child callbacks. Exit finalizer invocation does
not hold this lock, so a callback can fork or wait on another thread's exit
registration without inheriting a provisional lease. An active once initializer
uses its existing engine fork protection instead of acquiring the mutex; this
lets nested initialization finish while a peer fork waits for it. See the
[controlled exit/fork schedules](guest-threads.md#process-exit-registrations).
Seven modes pass 140 canonical assertions, with 31 failures in the staged
unserialized control and a detected once deadlock in an always-mutex control.
Standalone, Node worker and offline Chromium agree with the native 72-byte
observations for each mode.

The same barrier protects provisional environment vectors/strings, copied
domains, account/service records and hostnames through publication and retired
storage free. It also protects FILE creation, synchronous descriptor open/close,
buffer replacement and stream retirement. Per-object mutation scopes still
protect their short metadata updates; blocking I/O holds only a stream lock.
Returned exec environment vectors and borrowed putenv strings have caller
ownership. Fork-child repair therefore cannot inherit an unpublished private
registry allocation from a vanished peer at these admitted boundaries.
`test-java-publication-fork` and `test-java-stdio-publication-fork` verify the
real admission queue, published child state, private parent ownership, exact
heap accounting, allocation refusal/retry and distinct-peer reuse. The stream
gate also verifies descriptor rollback and fopen cancellation cleanup.
Read/write/seek completion uses an engine-published result receipt and a FILE
journal; `test-java-stdio-io-fork` checks completed and unfinished operations,
caller continuation and cancellation races. The composed current-provider
acceptance matrix passes in the [fork audit](java-fork-audit.md).

Unnamed process-private semaphores repair their copied waiter-reference count
on first child use. Each initialized semaphore records its owning process ID in
a reserved ABI word; child repair clears only the copied waiter count and
preserves the semaphore token count. Waiter registration and retirement use
the engine mutation scope, so a fork snapshot cannot capture a partially
changed reference. The native and offline-browser once fixtures fork while a
peer is blocked in `sem_wait`; the child reads and destroys its copy, while the
parent posts to and joins the original waiter.

The finite [fork audit](java-fork-audit.md) now verifies private libc state and
loader ownership at every admitted snapshot under this contract, including
provisional allocations, active callbacks, I/O completion and waiter retirement.
It preserves application lock ownership and does not make application-owned
unsynchronized writes atomic. Caught signal handlers remain synchronous;
attempting a blocking operation, including fork, rejects before snapshot.
General POSIX restrictions on application operations after a multithreaded fork
still apply. Deferred pthread cancellation has its own
[supported subset](guest-pthread-cancellation.md).

The engine snapshots cancellation context from the selected caller after
prepare callbacks, including disabled state, a pending request and committed
termination origin/result. Parent and child own independent copies; requests
on vanished peers do not migrate to the child. The surviving continuation
keeps its logical cancellation-point scope without inheriting kernel wait
records. The 158-assertion `cancellation-fork` companion in
`test-java-dso-profile` checks noninitial callers, prepare-time state changes,
independent delivery, peer exclusion and cleanup/TLS/key completion after a
cleanup handler forks. These WASTE child operations use the reviewed repair
contract above.

The canonical ordering, failed-fork, parent/child and child-repair probe is part
of `make -C src/aux test-java-once`. It has native and offline-browser gates;
the generated browser scenario is `pthread-once-browser.json` under
`build/aux/java/once-probes/`. The child-repair case forks while a peer holds
the standard output stream mutex, then verifies the child can acquire that
mutex while the parent still has the original owner. Another child check forks
while a peer is blocked in `pthread_cond_wait`; the child destroys the copied
condition after clearing waiter nodes that pointed into vanished peer stacks,
while the parent signals its unchanged waiter and joins it. Its child handler
also registers another atfork entry and reports success, verifying the registry
lock has been released before child callbacks run.
The final once/fork case uses an atfork prepare handler to lock `stdout` in the
surviving forking thread. Its child handler unlocks and reacquires that stream,
checking that child repair preserves the recursive ownership depth of a
libc-private mutex held by the caller.

The same child reads an environment value published before fork, calls
`getpwuid(0)`, selects the C locale, allocates/frees heap storage and checks
the first `rand()` value from the copied process state. The parent independently
checks that its first value is unchanged after the child advances its copy.
These operations check that environment, identity, locale, allocator and
process-private random state remain usable after fork. The native once WAST
checks 536 observation bytes, and the compiled once probe passes through native
and Chromium embedding runners via `make -C src/aux test-java-once-browser`.

The same once/fork fixture locks an application mutex in the surviving caller
before fork. The child sees `EBUSY`, can unlock its copied ownership, and exits;
the parent still owns and unlocks its copy. Private child repair therefore does
not reset application mutex ownership. The native WAST still checks 536
observation bytes; the new private-mutex result is folded into an existing
child-status observation in the compiled probe.

The native and offline-browser rwlock fixture also forks with the caller owning
a write lock. The child sees `EBUSY`, releases and reacquires its copied lock,
and destroys that copy; the parent independently sees its original writer
ownership and releases it. Together with the existing recursive-reader case,
this checks copied ownership for both rwlock modes.

`make -C src/aux test-java-cleanup` also registers atfork handlers from the
cleanup provider, verifies `dlclose` is rejected while those callbacks are
leased, then forks and checks the DSO callbacks still run in parent and child.
That scenario has native and offline-browser coverage. The other loader and
libc transitions have their separate gates in the fork audit.

The environment fixture adds eight forks while a peer continuously rotates
`unsetenv`/`setenv` through 24 keys and replaces a separate value. Each child
validates the copied vector and exercises allocation/free with differently
sized blocks; the parent checks peer progress between forks and its own state
after join. `make -C src/aux test-java-environment` passes 112 assertions, and
`test-java-environment-browser` passes with Chromium matching all 440 native
observation bytes. This checks concurrent environment publication/compaction
and copied allocator state; other libc operations and loader transactions
have their owning rules and composed acceptance in the fork audit.
