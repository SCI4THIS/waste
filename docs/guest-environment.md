# Guest process environment

`<waste/environment.h>` exposes `waste_environ_location()` for guest modules
that cannot relocate libc's data symbol directly. It returns the address of
the same process-image `environ` pointer used by libc; reading or assigning
through it has the same synchronization requirements as direct `environ`
access. HotSpot's WASTE `os::get_environ` uses this accessor. The compiled
`test-java-zero-environ` probe checks shared identity, replacement, libc API
visibility and fork isolation.

Both libc profiles implement `getenv`, `secure_getenv`, `setenv` and `unsetenv`
over the process image's `environ` vector. Setters copy names and values;
zero overwrite preserves an existing value, while any nonzero overwrite
replaces it. Empty values are valid. Missing-variable removal succeeds.
Empty names and names containing `=` fail with EINVAL; allocation failure
returns ENOMEM without publishing a change. These semantics follow the
[POSIX setenv contract](https://man7.org/linux/man-pages/man3/setenv.3p.html)
and [unsetenv contract](https://man7.org/linux/man-pages/man3/unsetenv.3p.html).
As guest extensions, NULL setter arguments fail with EINVAL, and NULL or
malformed getter names return NULL. Successful calls preserve errno.
`secure_getenv` remains an alias; the guest has no privileged execution mode.
`putenv` publishes borrowed strings; callers must synchronize later edits and
keep the storage alive while the environment uses it.

Shared-v1 serializes API readers and writers with a static normal mutex.
Its mutation scope begins before trylock and ends after unlock, deferring
peers and caught handlers while reading or publishing the vector. Contended
waits run outside the scope. Allocate candidate strings/vectors outside the
lock and retry sizing after reacquisition; another writer may have
changed the count or satisfied a no-overwrite request. Allocation, free,
kernel exec and user callbacks never run under the environment lock.

Copied `name=value` strings are immutable and interned for the image lifetime.
Repeated identical values reuse that storage; unique historical values consume
guest heap until image replacement or teardown. This keeps pointers returned
by getters valid across API replacement/removal, including concurrent readers.
Current pointer vectors are reclaimed after replacement. Applications must
synchronize direct `environ` assignment/traversal and mutation or release of
borrowed entries. Saved vectors can become obsolete after a setter. The
library never frees externally supplied arrays or strings; removal may compact
their pointer array. Unset removes every matching duplicate; replacement
collapses matching duplicates to one entry. These APIs are not signal-safe.

`execv` takes an allocated pointer snapshot under the same lock, releases the
lock, and passes stable strings through the existing `execve` boundary. A
failed exec frees the snapshot and preserves its error. Success discards the
old image heap. This avoids a freed/compacted vector between loading `environ`
and reaching the kernel. Direct `execve` callers still own their argument
storage. Fork clones private environment state. The libc atfork wrapper
repairs the child environment mutex; publication/removal and allocator mutations defer
peer execution so fork cannot snapshot a partially changed vector or free list.
The focused concurrent snapshot probe below checks this path.

The private allocator bootstrap resets environment ownership without touching
the discarded heap. Engine startup then installs its new argv/environment
block before constructors or main; shared live-heap reinitialization remains
rejected. No startup vector is freed as library-owned storage.

## Verification

`make -C src/aux test-java-environment` builds the same installed provider
sources for legacy/shared-v1 and executes canonical WAST. The compiled C/C++
probe has 112 assertions over four workers, copied/stable values, concurrent
publication/removal, duplicate/borrowed vectors, errno, repeated-value heap
reuse, both allocation-failure steps and failed-exec snapshot allocation.
Its one-MiB heap limit permits bounded exhaustion without allocating a large
host workload. A forked child changes its private environment and execs a
staged copy of the executable; the replacement sees the changed values while
the parent keeps its own.

The probe also takes eight snapshots while a peer continuously rotates removal
and reinsertion through 24 keys and replaces a separate value. Each child
checks the vector for duplicates, invalid values, missing immutable entries
and more than one absent rotating key, then allocates, fills, checks and frees
16 differently sized blocks. The parent checks worker progress between forks,
joins the peer and validates its own state. This exercises concurrent vector
compaction/publication and copied allocator state; it does not prove every
libc or loader mutation is safe.
The legacy package fixture adds 27 assertions.

Generated scenarios live in `build/aux/java/environment-probes/`. Use
`--java-environment=build/aux/java/environment-probes` with the offline Bash
and embedding browser gates, or the space-separated form with `embedding.mjs`.
The worker scenarios add their launcher assertion for 113 and 28 respectively.
Standalone consumers compare the same 440 observation bytes with native.

`make -C src/aux test-java-environment-browser` composes the native gate and
actual offline Chromium embedding gate. Both pass with the extended snapshot
probe; Chromium matches all 440 native observation bytes and makes no external
runtime requests.
