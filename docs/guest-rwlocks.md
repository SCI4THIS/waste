# Shared-v1 read/write locks

Shared-v1 libc implements process-private pthread read/write locks: static and
explicit initialization, destruction, read/write acquisition, try and timed
variants, unlock, and process-sharing attributes. `pthread_rwlock_t` occupies
32 bytes with eight-byte alignment. `PTHREAD_RWLOCK_INITIALIZER` is all zero.
Legacy declarations stay unavailable. Process-shared attributes return
`ENOTSUP`; the nonstandard `pthread_rwlockattr_setkind_np` stays unavailable.

One writer excludes every other owner. Multiple readers run concurrently, and
each thread may acquire recursive reads which require matching unlocks. New
admissions follow a FIFO queue; contiguous readers at its front are granted
together. A newly arriving reader cannot bypass an earlier writer. A reader
already holding the lock can recurse despite a waiting writer, because blocking
that recursion could prevent release of its earlier claim. Progress assumes
owners eventually release all their claims. Neither writers nor readers can
overtake an already queued incompatible waiter.

Blocking write recursion, read-to-write upgrades and read acquisition while
owning the writer return `EDEADLK`. Their try variants return `EBUSY`. Unlock by
a non-owner returns `EPERM`. These defensive errors cover uses for which POSIX
does not guarantee successful operation. Destroy returns `EBUSY` for owners or
outstanding wait operations, and `EINVAL` after destruction. Initialization or
copying a live object is outside the API contract. Callers must retain its
storage through every owner and wait operation.

Timed operations use absolute `CLOCK_REALTIME` deadlines. Immediate acquisition
does not inspect deadline contents; a blocked operation validates nanoseconds
and representable nanosecond conversion before enqueuing. Negative absolute
seconds represent an expired deadline. A short registry scope arbitrates
notification and timeout: a grant which claims the node before its removal
wins, including after a raw wait reports timeout. Once removal wins, later
unlock cannot revive that old acquisition. Pthread errors are returned directly
without changing errno. Caught signal interruptions retry with the original
deadline; the API never returns `EINTR`. These locks are not asynchronous-signal
safe. Shared-v1 blocking read/write acquisition and timed acquisition are
deferred cancellation points. Cleanup removes the waiter or reverses a grant
that raced cancellation, then admits the next eligible waiter. Try operations
and immediate acquisitions do not enter the cancellation path. The canonical
rwlock runtime suite checks cancellation of a blocked writer and reader,
cleanup execution, `PTHREAD_CANCELED`, queue retirement, preserved ownership,
and subsequent acquisition in native and offline Blob-worker runs.

The API and recursive-read/timeout requirements are described in the
[POSIX read-lock reference](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_rwlock_rdlock.html)
and [OpenBSD's read/write lock manual](https://man.openbsd.org/pthread_rwlock_rdlock.3).
WASTE's queue and bounded storage are repository-owned implementations.

## Storage, handoff and fork

An image-owned guard and short engine mutation scopes protect metadata. No
allocation, callback, descriptor operation or blocking import executes while
the guard is held. The process registry has 1,024 sixteen-byte read-owner
records and 64 thirty-two-byte waiter records (18 KiB total). Ownership uses
non-recycled u64 TIDs, object addresses and read depths. A thread can wait on
one lock at a time, matching the engine's 64-thread process bound. Reader slots
are reserved before enqueue, so handoff cannot fail midway through publication.
Distinct read ownership and total recursive read count have explicit bounds;
exhaustion returns `EAGAIN` without publishing an additional claim. Write
ownership resides in the lock and needs no read-owner record. Released records
are reusable and counters do not wrap.

Queue links and wait words are process-resident indices/data. They never borrow
a peer stack or TLS region. The notifier removes a node, installs ownership,
publishes a durable per-node grant and wakes its word in one scope. The granted
thread retires its wait record before returning. Destruction remains busy
through this interval and through the granted ownership. Error retirement is
the final access to the old object, allowing destruction/reuse before that
call's final return. A timeout at the queue head also admits compatible readers
behind it while existing readers still hold their claims.

After fork, lazy repair under the registry guard removes vanished peers' wait
operations and unclaimed reader reservations. It preserves held application
locks, including a grant made before its peer resumed: ownership cannot be
silently transferred to the surviving thread. The surviving caller retains
its own recursive read depth and writer ownership. The native and browser
fixtures fork with the caller holding read and write locks; each child verifies
the copied lock remains owned, then releases and reacquires its private copy
while the parent's ownership remains intact. Child repair and parent records
remain private.
Locks held by exited or vanished threads retain those claims; this is not a
robust-lock recovery facility. General `pthread_atfork` handlers remain open.

## Verification

`make -C src/aux test-java-rwlock` installs both providers and runs public C/C++
observations against the production library, including FIFO writer progress,
concurrent reader batches, recursion, wrong-owner errors, real/expired/invalid
deadlines, cancellation cleanup, fork repair and reader-pool exhaustion/recovery.
The suite passes 271 WAST assertions; assertions live in
`src/vfs/root/test/system/java-runtime/pthread-rwlock-runtime.wast`. Run
`make -C src/aux test-java-rwlock-browser` to package the same observations and
verify their 1,076-byte output through the offline embedding page's Blob worker.

The target also stages instrumented providers under
`build/aux/java/rwlock-schedules`; production sources and installed providers
receive no instrumentation. Word handshakes pause before kernel enrollment,
after raw timeout and after queue retirement. They force early grants,
grant/timeout arbitration, destruction/reuse before an old return, a timed-out
writer admitting queued readers, and fork with a grant still awaiting its peer.
The negative provider deliberately omits grant publication when wake finds no
kernel waiter; the same corpus must detect it.

Use `--java-rwlocks=build/aux/java/rwlock-probes` and
`--java-rwlock-schedules=build/aux/java/rwlock-schedules` with the offline Bash,
standalone Node and actual Blob-worker consumers. They execute the same guest
bytes; standalone consumers also compare complete observation output with native.
