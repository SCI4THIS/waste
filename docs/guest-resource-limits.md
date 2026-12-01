# Guest resource limits

`getrlimit`/`setrlimit` now query and update the selected process kernel.
There is no image-local compatibility table. `rlim_t` is unsigned 64-bit,
`RLIM_INFINITY` is UINT64_MAX, and struct layout remains two eight-byte fields.
The versioned `waste_kernel.getrlimit_v1` and `setrlimit_v1` imports accept a
resource selector and guest address, return zero or negative errno and transfer
a 16-byte little-endian pair. See the
[wire header](../src/vfs/usr/include/waste/abi/resource.h).

The enforced classes are `RLIMIT_NOFILE`, `RLIMIT_NPROC`, `RLIMIT_STACK`,
`RLIMIT_FSIZE`, `RLIMIT_DATA`, `RLIMIT_AS`, `RLIMIT_RSS`, and `RLIMIT_CORE`.
`RLIMIT_STACK` starts at `RLIM_INFINITY`; lowering its soft limit rejects a
future guest thread whose requested C stack size exceeds that limit with
`EAGAIN`, before reserving stack/TLS pages or publishing a thread. The limit
is process-owned, shared by threads, copied by fork, and retained by exec.
Existing stacks are not revoked when the limit is lowered. It does not account
for guard pages or TLS; the session memory budget continues to bound those
reservations.

`RLIMIT_FSIZE` also starts at infinity. Writes that would grow a regular file
past the soft bound write only the prefix that fits, queue `SIGXFSZ`, and fail
with `EFBIG` once no bytes fit. `ftruncate` and `fallocate` reject growth beyond
the bound with `EFBIG` and queue the same signal. A lower limit does not shrink
existing files; writes confined to their current size remain allowed. The
limit is shared by threads, copied by fork, and retained by exec.

`RLIMIT_DATA`, `RLIMIT_AS`, and `RLIMIT_RSS` also start at `RLIM_INFINITY`,
are shared by threads, copied by fork, and retained by exec (with failed exec
preserving the caller's limits):
- `RLIMIT_DATA` bounds linear data/heap pages (`memory->linear_pages * 65536`);
  `memory.grow`, `sbrk`, and `mmap(..., MAP_ANON)` when linear-backed fail
  cleanly without growing past the current soft bound.
- `RLIMIT_AS` bounds virtual mapped pages plus guard pages across `mmap`
  (including `MAP_FIXED` delta calculation before tearing down overlapping
  mappings), `memory.grow`, DSO library mappings, and `pthread_create` thread
  stack/TLS/guard reservations (`EAGAIN` before thread publication; `munmap`
  reclaims address-space headroom).
- `RLIMIT_RSS` bounds resident pages across non-zero `memory.write`/`memory.fill`
  or `prepare_write` page-ins (`MAP_PRIVATE` vs `MAP_SHARED` backing faults),
  transactional mmap-backing commits, and linear-memory zero-fill/write traps
  with `"resident set size limit exceeded"`.

`RLIMIT_CORE` starts at `(0, 0)`. Setting `(0, 0)` succeeds; any attempt to
raise `rlim_cur` or `rlim_max` above zero returns `EPERM` even for guest root,
reflecting that WASTE never generates host/guest core dump files.

`RLIMIT_CPU` returns `-1`/`ENOSYS` (together with `getrusage` -> `ENOSYS`) so
guests receive an explicit unsupported error rather than fabricated host CPU
usage or termination metrics.

`RLIMIT_NOFILE`'s soft limit is one greater than
the greatest descriptor that new allocation may use, and its hard limit bounds
soft-limit changes. Both initially equal `POSIX_KERNEL_FD_MAX` (256). Zero is a
valid soft/hard limit. The complete pair is validated before publication:
current above maximum fails EINVAL, raising the hard limit without effective
UID zero fails EPERM, and exceeding the physical table fails EPERM even for
guest root. Success preserves errno. Threads observe one pair; fork receives
a private copy and exec retains it. Failed exec preparation preserves the
caller's limits.

Open, directory/null/shared-memory descriptors, dup and pipe allocation use the
soft bound. A pipe needs two slots before creating either endpoint; failure
preserves the caller's array. Exhaustion returns EMFILE. A creation request
rejected for descriptor exhaustion creates no regular path or shared-memory
object. F_DUPFD/F_DUPFD_CLOEXEC reject a minimum at/above the soft limit with
EINVAL. Dup2 rejects a new target at/above it with EBADF before closing that
target. A same-descriptor dup2 is a no-op, including on an existing descriptor
above a subsequently reduced bound. Reducing a limit does not revoke existing
descriptors: they remain readable/writable/closeable. Host attachment of initial
stream capabilities is a separate trusted bootstrap operation.

Both public libc and retained `env.getdtablesize` query the live soft limit,
as does `sysconf(_SC_OPEN_MAX)`. The private `setdtablesize` spelling now changes
the soft limit while preserving the hard limit and returns the new bound;
its scalar `setdtablesize_v1(i64)` import performs that change in one kernel
operation, without a read/modify/write race against another thread's hard-limit
update. It no longer reports success for an unenforced request.

`RLIMIT_CPU` returns `ENOSYS` without fabricating CPU time; unknown selectors
return `EINVAL`. Unsupported/invalid selectors do not access caller memory.
Supported queries validate and prepare the entire output range before copying,
so pointer/COW-preparation failures leave output untouched. Setters read the
full input before changing state. Libc maps failures to -1/errno. These are
guest limits, independent of the host process and the session's separately
enforced memory, thread, process and filesystem budgets. The optional aggregate
resident-page budget can be inspected through the
[memory budget snapshot](guest-memory-budgets.md); unaccounted sessions are
reported explicitly and are not assigned a fabricated limit.

## Live task limits

`RLIMIT_NPROC` uses the same versioned query/set ABI and unsigned pair. Its
process-owned soft/hard limits initially equal `RLIM_INFINITY`. The soft bound
counts live guest threads across all processes with the caller's real UID in
one session, including the creating thread. Each process's own pair decides its
admission; it is not a shared per-UID setting. Fork copies the pair, threads share
it and exec retains it. Failed exec preparation leaves it unchanged.

At or above the soft bound, fork returns -1/EAGAIN and pthread creation returns
EAGAIN without changing errno or the output handle. Denial precedes PID/thread
publication, and fork checks before suspending for evaluator capture. Admission
and publication do not schedule guest peers, so concurrent creators cannot use
the same remaining slot. Unpublished threads undergoing TLS initialization
already consume a slot. Completed joinable records and zombie processes do not
count; their retained storage still consumes the separate session budgets.

Reducing a limit leaves existing tasks running. Changing real credentials
changes the UID group used for later admission; counting scans the current
process/thread records rather than retaining a stale credential charge. Real
UID zero is exempt from this guest task limit. Raising the hard limit still
requires effective UID zero; unprivileged callers may lower it or change the
soft limit within it. Infinity is a valid maximum even when session capacities
are smaller. Process slots, retained thread records and session memory quotas
remain independently enforced, including for guest root.

This is a session-local Linux-style task interpretation of the resource class,
following the [Linux man-pages contract](https://man7.org/linux/man-pages/man2/getrlimit.2.html).
It does not expose host UID accounting or Linux capabilities. Other resource
classes and overall pthread/POSIX conformance retain their separate gates.

`test-java-zero-tasks` compiles shared-v1 C++ with the actual configured HotSpot
flags and a C caller against legacy libc. Canonical WAST checks root exemption,
same-UID fork/pthread contention, unchanged failed output/errno, completed and
zombie task release, inherited/private tuples, failed/successful exec, live
lowering, privilege and pointer errors. Select the generated `zero/tasks-probes`
artifacts with `--java-zero-tasks` in browser and standalone consumers. Private
kernel/lifecycle checks additionally cover different UIDs, invalid owners,
pre-allocation denial, monotonically retained IDs and clone isolation.

`make -C src/aux test-java-resource-limits` installs both providers and runs
compiled C/C++ plus legacy WAST probes. Four workers update/read complete
tuples, observe live queries and exercise privilege rejection. Current totals
are 162 compiled assertions (`pthread-rlimit-runtime.wast`, 163 in browser
worker/Chromium sessions) and 64 legacy `resource-limits.wast` assertions (plus
2 `time-resource.wast` assertions; 67 combined in legacy browser sessions).
The observer also captures descriptor admission, `RLIMIT_STACK` rejection of an
oversized future thread stack without publishing its handle, `RLIMIT_CORE` `(0,
0)` / `EPERM`, `RLIMIT_CPU` -> `ENOSYS`, `RLIMIT_DATA` (`sbrk`/`mmap`),
`RLIMIT_AS` (`mmap`/`MAP_FIXED`/`pthread_create -> EAGAIN`/`munmap`),
`RLIMIT_RSS` (`MAP_PRIVATE` vs `MAP_SHARED`), pointer/error boundaries, unsigned
infinity, failed creation side effects and fork/exec inheritance under root and
reduced credentials. Native `make -C src/cli-rt posix-kernel` passes 812 kernel
checks and `make -C src/cli-rt embedding-resource-check` passes 106 checks under
ASan/UBSan. Actual browser gates accept
`--java-resource-limits=build/aux/java/rlimit-probes`;
`embedding.mjs` uses a space-separated directory argument for output parity.
The native ASan/UBSan thread-lifecycle gate also confirms fork copies the stack
limit into a private child tuple; changing the child's soft limit leaves the
parent unchanged.
The same installed bytes pass native ASan/UBSan, actual offline Bash-page
execution and standalone API/Blob-worker comparison (640 observation bytes).

## HotSpot startup verification

With `MaxFDLimit` enabled, WASTE Zero queries `RLIMIT_NOFILE`, raises the soft
limit to the returned hard maximum and queries again. Both verified values
must equal the originally requested maximum. Query, set and verification
errors return `JNI_ERR` with the captured syscall errno in the warning; an
unchanged soft limit or falsely lowered equal pair also fails startup.

`make -C src/aux test-java-zero-os-init2` links the actual startup object with
link-time wrappers for just `getrlimit`/`setrlimit`. It passes 72 canonical WAST
assertions, including injected `EPERM`, `EACCES`, `EIO`, both mismatched-limit
cases, disabled-limit bypass and successful real-syscall recovery. The normal
exit path still emits its registered cleanup marker. Offline Chromium passes
with `--java-zero-os-init2=build/aux/java/zero`, matching all 264 native
observation bytes and the exit marker without external runtime requests.

A generated negative control restores the previous soft-equals-hard check and
fails two canonical assertions: the falsely lowered equal pair incorrectly
returns success and emits no warning. The control lives only under
`build/aux/java/zero/os-init2-fault-probes`; it does not change dependency
checkouts or installed guest code.

The matching image was rebuilt and published with `make -C src/aux install-java`.
The installed launcher then passed `test_runtime.py --shutdown-only`: normal
System.exit hooks/status, Runtime.halt status and uncaught-exception diagnostics
(`build/java-fdlimit-shutdown.log`).
