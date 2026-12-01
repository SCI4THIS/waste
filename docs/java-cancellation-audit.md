# Java prerequisite: deferred cancellation audit

This audit owns the stage-4 cancellation requirement in
[the Java plan](active-java.md). The public contract is
[guest deferred cancellation](guest-pthread-cancellation.md). **C2 is complete**:
the 80-entry matrix, formatter cleanup, 16 post-commit resource handoffs, and
condition/rwlock/signal/wait/I/O cancellation boundaries have verified native,
sanitizer and offline-browser evidence. It does not establish full POSIX
conformance or asynchronous cancellation.

## Finite entry inventory

[`cancellation-api.def`](../src/vfs/root/test/system/java-runtime/cancellation-api.def)
lists 80 real public entry points. The compiled C observer visits every row
twice: with an enabled pending self-request, and with that request disabled.
The enabled case must reach cleanup without returning or performing the
operation's entry effects. The disabled case must return once, then deliver
the retained request after enabling and calling `pthread_testcancel`.
Every case checks stack-backed cleanup arguments, disabled cleanup state,
cleanup before key destruction, the canceled join value and owned resources.

| Family | Entries in the inventory | Additional blocking/ownership evidence and remaining work |
| --- | --- | --- |
| Descriptor and positional I/O | `read`, `write`, `readv`, `writev`, `pread`, `pwrite` | `test-java-cleanup` cancels empty/full-pipe reads/writes and vectors. `read`, `write`, `pread64` and `pwrite64` commit via `WASTE_CANCEL_POINT_COMMIT` once bytes are transferred (`result > 0`); `readv`/`writev` check entry cancellation for zero-count calls and avoid canceling after an earlier vector has transferred bytes (`total > 0`). `cancellation-handoff` verifies `read`, `write`, `pread` and `pwrite` post-commit ownership with negative controls. |
| Filesystem and mapping | `open`, `openat`, `creat`, `close`, `fsync`, `fdatasync`, `msync` | These operations complete synchronously in the selected kernel. Entry cases retain the descriptor and avoid path creation. Post-commit handoff schedules check all three descriptor-creating entries. Existing stdio registry/fork schedules check open/close publication and recovery. |
| Record locks | `fcntl(F_SETLKW)`, `lockf(F_LOCK)` | Cleanup acceptance cancels a lock waiter held by another process. Both wrappers reach `fcntl`/`fcntl64` and commit via `WASTE_CANCEL_POINT_COMMIT` when `result >= 0`; `cancellation-handoff` verifies post-commit lock ownership and negative-control failure. Nonblocking `fcntl`/`lockf` commands are outside this cancellation promise. |
| Readiness and time | `select`, `pselect`, `poll`, `nanosleep`, `sleep`, `usleep`, `clock_nanosleep` | Cleanup acceptance cancels parked `pselect` and sleep; alarm cases verify interrupted sleep. Wrappers share the readiness import (`select_v1`/`pselect_v1`), where the engine checks `guest_posix_cancellation_wait_pending` before readiness/timeout effects. `poll` checks `pthread_testcancel()` on entry even when `fd >= FD_SETSIZE` (`POLLNVAL`). Zero sleeps are covered by entry cases. |
| Terminal | `tcdrain` | The current terminal provider drains synchronously; there is no fabricated pending terminal-output queue. |
| Process and signal waits | `wait`, `waitpid`, `waitid`, `sigwait`, `sigwaitinfo`, `sigtimedwait` | Cleanup and signal acceptance cover parked child/signal waits. Engine checks `guest_posix_cancellation_wait_pending` before consuming child status or pending signals. `waitpid` (`result > 0`), `waitid` (`!result && info && info->si_pid`), `sigwait` (`!status`) and `sigtimedwait` (`status > 0`) commit via `WASTE_CANCEL_POINT_COMMIT` so consumed events are never discarded; `cancellation-handoff` verifies `waitpid`, `sigwait` and `sigtimedwait` post-commit ownership with negative controls. |
| Pthread and semaphore waits | `pthread_join`, `pthread_testcancel`, `sem_wait`, `sem_timedwait`, `pthread_cond_wait`, `pthread_cond_timedwait`, `pthread_cond_clockwait` | `condition.c` keeps signaled waiters tracked across `pthread_mutex_lock` with an internal cleanup handler that forwards one replacement notification (`notify_locked`) on cancellation, retires cleanly on normal return without a late check, and clears borrowed pointers in `pthread_cond_destroy` and `__waste_condition_after_fork`. `test-java-condition-cancel` (109 assertions across 9 cases, 110 in worker/offline Chromium) verifies `wait`/`timedwait`/`clockwait`, notification-before-cancel, cancel-before-notification, cancel without signal, chained replacement, broadcast + later waiter, destruction/reuse during reacquisition and disabled cancellation, with the saved pre-fix provider failing five assertions. |
| Parked rwlocks | Four ordinary/timed reader/writer variants | These are a documented WASTE extension while contended; the matrix holds the lock to force that path. Uncontended acquisition is not promised to be a cancellation point. `test-java-rwlock` and `rwlock-schedules.py` (controlled vs `lost-grant` negative control) plus `rwlock-probes` (native and offline Chromium) pass against the current provider. |
| Message queues | Four POSIX send/receive variants, `msgsnd`, `msgrcv` | Public queue fixtures and private lifecycle gates cover copied payloads, queue pins and enabled cancellation after wake without message consumption/publication. Timed and ordinary forms share the same engine transaction. |
| AIO | `aio_suspend`, `lio_listio(LIO_WAIT)` | Public and private AIO gates retain the real request after waiter cancellation, including completion/cancel races and allocation refusal. Submission, polling, collection, `aio_cancel` and `LIO_NOWAIT` are not cancellation points. |
| Unavailable sockets | `accept`, `connect`, three send and three receive variants | All eight deliver enabled pending cancellation before their honest unsupported error. No socket blocking capability is claimed. |
| Stream registry and positioning | `fopen`, `fclose`, `fflush`, `fseek`, `fseeko`, `ftell`, `ftello`, `rewind` | Existing registry and I/O schedules own publication, descriptor effects and completed-result journals. The new entry cases test stream-lock recovery independently from the canceled thread. |
| Stream input | `fgetc`, `getc`, `fread`, `fgets`, `getdelim`, `getline` | Entry cases include known EOF and a one-byte `fgets` buffer. Cleanup acceptance also covers descriptor-blocked and buffered input. `file_cancel_unlock` recovers any completed `io_result_v1` buffer bytes before releasing the stream lock. Caller-owned line storage remains caller-owned. |
| Stream output and formatting | `fwrite`, `fputc`, `putc`, `putchar`, `fputs`, `puts`, `fprintf`, `printf`, `vfprintf`, `vprintf`, `perror` | Entry includes zero-length output. Five full-pipe formatter cases check independent stream-lock recovery and unchanged live allocator bytes after join. `file_write` commits via `WASTE_CANCEL_POINT_COMMIT` once bytes are written (`!status && file->io.result > 0`) and avoids canceling on subsequent partial-write iterations (`done > 0`). |

The two `_FILE_OFFSET_BITS` builds select the actual 32- and 64-bit offset
providers. Explicit `fseeko64`/`ftello64`, the `vfzprintf64`/`vzprintf64`
format aliases, and retained historical formatter symbols delegate to the
listed implementations; they do not introduce another wait transaction.
The aliases and compatibility ABI still belong to final SDK/provider checks.

The documented points `pthread_cond_wait`, `pause` and `sigsuspend` are
covered by the existing cleanup fixture rather than the immediately returning
entry matrix. Their enabled/disabled and wake/cancel schedules still belong to
C2 reconciliation. `dlopen` and `dlclose` can reach cancellation through guest
initializers/destructors; they are not unconditional entry cancellation points.
The loader audit owns interrupted hook cursors, graph interests and teardown;
`test-java-cleanup` also has compiled yielding constructor/destructor cases.
Static finalization, repeated requests during cleanup, TLS/key destruction and
forked cancellation state retain their separate DSO-profile gates.

## Notification capability reconciliation

Queue and AIO completion notifications are separate capabilities, not
cancellation points. `mq_notify` is explicitly compile-time unavailable in
the public header; the cancellation compiler harness requires its diagnostic.
There is no success-returning notification stub. AIO supports `SIGEV_NONE`
and null list notification. `SIGEV_SIGNAL` and `SIGEV_THREAD` return
`ENOTSUP` before admission. The matrix verifies both notification kinds leave
no registered request and no file modification. These restrictions remain
documented in the [queue](guest-message-queues.md) and [AIO](guest-aio.md)
contracts. They do not remove queue waits or AIO suspension from the audit.

Other POSIX APIs such as `system`, `sigpause` and XSI STREAMS operations are
not exposed as supported WASTE APIs. Public declarations such as `fscanf`,
`vfscanf`, `freopen` and `getchar` carry explicit unavailable annotations.
Their absence cannot be counted as a passing implementation. The audit scope
is every documented supported cancellation point plus the explicitly promised
unsupported socket entry behavior.

## Accepted entry and formatter repair

`make -C src/aux test-java-cancellation-matrix` builds and runs both offset
profiles; its `-browser` counterpart adds the production worker and actual
offline Chromium. Both native profiles and their ASan/UBSan runs pass 1,010
canonical WAST assertions. Browser launch adds one setup assertion.

The earlier provider is preserved under
`build/aux/java/cancellation-prior/`, with its source/provider fingerprints.
It fails 24 assertions with the same final observer: 14 missed fast-path
deliveries, the `perror` outer lock, five blocked formatter locks and four
formatter buffer leaks. The fixed provider checks EOF/empty/zero-sleep entry
paths and owns both the outer recursive stream lock and temporary formatted
buffer through cleanup. The allocator check observes quiescent live blocks;
it is private ownership evidence, not a new public allocation API.

Per-run reports live under `build/aux/java/cancellation-matrix*`. Native
counts, browser results and source/artifact fingerprints must be checked
together before reusing this evidence. A page-unpacking timeout before the
fixture starts is a setup failure, not a cancellation result. Whole-plan
acceptance must refresh affected older gates after these libc changes.

## Committed resource handoff

Successful token consumption, join reclamation and descriptor creation commit
ownership before returning to the caller. A request arriving after that commit remains
pending for the next cancellation point. Entry and parked-wait checks still
deliver requests before committing an operation. The libc wrappers must not
deliver a late request after consuming a resource but before the caller can
record successful ownership. This matches the placement of checks in glibc's
[semaphore wait](https://raw.githubusercontent.com/bminor/glibc/master/nptl/sem_wait.c)
and [join](https://raw.githubusercontent.com/bminor/glibc/master/nptl/pthread_join_common.c)
implementations.

`make -C src/aux test-java-cancellation-handoff` compiles staged copies of the
two production units with a private hook at the exact post-commit boundary.
The hook queues a real `pthread_cancel` request. Four ordinary/timed semaphore
cases cover immediately available tokens and tokens published by a peer after
the slow waiter reference exists. A fifth case commits a real join. Every
case accepts either a returned success owned by the caller or cancellation
with the resource still available; it rejects an unowned consumed resource.
Three additional cases cover `open`, `openat` and `creat`, checking that the
lowest available descriptor is reusable after cleanup. Successful open clears
its cancellation-wait scope without another delivery check; `creat` delegates
to that same path without adding a later cancellation point.
The explicit next cancellation point verifies the pending request, preserved
stack arguments, disabled cleanup and cleanup/key order. Semaphore cleanup
returns a caller-owned token. The target must remain joinable if join did not
return success.

The positive staged provider passes 146 canonical WAST assertions (144 word
checks + `load` + `status`). Restoring the former post-commit checks fails
precisely the 16 resource-consistency observations (130 pass, 16 fail).
Production providers are never instrumented or installed by the script.

The current production worker and offline Chromium pass 1,011 entry checks for
each offset width, 147 handoff checks, and 110 condition-cancel checks,
including their setup assertions. `test-java-cleanup` and `test-java-rwlock`
pass natively and in offline Chromium (`embedding.html`).
