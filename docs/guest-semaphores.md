# Guest semaphores

The shared-v1 libc provides unnamed, process-private `sem_init`, `sem_destroy`,
`sem_post`, `sem_wait`, `sem_trywait`, `sem_timedwait` and `sem_getvalue`.
These calls return zero on success and preserve errno; errors return -1 and set
the calling thread's errno. They do not use pthread's direct error-number convention.
Legacy-profile calls and named operations (`sem_open`, `sem_close`, `sem_unlink`)
are compile-time unavailable. Nonzero `pshared` returns `ENOTSUP` before changing
the object. This does not enable process-shared semaphore objects.

`sem_t` has size 32 and alignment eight. Its first 64-bit word contains the
available token count in the low 32 bits and active slow-wait references in the
high 32 bits; three 64-bit reserved words are initialized to zero. The low word's
high bit marks a destroyed object, leaving `SEM_VALUE_MAX=2147483647` tokens.
The layout is part of shared-v1, not a native host semaphore ABI. Do not copy
live objects or initialize them again while operations remain active.

Posting publishes a token with release ordering; a successful wait consumes
one with acquire ordering. Waiters register before their engine compare/enqueue
and retry the token predicate after successful or spurious wakes. A post before
kernel enrollment remains observable through the changed token word. Posting
at the token bound fails with `EOVERFLOW` without changing the count.
An empty `sem_trywait` fails with `EAGAIN`. `sem_getvalue` reports a nonnegative
snapshot of available tokens, including zero when waiters are blocked.

`sem_timedwait` uses an absolute `CLOCK_REALTIME` deadline. If a token is
immediately available it succeeds even with an expired deadline, and this
implementation skips deadline validation on that path. Otherwise invalid
nanoseconds or a null deadline return `EINVAL`; nanosecond conversion overflow
returns `EOVERFLOW`. Negative seconds describe an already expired deadline.
Timeout returns `ETIMEDOUT`. Caught signals run before a blocking wait returns
`EINTR`, including when the action has `SA_RESTART`; callers such as OpenJDK
retry explicitly against the original absolute deadline. Missing clock services
return `ENOSYS`. Object storage must remain accessible
throughout an active operation; unmapping a semaphore while a waiter still
retains it is invalid.

Slow waits retain a reference through their final token/reference update, or
through their error-path reference release. Destruction with active references
fails with `EBUSY`. The last consumer may then destroy and unmap the object
before its supplying `sem_post` has returned. The poster captures its waiter
count as part of token publication and never reads the object again. A short
engine mutation scope defers same-process peers and caught handlers through
the corresponding wake's address validation. After releasing that scope, the
poster performs no further object access. Posting takes no mutex, allocates
nothing and calls no guest callback; it is usable from caught signal handlers.
The scope still permits host pumping, cancellation and other-process progress.

`sysconf(_SC_SEM_VALUE_MAX)` reports the token bound in shared-v1.
`sysconf(_SC_SEM_NSEMS_MAX)` returns an indeterminate limit (-1 with unchanged
errno): unnamed objects use guest-owned storage rather than an engine object
table. Legacy queries remain unsupported. Deferred pthread cancellation and
cleanup integration remain open; whole-session cancellation is a host
interruption and does not fabricate an API result. No realtime scheduling-class
or strict FIFO admission guarantee is claimed.

The pinned OpenJDK's
`submodules/jdk21u/src/hotspot/os/posix/semaphore_posix.cpp` uses these unnamed
operations and explicitly retries `EINTR`. The POSIX requirements are described
by the [Open Group timed wait contract](https://pubs.opengroup.org/onlinepubs/9799919799/functions/sem_timedwait.html)
and [post contract](https://pubs.opengroup.org/onlinepubs/9799919799/functions/sem_post.html).
The last-consumer/poster lifetime constraint is also explained in
[glibc's semaphore design comments](https://github.com/bminor/glibc/blob/master/nptl/sem_waitcommon.c).
The WASTE implementation is authored here and uses engine continuations and
mutation scopes rather than native futexes or host exception cleanup.

`make -C src/aux test-java-semaphores` installs both libc profiles, compiles a C
executable and C++ DSO, and executes 161 canonical WAST assertions. It covers
ABI/limits, return/errno behavior, immediate and expired deadlines, true elapsed
timeouts, overflow rollback, busy destruction, four workers and 64 ordered
handoffs, TLS errno, and posting from a real alarm handler.

The same target stages instrumented provider copies under
`build/aux/java/semaphore-schedules/` and runs 69 additional canonical assertions.
Their four forced schedules cover posting before enrollment, immediate
consumption with an expired deadline, timeout reference release and a spurious
wake without a token. A fifth case holds a poster after scope release while the
last consumer destroys and unmaps its semaphore, then allows the poster to
return. A negative provider deliberately delays wake until after that unmap:
the command traps (status 127), and exactly three canonical assertions fail.
Production providers never interpret the reserved instrumentation words.

The browser scenarios add one launcher assertion each (162 and 70).
Use `--java-semaphores=build/aux/java/semaphore-probes` and
`--java-semaphore-schedules=build/aux/java/semaphore-schedules` with the offline
Chromium and standalone embedding gates to execute the identical guest bytes.
