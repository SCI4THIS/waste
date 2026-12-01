# OpenJDK Zero guest and pthread implementation plan

Post-acceptance packaging update (2026-12-01): the full image now uses
`jlink --compress=2`; `lib/modules` is 59,139,500 bytes with all 26,337 extracted
classes/resources byte-identical and the same launcher. Current compression
acceptance is recorded under `build/java-compression/` and in
[guest-java-image.md](guest-java-image.md). The original completion audit and
source archive fingerprints below identify the pre-compression baseline.

## Current completion board

Completed 2026-12-01. **All 90 implementation requirements and final artifact
acceptance are complete.** The [final requirement audit](java-final-acceptance.md)
maps every original checkbox to current implementation and native/browser
acceptance. `build/aux/java/completion-audit-report.json` records all 90 verified
requirements, 53,885 receipt/content checks and current artifact identities.

The installed interpreter-only Zero launcher and full image, compact command
API image, reusable pthread/system profile and offline PlantUML SVG profile all
pass. Native corpus acceptance is **356 pass, 0 fail, 234 explicit skips**;
actual offline Chromium corpus acceptance is **302 pass, 0 fail, 288 explicit
skips**. ASan/UBSan, 4,531 native/browser lifecycle checks, 9,182 allocation
checks, all 37 compiled scenarios in both worker and Chromium, the 40-case
queue/cancellation matrix, 32 composed fork schedules, threaded libc++, real
Java/JNI/GC/loader and installed-corpus/SDK/package gates pass.

Six pinned Open POSIX tests and two unchanged standalone jtreg main tests pass
host references, native, sanitizer, worker and Chromium execution. Their
licenses, specification traces, original expectations, prototype/harness
adaptations and explicit skips are recorded in
[upstream-tests.md](../src/aux/java/upstream-tests.md).

Both final source archives reproduce byte-for-byte. Java's archive includes
complete pinned OpenJDK/libffi snapshots, build controls/helpers, ABI/libc and
runtime sources, LLVM C++/math/builtins sources and licenses: 136,011,348 bytes,
SHA-256 `c5b5077ee4e7895f93f060b50cdc8d8886c4bb9b49acdc609842b06a359ef5ed`.
Coreutils' current archive has SHA-256
`eea399b7e840a1e6aac3a1a669c5b2a1c1a65c63b9c51a2d1d623e4fd5af22d0`.
Its 14,021 upstream and 4,138 managed input files match current source; all 13
installed binary identities match. Java's 17,785 archived source inputs also
match the current worktree. See `completion-source-audit-report.json`.

The repeat Java build is byte-identical. Its first refresh changed only export
serialization order; exact non-export-section and typed-binding equality is
recorded in `completion-launcher-equivalence.json`. The newly built launcher
was explicitly installed and packaged, then passed fresh full native runtime,
command/Chromium JNI, GC/threading, 20 failure/reuse cases and ProcessBuilder
cancellation/reuse acceptance. The source comparison links earlier broad
archive/class runs to the identical code/data and bindings. Fresh startup RSS
is 691,280 KiB over 10.81 seconds; sampled Java stack depth is 432,768 bytes in
a 1 MiB span. Current native Smetana/Graphviz and offline sequence/class/activity
renders, Unicode fallback, visual/reference geometry and both size budgets pass.

The final audit also repaired an obsolete blocking-constructor expectation
(78 canonical/79 launcher assertions), five stale scenario totals and missing
source-bundle build inputs. Installed tests were refreshed explicitly, the
final self-contained page was regenerated, and packaging/worker/full-browser
gates pass against it. Submodule contents remain unchanged. Logs use
`build/java-completion-*.log` and `build/java-upstream-conformance-*.log`.

The objective and completion boundaries below remain unchanged. Reusable
pthread/system capabilities are part of the deliverable. Successful PlantUML
rendering does not substitute for concurrency acceptance; both boundaries have
now passed their separate gates.

Use this board, the stage checklist and final audit as the completion record. The
implementation record below preserves historical checkpoints; statements such
as "not implemented" or "remains open" in an earlier checkpoint are not a
second list of current requirements. Reconcile them against the current
implementation and evidence before reopening work.
An unmet original requirement found in those notes remains in scope: map it
to its owning workstream or the final audit rather than silently discarding it.

| Workstream | Checklist scope | Concrete work still required | Closure evidence |
| --- | --- | --- | --- |
| F: Fatal-failure containment — complete | Stage 6: contain fatal VM faults and host resource failures | The audited failure/reuse matrix passes, including stopped-process library reclamation and preservation of normal guest finalization. | `build/aux/java/fault-containment-audit-report.json`: 20 direct/20 browser cases, 11 native JNI modes, two same-native-host JVM faults/recoveries, 99 allocation-refusal/recovery pairs and current artifact identity. |
| L: Loader concurrency and ownership — complete | Stage 4: thread-aware initialization/`dlopen`; stage 5: concurrent registration/dependencies/initialization/unload | Late independent TLS admission now joins the audited scope, graph, cancellation, exception, teardown and DSO CRT contracts. Both loader checkboxes close together; concurrent libc/fork admission remains K. | The [loader requirement audit](java-loader-audit.md) and `build/aux/java/late-tls/audit-report.json`: 4,297 lifecycle checks in native/browser/Chromium, 8,629 allocation checks, 102 late-TLS allocation points, compiled pthread/C++ destructor and real Java/JNI native/browser acceptance. |
| K: Fork consistency — complete | Stage 4: consistent snapshots across concurrent libc mutations and loader transactions | The [reviewed fork inventory](java-fork-audit.md) now has composed current-provider acceptance, including callback/key/TLS/cleanup, once/semaphore/rwlock, environment/libc-state and loader/stdio rules. Counter/temp-file schedules, condition transitions and the repaired unlocked-private-mutex waiter edge have native, sanitizer and offline-browser evidence. | `build/aux/java/fork-current-acceptance/audit-report.json`: 16 native/sanitizer and 16 worker/Chromium schedule runs, 1,562 registry assertions per native runner, direct/worker/offline embedding byte parity and 934 unchanged source/artifact fingerprints, plus the finite 61/99/102 inventories and additional counter/waiter gates. |
| C: Deferred cancellation — complete | Stage 4: all documented cancellation points | `aio_suspend`, POSIX/System V message-queue waits, the 80-entry cancellation matrix, formatter cleanup, 16 post-commit resource handoffs (`sem_wait`/`sem_timedwait`, `pthread_join`, `open`/`openat`/`creat`, `read`/`write`, `pread`/`pwrite`, `fcntl(F_SETLKW)`, `waitpid`, `sigwait`/`sigtimedwait`), `condition.c` notification-vs-cancellation handoff, and `rwlock`/`pause`/`sigsuspend`/`poll` boundaries are verified. | [The cancellation audit](java-cancellation-audit.md): `test-java-cancellation-matrix{,-browser}` (1,010/1,011), `test-java-cancellation-handoff{,-browser}` (146/147; 16-failure control), `test-java-condition-cancel{,-browser}` (109/110; 5-failure pre-fix control), `test-java-cleanup{,-browser}` and `test-java-rwlock{,-browser}`. |
| R: OS/resource capabilities — complete | Stage 6: real OS and resource-limit information | All documented classes implemented and verified: `RLIMIT_NOFILE`, `RLIMIT_NPROC`, `RLIMIT_STACK`, `RLIMIT_FSIZE`, `RLIMIT_DATA`, `RLIMIT_AS`, `RLIMIT_RSS`, and `RLIMIT_CORE` `(0, 0)`, with honest `ENOSYS` for `RLIMIT_CPU` and `getrusage` (no invented host data). | `test-java-resource-limits` (162 compiled / 64 legacy WAST assertions, 640 output bytes, 163/67 offline Chromium & Blob-worker parity), `embedding-resource-check` (106 checks), `posix-kernel` (812 ASan/UBSan checks), `corpus-native` (355 pass, 0 fail, 233 skip), `guest-sdk-check` (`236 headers`, `7523 available functions`), `--html-browser-full` (302 pass, 0 fail, 286 skip), `src/aux/java/test_runtime.py`, `src/aux/plantuml/test_runtime.py`, and `java-source-package` byte-identical reproducibility. |

Current evidence relevant to the next work unit:

- Memory acceptance is recorded in
  `build/aux/java/mapped-buffer-audit-report.json`, linking the compiled
  backend, transactional failure checks, actual Java file-backed heap and NIO
  native/sanitizer/browser gates. This closes the stage-6 memory item.
- The containment matrix now records **20 direct-command cases and 20 actual
  offline Chromium cases**, each followed by successful Java reuse, in
  `build/engine/logs/embedding-java-fault-containment-{command,browser}-results.json`.
  The native JNI fault gate records 11 modes and subsequent Java launches in
  `build/aux/java/fault-native-tests/fault-native-results.json`. The native
  embedding sanitizer gate also passes the structured SIGBUS regression and
  its allocation/resource-failure checks. Fresh compilation, artifact identity,
  native same-host ASan/UBSan reuse, allocation refusal/reuse and
  ProcessBuilder/DSO compatibility now pass `java-fault-containment-audit`.
  F is complete; see [Java failure containment](guest-java-failures.md).
- Missing or older aggregate evidence must be reported as such. A historical
  green result is not proof for an incompatible current artifact, and a
  discovery run with setup failures is not an acceptance gate.

Delivery is **complete** under the unchanged objective and declared capability
profile. The final audit supersedes dated checkpoint fingerprints with current
source/artifact checks and runtime receipts. Unsupported features remain
explicitly documented rather than being presented as successful stubs.

### Completion checkpoints

Keep the goal **execute `docs/active-java.md` to completion**. Use the following
smaller checkpoints to direct that goal; they partition the existing remaining
requirements and do not replace them with a narrower Java-only objective.
Record progress by the contract closed and evidence obtained, rather than by
the number of tests, tokens spent or edits to this document. A broad stage
checkbox stays open until all of its checkpoints are satisfied.

| Checkpoint | Bounded result required before moving on |
| --- | --- |
| L1: Lookup and interposition — complete | Search/relocation contracts, conflicting exports, dependency order, earlier global providers, local-to-global promotion, fork and unload/reload have native ELF/reference and guest evidence in the loader audit. |
| L2: Loader transactions — complete | Dependency graphs, competing initialization, cancellation and interrupted teardown have deterministic ownership/rollback schedules. The loader audit maps the original stage-4/5 requirements to explicit cases. |
| L3: Compiled DSO integration — complete | General DSO CRT adoption, cross-module Wasm exceptions and late independent TLS have real compiled and Java/JNI native/browser acceptance. Both loader checkboxes close together under the requirement audit. |
| K1: Fork mutation inventory — complete | The finite 61-C-source/99-variable inventory and all 102 installed host imports have explicit owning rules and named gaps in the fork audit; upstream math's actual static state, compiler flags and errno path are checked. Reproduce with `java-fork-inventory-audit`. K2 retains the identified implementation and schedule gaps. |
| K2: Fork consistency — complete | The finite reviewed inventory has no unexplained admitted-snapshot gaps. The source-matched composed matrix verifies forced schedules, child/parent isolation, ownership and applicable allocation failures in native, sanitizer, worker and offline-browser runtimes. |
| C1: Missing cancellation APIs — complete | System V/POSIX queue waits and asynchronous-I/O suspension have acceptance below. The cancellation audit explicitly classifies queue/AIO completion notification as a separate unavailable capability: compile-negative `mq_notify` and pre-admission `SIGEV_SIGNAL`/`SIGEV_THREAD` rejection are tested. All documented wait requirements remain in C2. |
| C2: Cancellation audit — complete | Audited all 80 documented entry points, formatter cleanup, 16 post-commit resource handoffs (`sem_wait`/`sem_timedwait`, `pthread_join`, `open`/`openat`/`creat`, `read`/`write`, `pread`/`pwrite`, `fcntl(F_SETLKW)`, `waitpid`, `sigwait`/`sigtimedwait`), `condition.c` notification forwarding/destruction/reuse/disabled cancellation (`test-java-condition-cancel{,-browser}`), `rwlock-schedules` and `cleanup-probes` in native, sanitizer and offline Chromium runs. |
| R1: Resource semantics — complete | Implemented `RLIMIT_DATA`, `RLIMIT_AS`, `RLIMIT_RSS`, and `RLIMIT_CORE` `(0, 0)` with honest `ENOSYS` for `RLIMIT_CPU` and `getrusage` against the guest capability model. |
| R2: Resource acceptance — complete | Verified query/set, admission/enforcement, fork/exec inheritance, errors and standalone/Chromium parity (`640` bytes, `162` compiled / `64` legacy assertions, `106` embedding checks, `812` `posix-kernel` checks) and updated [guest-resource-limits.md](guest-resource-limits.md). |
| Final acceptance — complete | [All 90 requirements](java-final-acceptance.md) pass `completion-audit-report.json` (53,885 checks). Current native corpus is 356/0/234 pass/fail/skip; offline browser corpus is 302/0/288. Native/sanitizer/worker/Chromium concurrency, real JVM/JNI/GC, fatal/resource failure/reuse, upstream Open POSIX/jtreg, SVG rendering, exact installed/package closure, final source reproducibility, unchanged repeat build, SDK/corpus/package guards and unchanged submodules are verified. |

**Completed C2 unit: entry paths and formatter cleanup (2026-11-28).** The
[finite audit](java-cancellation-audit.md) inventories 80 public entries with
enabled/disabled pending requests, two file-offset widths and explicit
remaining wake/cancel work. Zero sleeps, known-EOF and empty stream operations
now check cancellation. `vfprintf` and `perror` retain cleanup ownership of
their outer recursive FILE lock; formatted buffers are freed during canceled
I/O before user cleanup. Five full-pipe formatter cases check independent
lock recovery, preserved stack arguments, disabled cleanup, cleanup/key order
and unchanged quiescent live allocation totals. Ordinary native and ASan/UBSan
pass 1,010 canonical assertions for each offset width. The prior provider
fails 24 observations with the same final fixture, including four formatter
buffer leaks. The production worker and actual offline Chromium gates add
one launcher assertion. Per-run reports are under
`build/aux/java/cancellation-matrix*`; the preserved control and failure map are
under `build/aux/java/cancellation-prior/`. Queue/AIO notification restrictions
are explicitly reconciled in the audit; C2, R and final acceptance remain open.

**Completed C2 unit: committed resource handoff (2026-11-28).** Semaphore
success, completed `pthread_join`, and `open`/`openat`/`creat` now return the
committed resource before a later request can be delivered. That request
remains pending for the next cancellation point, so caller cleanup can observe
its actual ownership. Entry and parked-wait cancellation remain enabled.
Staged-provider hooks queue real cancellation exactly after token consumption,
join reclamation and descriptor creation. Four immediate/slow ordinary/timed
semaphore cases, one real join and all three open variants pass 74 native
and ASan/UBSan canonical assertions. Restoring the old late checks fails all
eight resource-consistency observations; stack-backed cleanup arguments,
disabled cleanup, cleanup/key order and actual resource reuse are checked.
See `test-java-cancellation-handoff`, its browser target, the
[handoff contract](java-cancellation-audit.md#committed-resource-handoff) and
`build/aux/java/cancellation-handoff{,-sanitize}/report.json`. This closes
these eight handoff cases, not the remaining pre-commit wake/cancel audit.
Current production workers and actual offline Chromium pass 1,011 entry checks
for each offset width and 75 handoff checks. The scoped
`build/aux/java/cancellation-unit-audit-report.json` verifies the four native/
sanitizer entry runs, both positive/negative handoff pairs, all three worker
and Chromium runs and 144 current source/artifact/receipt fingerprints. It
explicitly retains the remaining C2 and whole-plan acceptance requirements.
The matching `cancellation-compatibility-report.json` records 263 cleanup,
161 semaphore and 135 pthread native assertions, the 69-assertion controlled
semaphore schedules and their three-failure negative control, all 42 legacy
libc fixtures (1,159 assertions), real Java startup and actual offline compiled
C/C++ cleanup/loader cancellation. These are scoped checkpoint receipts;
subsequent source changes must refresh affected acceptance.

**Completed C1 unit: asynchronous I/O and suspension (2026-11-28).** Both
libc profiles now provide `aio_read`/`aio_write`/`aio_fsync`, polling/collection,
request cancellation, `aio_suspend` and `lio_listio`. The
[AIO contract](guest-aio.md) records engine-owned copied requests, actual
file-description/pipe pins, scheduler-driven completion and read output
preparation before consumption. Canceling a waiting thread retires only its
wait references; the process retains its I/O for completion/cancellation and
collection. Fork excludes requests/waits; rejected exec preserves them and
committed exec/exit discards all ownership without late output. Pipes ignore
the offset, including negative offsets. Regular files retain signed positional
offsets and leave their descriptor cursor unchanged. A stable 64-byte control
block supports both public file-offset widths through separate read/write/list
provider entries.

The compiled fixture passes 51 legacy and 178 shared-v1 canonical assertions
under native ASan/UBSan and ordinary native execution for both offset widths;
production workers and offline Chromium pass 52/179 with the launcher for each
width. Private native ASan/UBSan, Node Wasm and offline Chromium pass 4,531
lifecycle checks, including deterministic timeout retention, raced cancellation,
collected-key reuse and closed-endpoint discard. Allocation coverage passes
9,182 checks, including two read/three write/one fsync admission points and
two/four single-/cross-page output preparation points, unchanged pipe/output
state on refusal and successful resubmission. The current fork inventory has
64 C translation units, 99 static variables and 105 imports with 15 explicit
rules. Reports are under `build/aux/java/aio{,-offset32}{,-sanitize}/report.json`;
browser results remain beside the corresponding reports. Logs use
`build/java-aio-*.log`. `SIGEV_SIGNAL`/`SIGEV_THREAD` completion notifications
remain unsupported; `SIGEV_NONE` and null list notification are the implemented
contract. This unit does not close notification reconciliation, C2, R or final
acceptance.
`build/aux/java/aio-acceptance-report.json` checks current source/artifact
identity, all eight native/sanitizer cases, four production-worker cases,
four preserved Chromium cases and matching private runtime results. It also
records successful current-runner Java startup, installed-corpus acceptance and
the current fork inventory. Whole-plan final acceptance must refresh earlier
composed gates affected by the new engine/provider.

**Completed C1 unit: POSIX named queue waits (2026-11-28).** Both libc
profiles now expose `mq_open`/`mq_close`/`mq_unlink`, attributes and all four
send/receive cancellation points. The [queue contract](guest-message-queues.md)
records priority FIFO, fixed queue attributes, shared open-description flags,
unlink/recreation lifetime, per-process descriptor tables, close on exec,
copied send ownership and absolute timed waits. Both payload and optional
priority output are prepared before consuming a message. Native and
ASan/UBSan public acceptance is 49 legacy and 218 shared-v1 WAST assertions;
production workers and actual offline Chromium pass 50/219 with the launcher.
The private lifecycle gate passes 4,514 checks in native ASan/UBSan, Node Wasm
and offline Chromium, including deterministic descriptor reuse, cancellation
after wake, fork wait exclusion and preserved timeout deadlines. Allocation
acceptance passes 9,068 checks, including both open allocation points, owned
send/wait payloads and each separate/cross-page payload/priority output.
The current fork inventory assigns 104 imports and 63 C translation units
(99 variables) to explicit rules. Evidence is in
`build/aux/java/posix-message{,-sanitize}/report.json` and
`build/java-posix-message-*.log`. `mq_notify` remains explicitly unavailable;
the API audit must reconcile that capability. The later AIO wait unit is
recorded above; notification reconciliation and C2 remain open.
The composed `build/aux/java/queue-acceptance-report.json` verifies the current
fingerprints and result counts for eight native/sanitizer, four production
worker and four offline Chromium cases across both queue families. It also
records matching private lifecycle runtimes, allocation coverage, successful
installed Java startup and the refreshed installed-corpus audit. Its scope is
queue waits/cancellation; it does not close C2, R or final acceptance.

**Completed C1 unit: System V message queues (2026-11-28).** The
[message queue contract](guest-message-queues.md) records engine-owned
`msgget`/`msgctl`/`msgsnd`/`msgrcv`, `ftok`, bounded sandbox namespace ownership,
fork/exec sharing, nonrecycled IDs and copied blocking interests. Receives
prepare every output page before consumption. Removal, permission changes,
signals and cancellation retire waits without leaked payloads or queue pins.
Compiled C11 callers pass 49 legacy and 218 shared-v1 WAST assertions natively
and under ASan/UBSan; C++11 public-header compilation also passes. Production
workers and actual offline Chromium pass 50/219 checks with the launcher.
Private lifecycle acceptance passes 4,498 checks in native ASan/UBSan, Node
Wasm and offline Chromium; allocation-failure coverage passes 8,953 checks.
The current source/import inventory has 62 C translation units, 99 variables
and 103 host imports, including the queue namespace/wait clone rule.
Evidence is in `build/aux/java/system-v-message{,-sanitize}/report.json`,
`build/java-system-v-message-*.log` and the private lifecycle browser report.
C1's later POSIX queue and AIO wait units are recorded above; notification
reconciliation, C2 and R remain open. Final acceptance must refresh the earlier composed artifact evidence
after the new provider/engine capabilities.

**K2 closure (2026-11-28).** The composed source-matched audit now passes
`build/aux/java/fork-current-acceptance/audit-report.json`. It combines 16
native/sanitizer schedule runs and 16 matching worker/Chromium runs (910 checks
per browser runtime), plus 1,562 compiled registry assertion executions in each
native runner and direct/worker/offline embedding byte parity. Both matrices
retain matching fingerprints for 934 unchanged inputs. Refreshing acceptance
also corrected semaphore test hooks that overlapped the PID word and a key
fixture that reused a destructor after its last importing DSO closed. The
[fork audit](java-fork-audit.md) records the complete transition rules, fixtures,
refusal paths and the existing synchronous-handler boundary. K closes; C, R
and whole-checkout final acceptance remain open.

**Completed K2 unit: counter and waiter boundaries (2026-11-28).**
`test-java-counter-fork` forces seven atomic PRNG/name-counter schedules,
including CAS retry after a competing seed, committed updates before return,
counter wraparound, competing increments and temporary-file collisions. It
checks exclusive inode/data/mode ownership, flags, invalid patterns, 256 real
collision refusals with an exact attempt count and successful retry without
descriptor leaks. Native and ASan/UBSan pass 182 assertions; worker and actual
offline Chromium pass 183. Lost-update and nonexclusive controls fail the
expected schedules.

`test-java-condition-fork` forces queued, notified and retired waiter snapshots
with child condition destruction/reuse and unchanged parent wake/join. It also
identified and repaired a private mutex helper that retained vanished waiter
counts when the copied mutex was unlocked. The child now clears those counts
and can destroy/reuse its copy, while the parent keeps its real contender.
Native and ASan/UBSan pass 108 assertions; worker/offline Chromium pass 109.
Omitting peer condition repair and restoring the old mutex repair are detected
independently. Production once/fork and contended C/C++ mutex compatibility,
plus the refreshed 61/99/102 inventory, pass. The
[fork audit](java-fork-audit.md) records the registry transition review and the
existing rejection of blocking/fork operations in synchronous caught handlers.
The subsequent composed current-provider matrix closes K as recorded above.

**Completed K2 unit: stdio I/O-result completion receipts (2026-11-27).**
`waste_kernel.io_result_v1` now prepares receipt/read-buffer backing before
descriptor effects and writes the signed result plus `completed=1` in the same
host call without retaining borrowed pointers across scheduling or holding fork
admission over blocked I/O. Each `FILE` carries a journal that child repair
commits if a vanished peer completed or discards if unfinished, while keeping a
surviving caller's continuation.

`test-java-stdio-io-fork` passes 220 canonical assertions across ten schedules
(read/EOF/EBADF, write EBADF, seek, failed pipe seek, caller fork, unfinished
pipe read before descriptor I/O, completed read + cancellation and unfinished
pipe read + cancellation) natively, under ASan/UBSan (`build/aux/java/
stdio-io-fork-sanitize/report.json`), in the production worker and offline
Chromium (221 checks including launcher); the unrepaired control fails all six
completed peer-fork schedules. Private `thread-lifecycle` passes 4,465 checks in
native ASan/UBSan, browser Wasm and offline Chromium; `thread-failures` passes
8,867 checks including single- and cross-page `io_result_v1` COW and buffer
allocation refusals for read, write and seek. `test-java-stdio-fork`,
`test-java-stdio-publication-fork`, `stdio-probes`, `libc`/`system-libc` under
`wasm-sanitize` and the 102-import `java-fork-inventory-audit` pass.

The subsequent counter/waiter unit, registry transition review and composed
acceptance closing K are recorded above and in the fork audit.

**Completed K2 unit: provisional registry and stream publication
(2026-11-27).** Fork admission now spans environment candidates/vectors,
copied domains, passwd/group/service records and hostnames from allocation
through publication and retirement. Per-registry mutation scopes still own
their short metadata updates, and returned snapshots/borrowed putenv strings
retain explicit caller ownership. Stream creation, owned-buffer replacement
and close retirement use the same admission barrier. Synchronous raw
open/close imports keep cancellation outside descriptor/FILE publication;
fopen cleanup closes its published stream before cancellation completes.

`test-java-publication-fork` passes 180 assertions across nine controlled
publication/retirement schedules. `test-java-stdio-publication-fork` passes
132 across six stream schedules, including refusal of both allocation points,
descriptor rollback, successful retry and cancellation before/after raw open.
Both pass under native ASan/UBSan, in the production worker and actual offline
Chromium (181/133 checks including the launcher). Removing only the new guards
fails every schedule, with 29/20 failed assertions. Source, linked-object,
provider, observer and runner identities are recorded under
`build/aux/java/{publication-fork,stdio-publication-fork}{,-sanitize}/`.
Environment, account, locale/libc-state, stdio, once/fork and cleanup
compatibility pass, as does the earlier 50-assertion flush-ownership gate.
The refreshed source/math/host-import inventory passes.

The current installed provider also passes Java `-version` and all six native
Java/JNI loader/GC compatibility cases. The installed corpus audit passes
after explicit refresh. Logs are `build/java-fork-publication-{compat,
inventory-compat,version,jni,corpus}.log` and the native/sanitizer/worker/
Chromium publication logs. A parallel discovery attempt during VFS
installation failed before setup; its serialized reruns, rather than that
attempt, are the accepted receipts above.

**Completed K2 prerequisites: flush ownership and loader fork admission
(2026-11-27).** Global flush snapshots now have process-resident owner and
cursor metadata. Child repair retains the surviving flusher's continuation,
retires vanished peers' unconsumed FILE pins (including closed/unpublished
streams), repairs retained locks and frees orphan vectors. The staged
`test-java-stdio-fork` gate passes 50 canonical assertions; removing only child
snapshot repair fails four. Its worker and actual offline Chromium scenario
pass 51 checks including the launcher. Source hashes in
`build/aux/java/stdio-fork/report.json` match the current sources; ordinary
stdio and once/fork compatibility also pass. This leaves the close,
buffer-replacement and provisional-allocation inventory windows open.

Guest fork now checks loader admission before any once barrier or FORK yield.
It returns `EAGAIN` for peer-owned or abandoned work and `EDEADLK` from the
caller's own active hook. Refusal publishes no loader state, reference, PID or
wait. Waiting here could deadlock on libc's callback-admission mutex, which
the fork wrapper holds. Direct host snapshot APIs retain `EBUSY`. Admission
includes captured plans without a published library slot and ignores another
process's transactions. A successor destructor owns its new frames even when
its journal retains abandoned-hook metadata.

Native ASan/UBSan, browser Wasm and actual offline Chromium pass 4,441 private
lifecycle checks, covering starts, data relocations, constructors, dependency
hooks, destructors, callback/active-call pins, ownerless journals and successor
closes. The 8,629-check allocation-refusal gate also passes. Compiled libc
acceptance passes 42 canonical assertions natively and 43 with the launcher in
the production worker and offline Chromium: own/peer refusal, atfork callback
order, admission acquisition by a distinct peer, registry release and a
successful fork/child/reap after constructor and destructor completion. The
saved previous native engine reproduces `failed to create child process` with
those same guest bytes. Reproduce with `test-java-loader-fork` and
`test-java-loader-fork-browser`; sources and artifacts are identified in
`build/aux/java/loader-fork/report.json`, with logs in
`build/java-fork-loader-*.log`. K remains open for the remaining inventory and
forced libc publication schedules, followed by C, R and final acceptance.

The refreshed K1 gate now inventories all 61 C translation units and 99
file/static variables (including the new flush registry), assigns all 101
installed function imports to 13 explicit clone rules and checks the actual
LLVM math profile. Its source/provider hashes match the checkout. The
compiled fork gate also passes under ASan/UBSan; current once/fork and stdio
compatibility pass. All six real Java/JNI compatibility cases pass natively
and in offline Chromium, including direct/dependency constructor waits,
dependency-scoped JNI lookup, blocked-native-call GC and concurrent nested
JNI handle-table GC. Logs use `build/java-fork-{inventory,source-inventory,
math-inventory,host-import-inventory}.log` and
`build/java-fork-loader-{compiled-sanitize,libc-compat,jni,jni-chromium}.log`.

**Completed L3 and loader closure: late TLS (2026-11-27).** New independent
templates now receive storage in every existing thread before guest hooks and
checked initialization before constructors. Aliases share their thread's
prepared base; future threads use normal template startup. Late arenas retain
module/TID ownership through fork and callbacks, and retire on reaping, unload
or exec. Pre-hook refusal rolls back; failures after hook entry retain the
failed image and its storage. The pure initializer profile and scoped write
guard preserve suspended caller state and reject unrelated writes or ABI
context changes.

The native sanitizer lifecycle gate, browser Wasm and actual offline Chromium
each pass 4,297 checks, including aliases, invalid initializers, partial storage
refusal, future threads, fork and peer exec. Allocation refusal/retry passes
8,629 checks, including every one of the 102 measured late-TLS load allocation
points. The normal C++ driver produces an aligned nonzero template and real
TLS destructors: 13 canonical WAST assertions check existing pthread peers,
isolation, retained close, two destructor observations and reload. Real
Java/JNI checks preexisting Java peers, a later thread and reload. The same
artifacts pass the native launcher, direct browser C engine, production worker
and actual offline Bash page (14 assertions including its launcher), with no
external browser requests. Reproduce with `test-java-late-tls` and
`test-java-late-tls-browser`; the receipt is
`build/aux/java/late-tls/audit-report.json` and logs are
`build/java-late-tls-*.log`.

The [loader requirement audit](java-loader-audit.md) now has evidence for every
original loader obligation, including the earlier lookup, graph, cancellation,
exception identity, DSO CRT and real JNI teardown cases. Both loader checkboxes
close together. This does not close K, C, R, the SDK provider mismatch or the
final artifact-specific acceptance gates.

**Completed L1 unit: competing global symbols (2026-11-18).** The native ELF
reference built from the same provider source confirms that new global groups
append breadth-first, while earlier global providers retain precedence. The
guest reproducer failed 12 observations in each libc profile because default
lookup used dependency-first physical registration. The engine now records
process-private global publication order, validates graph/order capacity before
commit and discovers only published providers. Promotion, earlier global/local
providers, main handles, sticky provider retention, close/reload and private
fork/reload pass the added 66 assertions per profile. The combined lookup gate
passes 564 native/ASan/UBSan assertions and 565 in browser Bash's Node worker;
standalone direct, worker and actual offline Chromium agree on all six streams.
Private lifecycle gates pass 3,645 checks in native sanitizers, browser Wasm
and Chromium, including transactional order-overflow rejection. Evidence is in
`build/aux/java/global-order-audit-report.json`, the native reference receipt
and `build/java-lookup-global-order-*.log`. All six real Java/JNI compatibility
cases pass natively and in offline Chromium with the current engine: concurrent
load, yielding direct/dependency constructors, dependency-scoped JNI resolution,
blocked-native-call GC and concurrent nested JNI handle-table GC. The installed
corpus audit passes. This unit does not close L1 or L.

**Completed L1 unit: consumer GOT relocation scopes (2026-11-18).** Real PIC
probes reproduce unrelated-local leakage and missing executable-root bindings;
the saved browser engine fails 108 observations in the current scenario.
Relocation now uses the ordered process scope, then the consumer and its
validated breadth-first dependency graph, with private self-binding, foreign
visibility filtering, address/type/TLS checks and retained data/code owners.
The native/sanitizer gate passes 726 canonical assertions, standalone/worker and
actual offline Chromium agree on all eight streams, and the private native,
browser-Wasm and Chromium lifecycle gates pass 3,695 checks. Six native-reference
scenarios agree with the new 81-assertion/316-byte companion in each libc profile.
Tests distinguish explicit default-visible self GOT references from Wasm
Clang's hidden/module-relative definitions; the build audits the exact GOT import
sets in all 14 fixture variants. All 36 guest artifacts remain byte-identical
after the audit was added. Browser Bash passes 727 assertions. All six real-Java
JNI/GC cases and two automatic class-loader unload cycles pass natively and in
offline Chromium, including subsequent Java reuse. The installed-corpus audit
passes. Evidence is in `build/aux/java/relocation-audit-report.json`,
`build/java-relocation-*.log` and the lookup probe's reference report. This unit
does not close L1: it covers a consumer whose dependencies are already loaded.

**Completed L1 prerequisite: dependency source preparation (2026-11-18).**
The loader now discovers actual linker-emitted `dylink.0`
NEEDED entries, then named imports, and captures the new group's sources before
constructors. Missing dependencies, malformed metadata and explicit dependency
cycles reject before any new constructor runs. New sources remain owned across
initializer yields and cancellation; overlapping roots park with separate
requested-path and blocking-dependency identities. Bare PIC `env` function
imports can bind the same scoped C provider as their address-taken references,
while explicit namespaces, preferred host imports and Wasm type checks retain
their existing contracts. The lookup gate passes 830 native/sanitizer assertions
and 831 in browser Bash; standalone/Node and actual offline Chromium agree on
all ten compiled streams. The old browser engine completes setup but fails 66
assertions. Two native ELF reference scenarios agree on binding, pointer identity,
constructor count and source-replacement values. Private native, browser-Wasm
and Chromium lifecycle gates pass 3,767 checks. Allocation tracking covers all
52 constructor-admission failure points and frees nested snapshots after resume,
initializer retirement and raw host teardown; the last case exposed and fixed
a four-allocation leak. All six real Java/JNI compatibility cases and two
automatic class-loader unload cycles pass in both runtimes, including subsequent
Java reuse. The installed-corpus audit passes. Evidence is in
`build/aux/java/group-audit-report.json` (36 source and 133 artifact hashes),
the lookup reference receipt and `build/java-group-*.log`.
This is source preparation, not complete group instantiation or validation:
existing instances retain their fixed graphs and are not all acquired before
the first constructor. Forward bindings and cyclic module instantiation remain
open.

**Completed L1 prerequisite: declared table-capacity admission (2026-11-18).**
Only an unpublished synthetic startup provider may select the executable's
bounded/unbounded function-table profile. DSO growth and GOT function publication
now preserve a declared maximum. Preparation projects new members' declared
regions, alignment and C-ABI import minima in dependency order before any new
constructor or memory reservation, including processes whose table belongs to a
separate registered runtime. Actual admission rechecks capacity. The public
16-assertion WAST reproducer fails nine assertions with the old browser engine;
native/sanitizer, production worker and actual offline Chromium now pass.
Native, browser-Wasm and Chromium private gates pass 3,796 checks, including
aggregate rejection, exact-bound retry, bounded/unbounded startup, existing-slot
reuse and rollback of provisional GOT provider interests. Lookup compatibility
passes 830 sanitizer assertions, 831 in browser Bash and all ten compiled
Chromium streams. Six real Java/JNI cases and two automatic unload cycles pass
in both runtimes, including Java reuse. Evidence is in
`build/aux/java/table-admission-audit-report.json` (40 source and 142 artifact
hashes) and `build/java-table-admission-*.log`. This closes the observed maximum
bypass; full group reservation, late region rollback and lifetime rules remain
required.

The actual Bash-page gate also exposed Chromium Blob-quota failures with the
installed Java image. Extraction now keeps archive byte views and returns owned
buffers on binary reads; frontend script loading avoids an additional Blob.
The prior loader fails the quota fixture, while the corrected package passes it,
actual offline Bash boot, the 16 public assertions, all 1,836 assertions in the
34 installed executor regressions and focused wait/terminal/process sessions,
without external requests. Frontend packaging and `--html-check` pass. This is
focused browser acceptance; the full installed-corpus final gate remains open.

**Completed L1 prerequisite: search edges and provider interests (2026-11-18).**
The loader now freezes the declared search-dependency prefix separately from
additional retained interposition providers. Named lookup, relocation traversal
and promotion follow that prefix; rollback and retirement release all retained
interests. Resuming a yielding constructor preserves the original prefix, and
fork copies both roles privately. The saved browser engine completes setup but
fails 20 of the current 879 checks; the corrected production offline Bash page
passes all 879. Native ASan/UBSan passes 878 assertions, and all ten compiled
streams agree through standalone, worker and actual offline Chromium consumers.
Private lifecycle gates pass 3,801 checks. The mixed-ownership fork case verifies
child lookup isolation and release while preserving the parent's bindings.
All six Java/JNI compatibility cases and two automatic class-loader unload
cycles pass in native and offline-browser runs, including subsequent Java reuse.
Evidence is in `build/aux/java/lookup-edges-before-results.json`,
`build/engine/logs/lookup-edges-embedding-*-results.json` and
`build/java-lookup-edges-*.log`. These are focused receipts; they do not refresh
the final whole-checkout acceptance or close L1.

**Completed L1a prerequisite: provider-interest cycle reclamation (2026-11-18).**
Final close now distinguishes outside references from internal provider interests
and reclaims an unrooted ownership component. Admission preserves references on
busy refusal. All members remain published until group hooks finish; stable
handle/cursor journals survive hook and outside-provider teardown yields. Failed
or abandoned teardown retains affected engines without rerunning guest hooks.
Private native sanitizer, browser-Wasm and actual Chromium gates pass 3,931
checks, covering self/two-provider/full-32-engine cycles, outside roots, fork,
callback/finalizer/active-call guards, scoped callback draining, acyclic parents,
outside-provider release and owner removal. Allocation-refusal coverage remains
5,259 passing checks. These fixtures instantiate real providers and explicitly
install owned back-binding edges; compiled forward loading is still unavailable.
See `build/aux/java/provider-cycles-audit-report.json` and
`build/java-provider-cycles-*.log` for focused compatibility and artifact evidence.
This completes the lifetime prerequisite, leaving whole-group preparation,
binding consistency and the broader loader checkboxes open.

**L1b progress: validate group code and lifecycle declarations before loading.**
Preparation checks each captured module's bodies, start declaration and lifecycle
export signatures against private placeholder imports. An invalid root now
fails before its valid dependency can initialize or reserve process memory.
The regression covers an invalid function body and an invalid constructor
signature, then loads a valid group in the same process. Native sanitizers,
browser Wasm and offline Chromium pass 3,940 lifecycle checks. The allocation
gate passes 6,383 checks, including 75 constructor-admission refusal points.
The ten compiled lookup streams pass 878 assertions under native sanitizers
and agree in standalone, worker and offline Chromium execution. The focused
offline Bash gate passes 879 lookup assertions. Java/JNI, GC and automatic
unloading pass natively and in offline Chromium. See
`build/aux/java/group-validation-audit-report.json` and
`build/java-group-validation-*.log` for the negative and current receipts.

**L1b progress: separate dynamic Wasm start from instance construction.**
Linking resolves imports and GOT bindings, validates hooks and registers a
stable owner before it enters a DSO's Wasm start function. Start precedes the
relocation and constructor hooks and resumes under the original guest
`dlopen` activation if it yields. A start failure after guest effects retains
the failed owner for process teardown. The old loader fails three regression
checks covering unresolved GOT, yielding start and a trapping start. Native
sanitizers, browser Wasm and actual offline Chromium pass 3,947 lifecycle
checks with the change. The 878 compiled lookup assertions pass under native
sanitizers, and all ten streams agree in offline Chromium. Java/JNI, GC and
automatic unloading pass in native and direct browser-Wasm command runs.
See `build/java-library-start-*.log`.

**L1b progress: roll back a rejected library before guest hooks.**
The loader records changes to borrowed memory, table entries, region
reservations and call bindings during synchronous preparation. A late link
failure restores the original page objects, shared bytes, dirty flags, table
contents and capacity. The previous engine fails four rollback checks after a
late unresolved GOT reference. The corrected native sanitizer, browser Wasm
and offline Chromium gates pass 3,954 lifecycle checks. The allocation gate
passes 6,671 checks, including all 81 constructor admission refusal points.
The 878 sanitizer lookup assertions and all ten compiled Chromium streams
pass. Offline Bash passes 879 lookup, 16 table admission and 1,836 executor
assertions. Java/JNI, GC and automatic unloading pass in native and direct
browser-Wasm command runs. See `build/java-library-rollback-*.log`.

**Completed L1b: stage and reserve the dependency group.** Real import
matching, active segment placement, GOT binding and provider retention now
finish for every member before the first new guest hook runs. One journal
restores earlier provisional members and warm provider references if a
later link fails. A separate cursor resumes yielding hooks without repeating
links or acquiring another reference. The old engine fails three group checks
for late rollback and retry. Native sanitizers, browser Wasm and offline
Chromium pass 3,961 lifecycle checks. Native allocation coverage passes
7,337 checks, including 114 whole-group allocation refusal points.
Native sanitizer lookup passes 878 assertions and offline Bash passes 879.
All ten compiled lookup streams, the 1,836 offline executor assertions and
the 16 table admission checks pass in Chromium. Native and direct browser-Wasm
command runs pass Java/JNI, GC and automatic unloading.
See `build/java-group-staging-*.log`.

**L1c progress: bind parent and later sibling symbols before hooks.**
Bare PIC function imports and GOT relocations bind against staged instances.
When the existing process and consumer scopes have no match, the loader
searches the staged group's root and its declared dependencies in
breadth-first order. It checks actual Wasm function types and pairs bare
direct and address-taken targets. The group runs starts and relocation hooks
before constructors so shared-memory passive data is initialized before an
earlier member's constructor reads it. The private fixture verifies a late
type rejection, provider-interest cycles, close and reload.

The compiled fixtures use real linker NEEDED order, a bare function import
and both GOT import forms. Shared and legacy Wasm match native ELF on
constructor-time parent data, direct and indirect sibling calls, pointer
identity, and earlier global versus unrelated local providers. Run
`PYTHONDONTWRITEBYTECODE=1 python3 src/aux/java/zero/forward_probe.py` after
building the existing Java lookup probes and native runner. Native
sanitizers, browser Wasm and offline Chromium pass 3,971 lifecycle checks.
The allocation gate passes 7,355 checks, including 117 group-staging refusal
points. The previous loader fails both private forward-binding cases. The
current loader passes 878 lookup assertions under native sanitizers, and
all 12 compiled streams agree in standalone, worker and offline Chromium
runs. All six real Java/JNI cases and automatic class-loader unloading pass
in native and direct browser-Wasm command runs. The installed-corpus audit
passes. The focused offline Bash page passes 879 lookup checks, 1,836
executor assertions and 16 table admission checks without external requests.
See
`build/java-group-forward-*.log` and
`build/engine/logs/group-forward-embedding-offline-results.json`.

**L1c progress: executable dependency binding and legacy alias ownership.**
Initial startup and exec replacement read actual linker NEEDED entries, then
named imports. Bare C calls and GOT references use the resolved providers
before the executable's Wasm start runs. An image holds a separate interest
in each selected provider, including providers selected only for data or
reached through a legacy alias. A user close cannot consume that interest.
Fork copies it with the private provider graph, and exec discards the old
image's interest with its namespace. Legacy libc aliases and preferred host
adapters keep their direct binding when the same import is used by a GOT
function reference.

The earlier runner fails the compiler-emitted bare import even when its
declared DSO is mounted. Both libc profiles now match the ELF reference for
imported data, direct and indirect calls, and function-pointer equality.
The lifecycle gate verifies rejection before Wasm start, same-store retry,
data-only retention, legacy alias selection in an executable and a DSO,
fork, exec replacement and child reaping. Native sanitizers, browser Wasm
and offline Chromium pass 3,987 lifecycle checks. The direct startup gate
passes 366 checks. All 14 compiled streams agree in standalone, worker and
offline Chromium runs. Native sanitizers pass 878 lookup assertions, and
offline Bash passes 879 lookup checks, all 34 executor regression files
and table admission. Native and direct browser-Wasm command runs pass real
Java/JNI, GC and automatic class-loader unloading. See
`build/java-exec-provider-*.log` and
`build/engine/logs/exec-provider-embedding-offline-results.json`.

**Completed L1c unit: executable startup group scope.**
The executable and its dependency graph share one link journal. The loader
stages declared and named dependencies, instantiates the executable and
resolves all deferred imports before entering any member's Wasm start.
The executable precedes its dependencies in startup symbol lookup. Direct
dependencies precede grandchildren in both relocation and global publication.
Legacy libc kernel adapters keep their host bindings even when the executable
exports a function with the same name. Standalone WAST and the guest WAST
handler retain their bootstrap libc through process teardown.

Both compiled Wasm profiles match ELF when a DSO constructor reads the
executable's data and calls a later direct dependency whose symbol also exists
in a grandchild. The previous engine selects the grandchild and reads its
data. The private fixture rejects a missing executable relocation without
running either start, retries in the same store and verifies that both Wasm
starts precede DSO relocation. Direct startup passes 367 native sanitizer
checks. Native sanitizers, browser Wasm and offline Chromium pass 3,987
lifecycle checks. All 16 compiled streams agree in the standalone, worker
and offline Chromium runs. The native sanitizer lookup gate passes 878
assertions, and offline Bash passes 879 lookup checks, 1,836 executor
assertions and 16 table-admission checks. Native and direct browser-Wasm
command runs pass Java/JNI, GC and automatic class-loader unloading. See
`build/java-startup-group-*.log` and
`build/engine/logs/startup-group-embedding-offline-results.json`.

**Completed L1c unit: compiler import metadata.**
The loader reads LLD's `WASM_DYLINK_IMPORT_INFO` and resolves a weak import
with the normal typed lookup and provider retention rules. An absent weak
GOT function or data address is zero. An absent direct function has a typed
trap binding and consumes no table slot. An incompatible provider still
rejects linking. Explicit namespaces retain their own bindings when a bare
GOT reference has the same name.

The compiled probes distinguish the actual weak records from otherwise
equivalent strong fixtures. Both Wasm libc profiles match ELF when a
provider is absent, present, closed while retained, and absent again after
the consumer closes. The previous engine rejects the weak consumer in both
profiles. Private tests cover wrong types, malformed metadata, direct-call
traps and namespace isolation. Runtime path metadata is validated, with
lookup still governed by the profile's VFS roots. The PIC loader validates
target architecture metadata and reports wasm64 relocations as unsupported.
Native sanitizers, browser Wasm and offline Chromium pass 3,999 lifecycle
checks. All 18 compiled streams match in offline Chromium. The native
sanitizer lookup gate passes 878 assertions, and offline Bash passes 879
lookup checks and 1,836 executor assertions. Native and direct browser-Wasm
Java/JNI, garbage collection and automatic class-loader unloading pass. See
`build/java-weak-import-*.log` and
`build/engine/logs/weak-import-embedding-offline-results.json`.

**Completed L2 unit: linker-declared dependency cycles.**
The loader materializes dependencies outside a cycle first, then orders its
members by their actual Wasm instance import constraints. After every member
has a stable handle, one link journal acquires the declared references in
both directions and binds the deferred PIC imports. Cycles of explicit
Wasm instance imports still return `ELOOP` before materialization and remain
in the dependency audit.

LLD emits mutual NEEDED entries for the two-library probe. Both libc
profiles match native ELF for typed calls, constructor reads of peer data,
an outside handle keeping the cycle alive, destructors calling peer code,
and two close/reload cycles. The previous engine rejects both compiled
profiles. The private mixed-edge fixture also verifies late link rollback,
restoration of shared bytes and table slots, warm reference counts and
same-store retry. The allocation sweep visits 117 cyclic staging refusal
points. Cancellation marks even a completed member failed when it retains
a canceled initializer through the dependency graph. The private regression
also verifies that an independent completed provider remains usable.
Native sanitizers, browser Wasm and offline Chromium pass 4,026 lifecycle
checks. All 20 compiled streams agree in standalone, worker and offline
Chromium runs. Native sanitizer lookup passes 878 assertions, and offline
Bash passes 879 lookup checks, 1,836 executor assertions and 16 table
admission checks. Native and direct browser-Wasm Java/JNI, garbage collection
and automatic class-loader unloading pass. See `build/java-declared-cycle-*.log` and
`build/engine/logs/declared-cycle-embedding-offline-results.json`.

**Completed L2 unit: cancellation during dependency teardown.**
The lifecycle gate cancels `dlclose` after the importer unpublishes and a
provider destructor yields. Once the canceled thread's evaluator is
discarded, the loader retires the abandoned close and its unreferenced
dependencies that have no destructor. It consumes each pending edge once,
keeps outside references, and wakes the same-path waiter. The waiter can
reload through a fresh handle without reentering the abandoned destructor.
A published callback pin or a suspended peer call defers reclamation until
that interest ends and a later load retries. The regression exposed three
failures before the fix. Native ASan/UBSan, direct browser Wasm and offline
Chromium pass all 4,064 lifecycle checks. Offline Bash passes 879 loader
checks and 1,836 executor assertions. Native Java and the browser-Wasm command
API pass external JNI, concurrent GC and automatic class-loader unload with
yielding C++ teardown. See `build/java-interrupted-unload-*.log` and
`build/engine/logs/interrupted-unload-embedding-offline-results.json`.

**Completed L2 unit: resume an interrupted close with pending guest hooks.**
A stateful `dlopen` of the abandoned close's root can take over the journal.
The new activation skips the interrupted hook and uses the original cursors
to run pending hooks and release remaining references in order. It can yield
in a newly entered destructor, park a competing caller, or relinquish the
journal when a live call still needs the provider. A second cancellation
retires the new activation's interrupted hook as well. Fork and checkpoint
refuse a pending close journal whose unpublished engines cannot be copied
through normal module discovery.

The lifecycle schedules cover a retired dependency suffix, a cyclic
close interrupted before all hooks run, and cancellation during an outside
provider's destructor after a cyclic close has already released an internal
edge. A suspended peer call defers retirement after a completed destructor
and the next retry uses the saved stage. Native ASan/UBSan, direct browser
Wasm and offline Chromium pass 4,133 lifecycle checks. Native checkpoint
coverage passes 32 checks. Offline Bash passes 879 loader checks and 1,836
executor assertions. Native Java, the browser-Wasm command API and offline
Chromium pass external JNI, concurrent GC and automatic class-loader unload
with yielding C++ teardown. The direct-only destructor cancellation gate
still expects an unusable image retained until process teardown. See
`build/java-recover-close-*.log`,
`build/java-recover-close-artifacts.sha256`, and
`build/engine/logs/recover-close-embedding-offline-results.json`.

**Completed L2 unit: competing loader activations.**
Before a guest `dlopen` parks, the loader follows the current owners of the
blocked dependency paths. A nested request that would close a wait cycle
returns the existing `dlopen_v1` failure value to its constructor. The
constructor can finish and wake earlier callers. A notified or exited thread
contributes no wait edge. A distinct root can also wait for an already
loaded provider's final close and retry planning when that provider retires.

The private lifecycle gate reproduces the original deadlock in two- and
three-thread chains, through an overlapping dependency plan, and when the
constructor that closes the cycle has a pending cancellation. All four
schedules failed at the final wait before the change. They now verify
one constructor run per root, waiter notifications, exact reference counts
and reclamation after all valid handles close. Further schedules cancel
the first or middle parked constructor and verify that it releases its
successful nested open. Native ASan/UBSan, browser Wasm and offline Chromium
pass 4,208 lifecycle checks. Native Java and browser Wasm pass external JNI,
concurrent GC and automatic class-loader unloading. The unload gate also
passes in offline Chromium. Offline Bash passes 879 loader and 1,836
executor checks. See `build/java-loader-wait-cycle-*.log`,
`build/java-loader-wait-cycle-artifacts.sha256`, and
`build/engine/logs/wait-cycle-embedding-offline-results.json`.

**L2 phase audit for the stage-4 and stage-5 loader items.**

| Phase and ownership requirement | Evidence and remaining work |
| --- | --- |
| Capture, validate and reserve before guest code | The private lifecycle gate covers late validation, table limits and failed materialization. Rollback restores warm provider interests, shared bytes and table slots. The native allocation sweep covers 117 declared-cycle staging refusals with retry. |
| Bind and publish one initialized instance | The L1 and linker-declared cycle gates cover import order, weak symbols, transitive retention, warm providers and compiled shared/legacy parity. A cycle of explicit Wasm instance imports returns `ELOOP` before materialization. Broader typed-extern and memory/table combinations stay in the relocation inventory. |
| Keep unique ownership across start, relocation, initialization and reentry | The lifecycle gate covers the saved hook cursor, same-path waiters, overlapping plans, completed siblings, cancellation propagation and reentrant wait cycles. Real Java validates same-path registration and suspension in direct and dependency constructors. The Java peer waits at the JDK registration layer. The reentrant cycle evidence comes from guest engine activations. |
| Preserve callback and provider interests through teardown and failure | The lifecycle gate covers live calls, callbacks, pending references, successor ownership and two phases of cyclic close. Direct singleton cancellation and terminal hook failures retain a failed image through process disposal. General CRT adoption and cross-module exception propagation remain L3 requirements. |
| Preserve the process boundary and release old image interests | Startup and exec replacement retain their providers. Fork and checkpoint refuse pending close journals. The broader mutation and fork snapshot audit remains in K. |

**L3 progress: compiler and package DSO CRT adoption (2026-11-27).**
The installed guest Clang now selects `dso-crt.o` for both shared-link spellings,
and its LLD keeps each object's `__dso_handle` local. The ordinary Clang package
fixture builds unmodified C/C++ objects, closes them independently, rejects
stale handles and repeats with fresh state. The OpenJDK compiler-profile gate
also passes C/C++ finalization, scoped exit callbacks, a real TLS template and
ordinary executable startup. Its actual Java unload/reopen probe and subsequent
Java command pass natively, through the refreshed command package and in offline
Chromium (`build/java-l3-dso-{command,chromium}.log` and
`build/aux/java/dso-profile/report.json`).

The other production DSO link recipes, libcrypto and libncurses, now include
the common CRT. Rebuilding exposed a missing pinned-linker selection in the
OpenSSL compiler wrapper and an omitted ncurses `resizeterm.c`; both are fixed.
The package gate initializes OpenSSL (including its exit callback), calls both
libraries, closes/reopens crypto, rejects its stale handle and keeps ncurses
callable across crypto retirement. All 14 WAST assertions pass natively;
offline Chromium passes those and the launcher assertion, with no external
requests. Reproduce with `test-java-package-dso` and
`test-java-package-dso-browser`. Evidence is in `build/java-l3-package-dso-*.log`
and `build/html-rt/offline-browser-check/package-dso-session-results.json`.
The focused browser option runs a selected session with the normal offline and
host-error checks; it does not replace the final full-browser gate.

**L3 progress: cross-module Wasm exceptions.**
Exception references now carry their owning instance through calls, tables and
GC containers; fork rebinds saved references and exception tags to the private
graph, including a grandchild after its intermediate parent is reaped. The
canonical `cross-module-exceptions.wast` passes 13 native assertions covering
typed payloads, opaque private tags, rethrow, tail calls, reference casts and
uncaught/null exceptions. Private lifecycle checks also exercise repeated
suspension before an imported throw and with a provider reference in a local.
Native ASan/UBSan, browser Wasm and actual offline Chromium pass 4,233 lifecycle
checks; allocation refusal/retry passes 8,039 checks. See
`build/java-l3-lifecycle-{native,worker,chromium}.log`.

**Completed L3 unit: exception identity across retirement and reload.**
Exception objects and tags receive nonrecycled sandbox-owned identities. An
escaped reference to a destroyed producer remains invalid if its engine address
is reused. A receiver-owned exception captured from an indirect throw keeps
its tag identity after the private tag's producer retires; an unrelated new tag
at that address cannot catch it. Fork preserves these distinctions, including
fork after producer retirement. Exhausted object or tag identities fail without
wrapping or publishing a result/library, and a rejected load leaves normal
admission usable. Identity state belongs to the sandbox execution control and
does not rewind with a process image or its checkpointed exception arrays.

Native ASan/UBSan, browser Wasm and offline Chromium pass 4,248 lifecycle
checks; allocation refusal/retry passes 8,039 checks. A staged control restoring
per-instance object IDs and pointer-based tag matching fails five checks with
the same fixture. The canonical cross-module exception file passes all 13
native assertions and the actual offline Bash page passes those plus launch,
with no external requests. Evidence and artifact/source hashes are in
`build/aux/java/exception-identity/audit-report.json` and
`build/java-l3-exception-identity-*.log`.

**Completed L3 unit: real Java dependency teardown.**
`JavaLoaderUnloadProbe dependency` now loads a compiler-produced C++ parent
and an explicitly imported C++ provider through its JNI controller. Both use
the ordinary DSO CRT. Java releases the parent's destructor, requires its C++
and plain callbacks to finish, and observes the provider's destructor still
suspended while close and competing reopen remain pending. The parent calls
the live provider during teardown. Exact callback files and fresh value 73
verify one initialization/finalization per load, stale-handle rejection and
reload of the entire graph. Native, command API and actual offline Chromium
pass, followed by Java reuse; browser execution records no external requests
or host errors. Run `test-java-loader-dependency-unload` and its `-browser`
variant. Evidence is in `build/java-l3-dependency-unload-*.log` and
`build/engine/logs/embedding-java-loader-dependency-unload-{command,browser}-results.json`.

**L3 requirement audit and next concrete unit: late-loaded TLS.**
The [source/case matrix](java-loader-audit.md) maps the stage-4/5 requirements
to source and explicit private/compiled/Java cases. The configured HotSpot
object commands and the threaded libc++/libc++abi profile disable C++ language
exceptions; the engine exception requirement is verified with Wasm exceptions,
and Java exception behavior remains part of actual JNI/GC acceptance.

An original obligation recorded under per-module TLS and main-thread startup
remains unmet: loading a new independent template after peers exist.
`native_process_capsule_register_thread_engine` still returns `ENOSYS` for
that case. Initial/preloaded templates, aliases and preparing TLS for a new
thread do not initialize a new DSO template for every existing thread. Keep
this in L's two open checkboxes. Implement transactional per-thread storage and
template initialization, failure/rollback and unload/fork/exec ownership, then
exercise real compiled TLS DSOs in both runtimes before the loader closure
audit. Rejecting this case does not discharge the original requirement.

| Unit | Exit condition |
| --- | --- |
| L1a: Provider-interest reclamation — complete | Final close reclaims an otherwise unreferenced ownership cycle exactly once. Outside user references, active calls and retained callbacks keep required code alive. Failure and yielding teardown preserve ownership; fork remains private. Focused native/browser evidence is recorded above. |
| L1b: Whole-group materialization — complete | The existing dependency graph links and reserves actual memory and GOT slots before hooks. Whole-group rollback, retry and resumable ownership have focused native/browser evidence above. |
| L1c: Binding consistency — complete | Bind parent/later-sibling symbols with the declared group precedence, reconcile executable-root interests and direct/address-taken identity, and prove final close/reload with compiled probes and the appropriate reference. The import metadata and supported ABI decisions are recorded above. |

Preserve explicit module namespaces, Wasm type checks, provider leases,
resumable initialization and failure/rollback throughout. The remaining finite
inventory is in
[dynamic lookup](guest-dynamic-lookup.md#remaining-relocation-contract-inventory).
L1 has focused binding evidence. The two broader loader checklist items stay
open through L2 transaction interruption and concurrency and L3 compiled DSO
integration.

The final audit is required in addition to closing the five remaining items.
Reconcile all current stage claims, capability documentation and supported-profile
limits, then verify the named acceptance gates against the final artifact
set: native corpus; SDK/provider closure; installed corpus audit; frontend
packaging; `./start.sh --html-check`; actual offline Bash and standalone
browser acceptance; current source-package reproducibility; Java/JNI/GC/I/O
and PlantUML acceptance. Record failures and stale/missing evidence rather
than treating them as implicit passes. The historical full-browser timeout
recorded near the end of the implementation history does not establish this
final browser gate.

The evidence review at the start of the 2026-11-18 loader unit confirmed all
25 source hashes and 18 artifact hashes in the fatal-containment audit.
Subsequent loader and shared-test changes make that receipt historical too;
refresh affected acceptance before the final completion claim. The mapping
audit remains a completed historical checkpoint, but four of its recorded
source inputs changed during subsequent work; its recorded pass is not a
fresh acceptance result for the current artifact set. Refresh affected gates
when their implementation dependencies change and during final acceptance;
do not rerun every expensive suite after unrelated documentation edits.
Track the two known final-gate failures alongside the implementation queue.
The 2026-11-19 rerun of `make -C src/html-rt guest-sdk-check` reproduced 598
OpenSSL-provider errors (`build/java-group-forward-sdk-check.log`). Use
`build/engine/guest-sdk/header-provider-errors.json` to resolve the remaining
declaration or packaging gaps. The 2026-11-27 package CRT installation reproduces
the same gate failure during `install-libncurses`, after libcrypto installation
(`build/java-l3-package-dso-install.log`); building and staged package execution
pass, but that install target has not passed. The historical full browser run timed out
during the executor cases. The current focused run passes all 34 installed
executor regression files, and the full gate still needs a fresh
`./start.sh --html-browser-full` result on the final artifact. If it times out
again, record the last case and whether the runner was still advancing before
changing a timeout.

Progress means a required behavior becomes correct, an uncovered case gains
authoritative evidence, or a verified blocker is resolved. More prose, more
passing tests for the same unchanged contract, or a renamed smaller objective
do not by themselves advance completion. Keep the existing scope; record
unrelated follow-up ideas separately rather than automatically expanding this
goal. Mark the overall goal complete only after a requirement-by-requirement
audit proves the original objective and all remaining deliverables.

At each unit boundary, report the contract closed, the remaining blocker and
the next exit condition. Move to the next unit once its relevant gates pass;
repeat those gates only after a relevant change or unresolved failure. A newly
discovered prerequisite must identify the original requirement it blocks before
joining this queue. Keep final-gate failures visible and diagnose their cause
before final acceptance, so the existing SDK/provider errors and full-browser
timeout cannot become last-minute surprises. Keep the completion goal as the
overall scope, with one bounded implementation unit active at a time.

## Implementation record

The following milestones preserve the sequence of implementation and its
dated evidence. Their status language describes those checkpoints; use the
completion board above for the present state.

Earlier implementation summary: the pinned Zero launcher, matching JDK image,
core shared-v1 pthread
profile, Java command API, and the PlantUML sequence, activity, Smetana class,
and Graphviz class SVG gates are implemented and pass in their recorded native
and offline-browser runs. Stages 0–9 remain open for their explicitly listed
compatibility, loader, cancellation, measurement and stress work. Pinned
sources, staging, capability audit, compiler/typed-call probes,
kernel/evaluator thread contexts, process/thread
scheduling, standard Wasm atomics, versioned libc word waits and matched
legacy/shared-memory provider profiles and per-module TLS context switching
implemented. Engine-owned stack/TLS arenas and automatic secondary-thread
template initialization and resumable main-thread TLS startup are in stage 3;
public pthread lifecycle, thread-local errno, core mutexes, process-private
condition variables, unnamed process-private semaphores, cancellable idle-thread
parking, callback code lifetime leases, resumable thread finalization and
synchronized
heap mutation, stream locking, process exit registrations and synchronized
environment APIs have compiled acceptance. Shared-v1 pthread keys have
generation-safe storage and resumable destructor iterations. Compiler C++ TLS
destructors have retained code/home DSO ownership. Public cleanup macros now
run before TLS/keys through a stack-preserving, versioned finalizer. Fixed locale/domain
state, UTC
conversion, scratch TLS and random state have compiled coverage. Account
fixtures own immutable records with TLS results and shared cursor locking.
Further resource classes, loader ownership, fully thread-safe libc, complete TLS
lifetime and broad JVM acceptance remain open.

The guest launcher now starts on the clean staged HotSpot build. A run through
the native C runner reports OpenJDK 21.0.13 and exits 0, with the early-link
experiment and all temporary HotSpot/C traces removed. The current startup
fix is in the repository-owned static-JDK export patch and image build: carry
the generated JNI export list through both the explicit launcher build and
OpenJDK's later `jdk-image` make invocation. The WASTE-specific
`LDFLAGS_waste` slot now preserves those flags. The current installed launcher
exports 871 symbols, including 601 `Java_*` JNI entry points, and matches the
built file. Before the fix, the image step silently replaced the
launcher with a ten-export build, so native bootstrap calls such as
`System.registerNatives` fell through to `ClassLoader.findNative` while
`BootLoader.<clinit>` was still running. This caused the observed null
`NativeLibraries` receiver and the earlier class-link/refcount failure. The
staged early-link experiment was removed; startup succeeds without it.

The earlier failure was traced in detail: `Class.desiredAssertionStatus()Z`
bci 1 executed a `getfield #7` for `Class.classLoader` before its holder was
linked and rewritten. `get_index_u2_cpcache` then read Java-order bytes `00 07`
as native order `0x700`, leading through class index zero to a null
`Symbol*` decrement in `PlaceholderTable::get_entry`. These diagnostics now
serve as historical evidence for the bootstrap failure and are not present in
the installed image. Host JDK 21 passes `java-audit` at
`/usr/lib/jvm/java-21-openjdk`; package/runtime, Java-thread and constrained-GC
acceptance is recorded below. Remaining gates include loader/fork concurrency,
unsupported OS hooks and the open items in the completion checklist.
The completion checklist retains the full scope.

On Arch-based hosts, `/usr/bin/java` may resolve to the runtime-only
`/usr/lib/jvm/default-runtime`, while `/usr/bin/javac` and `jlink` resolve to
the full JDK. The audit discovers the boot JDK from `javac` so it checks one
coherent installation instead of treating the runtime symlink as the JDK
home. `WASTE_JAVA_BOOT_JDK` remains available to select a specific JDK.

**FFI reentrancy follow-up (2026-11-10):** The pinned OpenJDK Zero build now
generates exact Wasm call signatures from its 64 staged JDK modules and routes
matching native `ffi_call` requests through the shared process table with
`call_indirect`. This avoids entering `waste_kernel.call_scalar_v1` for those
JDK JNI calls while preserving the scalar bridge for unmatched signatures.
The generated 206-signature dispatcher compiles with warnings as errors, and
the integrated HotSpot archive target completes. After rebuilding the image
against the refreshed libc provider, repeated `-version`, classpath and
manifest-JAR smoke launches pass. The prior mutation trap was not reproduced;
broader callback and concurrent-GC stress is still required before accepting
the dispatcher and reentrancy path.

**Current startup result (2026-11-10):** The stale shared-v1 libc provider
contained the old pointer-returning `getcwd` wrapper while the kernel import
had moved to status-plus-errno semantics. Disassembly showed it selected null
when the new import returned success (zero). Rebuilding and explicitly
installing shared-v1 libc fixed the mismatch. Rebuilding `java-zero-image`
against that provider produced a launcher that passed `-version` three times,
classpath `HelloSimple` three times, and manifest-main `HelloSimple.jar` three
times in fresh native runner sessions. All six Java program runs printed
`hello from Java`; all nine sessions exited successfully. Earlier
`waste_kernel.call_scalar_v1` mutation traps are not reproduced by this set;
this dated smoke checkpoint preceded the concurrent-thread and constrained-GC
acceptance recorded later. The resource-JAR probe exposed that the WASTE-specific Zero entry
wrapper sent every native method to the generic native handler, even when the
method was a signature-polymorphic method-handle intrinsic with its own
generated interpreter entry. Routing `is_method_handle_intrinsic()` through
that entry fixed the failure. The rebuilt image passes `-version`, a
classpath-loaded `HelloSimple`, a manifest-main `HelloSimple.jar`, and a fresh
compressed `HelloWaste-resource.jar`; the latter reads `/greeting.txt` and
prints `resource from Java`. The subsequent installed-package gate adds a Java
`Files.writeString`/`readString`/`delete` probe. These targeted launches
establish basic class, manifest, resource and filesystem paths, not general
Java I/O or full JAR compatibility.

**Runtime image budget (2026-11-12):** The installed VFS contains
308,615,240 regular-file bytes across 1,243 files, as recorded by the current
`java-audit`. This includes the
134,757,744-byte target `lib/modules` and 6,843,357-byte WASTE launcher, plus
runtime configuration, security data, notices and existing system files.
The installed tree is below the 384 MiB engine VFS ceiling; the default
per-session writable backing limit remains 128 MiB. The package builder omits
JMods, `src.zip`, static archives and symbol maps. It installs the target JDK
image from `images/jdk` and replaces its generic launcher with the separately
linked WASTE launcher.

The matching runtime package installs through the `java` component in `vfs.py`
at `/usr/bin/java` and `/usr/lib/jvm/waste-openjdk-21`, with shared-v1 libc.
The installed launcher discovers that image without an environment override.
`make -C src/aux test-java WASM_RUNNER=../../build/cli-rt/wasm` defines the
canonical version, classpath, compressed manifest JAR/resource, filesystem,
four-worker monitor and invokedynamic lambda/stream gates. The current native
`test-java` run passed version, class, resource JAR, file I/O, threads, monitors,
lambdas, ProcessBuilder, stderr, child termination, Graphviz and pipes. A prior
HotSpot Symbol refcount underflow was not reproduced by the refreshed launcher
sequence. The `java-audit` executed on 2026-11-14 reports the host boot JDK
ready at `/usr/lib/jvm/java-21-openjdk`, the target image built and installed,
and 308,717,559 regular-file bytes across 1,252 VFS files. The matching
`java-runtime-audit` passes with 261 packaged files, 283 resolved imports and
867 static JDK exports. Audit readiness does not establish runtime execution;
the native and browser acceptance gates above provide that evidence.
The runtime package stages the full target `images/jdk` module image and substitutes the
separately linked WASTE launcher; this avoids shipping jlink's generic launcher
or the smaller java.base-only intermediate. Broader Java I/O compatibility,
JNI callback reentrancy, unsupported OS hooks, browser-memory measurement,
Unicode font fallback and renderer compatibility beyond the completed Graphviz
large-pipe stress remain open.

Created: 2026-10-30.

## Initial implementation

The added dependencies are checked out as `submodules/jdk21u`,
`submodules/libffi`, `submodules/plantuml` and `submodules/libexpat`.
Reviewed input pins and the initial package targets live in `src/aux/java/`;
see its [README](../src/aux/java/README.md) and
[source/capability audit](../src/aux/java/capabilities.md).
`java-source` stages tracked snapshots under `build/aux/java/` without changing
the dependency checkouts; repeating it leaves matching staging untouched.

`java-audit` records actual tools, bundled dependencies, source-tree footprint
and configured limits. Host JDK 21 is installed and detected from `javac`,
then checked as one coherent installation with its `java` and `jlink` tools.
Clang and the existing repository fallback LLD are available.

`test-java-abi` runs 28 canonical WAST assertions over real compiled C and a
guest DSO with mixed-signature calls, nested callbacks and blocking sleeps.
The companion worker scenario runs those same artifacts plus the existing
launcher assertion. These are single-thread baseline checks, not dynamic FFI,
TLS runtime or pthread acceptance. A separate compiled C atomic executable
now passes 24 canonical assertions natively and in the production worker
(25 including the launcher). TLS code generation and link results remain
separate evidence in the compiler probe report.
A third compiled executable verifies the public libc word-wait wrappers with
16 canonical assertions (17 with the browser launcher), including a timed wait
and preserved errno.

### Stage 1 thread contexts and scheduler foundation

`native_process_capsule` now separates its initial thread's invocation state
into `native_thread_execution`: local TID, root entry/arguments, pending syscall
results, run/wait state and the owned root/provider continuations. Image,
module/provider bindings, virtual regions and loaded libraries remain process
resources. Continuation teardown precedes destruction of its borrowed process
providers. Driver selections include both PID and local TID.

The kernel now retains bounded per-thread `posix_thread_context` records for
syscall waits, masks, delivered signals and recursive-abort guards. IDs are
monotonic, never recycled, and refuse overflow; admission is bounded by
`POSIX_KERNEL_THREAD_MAX` (currently 64 per process). Context removal cancels
only that thread's wait and releases its lock-file reference. Record-lock
deadlock checks include nonselected thread waits. Process descriptor cleanup
cancels all contexts; driver deadlines include every thread and process alarm.
Pending process signals, dispositions, descriptors and alarms stay shared.

Process-owned thread records retain evaluator states for every enrolled module.
Selection transfers frame-buffer, saved-call and non-local-jump ownership at
ordinary return boundaries without allocating or copying memory/tables/ordinary
globals. The binary loader identifies explicit compiler stack/TLS ABI globals;
admission checks their mutable-i32 aliases across providers and selection saves
and restores their values. Conflicting private stack globals are rejected.
Module growth reserves every thread's slots before publication, including PIC
library loading. `dlclose` rejects both selected and dormant provider activations
and releases finished inactive states before freeing an engine.
Failed first-thread admission rolls back its graph enrollment; removing the last
sibling releases dormant graph slots so single-thread module loading does not
retain an obsolete ABI alias constraint.

The driver now selects `(pid, tid)`, rotates processes before thread cursors,
runs siblings while a thread blocks, and retains a completed noninitial entry's
result while scheduling its siblings. Fork retains only its calling thread's
identity and invocation. Session completion marks all thread records terminal
and cancels their kernel waits. These internal APIs currently take stack/TLS
storage from their caller; no guest pthread API has been enabled. Stack/TLS
allocation, directed signals, guest lifecycle bindings/cleanup/cancellation,
exec policy, resource accounting and compiler-profile acceptance remain open.

The earlier ownership extraction passed the following gates, with evidence
under `build/engine/logs/java-thread-state-*`. The newer context/scheduler gates
are recorded immediately below; do not infer new coverage from these old totals:

| Gate | Evidence |
| --- | --- |
| Native lifecycle/checkpoint/exec/continuation | 134 lifecycle checks, 32 checkpoint checks, 63 exec-matrix checks and 43 continuation checks, with native ASan/UBSan. Fork regressions cover independent thread invocation values and retained explicit memory aliases. |
| Native command embedding | 7,275 API checks, 44 resource-ownership checks, and all 90 allocation-failure points with 406 checks. |
| Native direct start and terminal sessions | 366 direct-start checks; 71 process-group and 120 terminal-descriptor checks. |
| Production browser worker | 28 compiler/DSO assertions plus the launcher assertion pass using the rebuilt page. |
| Actual offline Chromium | All 26 installed executor regressions (1,486 assertions), wait/clock/signal and terminal sessions, guest-launcher interruption and real `file://` DOM/worker boot pass without external runtime requests. |

The native exec-matrix gate previously linked x86-specific freestanding math
into its host executable. Its build now uses host headers/libraries, matching
the other native gates and working on the audited AArch64 machine.

Stage 1 remains open for compiled-thread ABI acceptance, exec/sibling
transitions and execution-storage accounting. Live import admission and
an initial CPU-bound process/thread fairness gate are now implemented below.
The remaining stage-0 ABI/profile and FFI decisions also remain open.

The private lifecycle probe now performs 198 checks, including real linked
Wasm calls on two distinct C-stack/TLS contexts, independent timers and signal
masks, nonselected lock wait/deadlock edges, admission limits/stale IDs, provider
growth, PIC load/unload and ordinary-return scheduler selection. It passes
native ASan/UBSan. Its browser C build runs the identical authored probe:

```sh
make -C src/cli-rt process-lifecycle
make -C src/html-rt process-lifecycle-probe
node src/html-rt/test/process-lifecycle.cjs
```

This verifies internal thread ownership and initial scheduling; it does not
establish compiled guest pthreads or complete stage 1. Current context evidence
lives under `build/engine/logs/java-thread-context-*` and
`build/engine/logs/java-thread-scheduler-native.log`.

The earlier context/scheduler rebuild passed these gates:

| Gate | Current evidence |
| --- | --- |
| Native and browser C lifecycle probe | The same 198 checks pass natively with ASan/UBSan and in `process-lifecycle-check.wasm`, including a real PIC provider suspended across thread switches. |
| Native broader regression | 63 exec-matrix, 24 exec-lifecycle, 43 continuation and 32 checkpoint checks pass; all 340 kernel and 10 select tests pass, along with i32 smoke and the 26 installed executor regressions. |
| Native embedding and terminal sessions | Public API gate, 44 resource-ownership checks, all 90 allocation-failure points/406 checks, 366 direct-start checks and readiness/timing/process-group/terminal-descriptor sessions pass. These allocation probes cover existing session paths, not thread-admission allocation rollback. |
| Java compiler baseline | Native canonical compiler/DSO WAST passes all 28 assertions; production worker passes the same assertions plus its launcher assertion (29 total). |
| Actual offline Chromium | Rebuilt `bash.html` passes all 26 installed executor WAST files/1,486 assertions, wait/signal/clock and terminal sessions, launcher interruption and actual `file://` DOM/worker boot without external runtime requests. |

The continuation lifecycle gate also exposed incorrect error categorization:
invalid/wrong-engine/consumed resumes were rejected as resource failures. They
now return traps; actual snapshot-allocation failures remain resource errors.

### Live admission, joins and completion

Internal thread creation can now run from a live guest import without changing
the selected evaluator/kernel context. Entry arguments are checked before
publication. Context switching and evaluator destruction still reject live C
activations. Admission also skips inherited provider tombstones rather than
mistaking a retired binding for an engine to enroll.

Join state contains copied TIDs and an exclusive joiner claim. The engine
detects self-joins and longer join cycles before publishing a wait edge, keeps
completed results until consumption, and releases a terminating/canceled
joiner's claim without detaching its target. Internal join waits stay inside
the shared driver; they are not reported as browser input. Detach preserves a
running thread and reaps its finished record after another context is selected.
The embedded initial record remains a terminal tombstone when joined.

An explicit thread-exit request returns through the ordinary yield path and
is consumed once by the driver, after guest C calls have returned. It releases
the thread's active evaluator frames and leaves peers runnable. The last thread
completes the process with status zero. Application-entry return and fatal
process termination stop every sibling and cancel all kernel waits. Public
pthread entrypoints, guest stack/TLS allocation, destructor/cleanup callbacks
and deferred cancellation remain unimplemented.

`src/engine/test/thread-lifecycle.c` adds 68 native sanitizer checks over actual
Wasm guest calls, including four CPU-bound parent threads and a separate peer
process. Controlled pump checkpoints show process turns alternate before thread
cursors, while all workers complete. The same authored C probe has a browser
build. `src/cli-rt/test/thread-failures.c` exercises every allocation on the
current live-admission path (four points) and provider slot growth for two
suspended contexts (two points), with 62 checks. It verifies rollback, caller
continuation, no consumed handle, no retained tracked allocations and reuse of
the same store. This does not cover future stack/TLS or synchronization storage.

```sh
make -C src/cli-rt thread-lifecycle
make -C src/html-rt thread-lifecycle-probe
node src/html-rt/test/process-lifecycle.cjs build/html-rt/thread-lifecycle-check.wasm
```

Validation for this step passes in both C runtimes: 68 lifecycle checks and
the existing 198 context checks. Native allocation injection passes all six
measured failure points/62 checks. The wider native sanitizer/embedding gates
remain green, the compiler/DSO worker scenario passes all 29 assertions, and
actual offline Chromium passes the 26 installed executor files/1,486 assertions
plus wait, clock, signal, terminal and launcher-interruption sessions without
external requests. Evidence is under `build/engine/logs/java-thread-lifecycle-*`.
This closes the internal live-admission/join/exit probes; stage 1 still requires
execution-storage accounting, exec/sibling transactions and compiled-thread ABI
acceptance. It does not establish guest pthread, atomic or JVM support.

### Session thread-slot budgets

Each retained thread record now owns one session charge, independently of
process slots and shared page/file backing. The initial record is charged once;
fork reserves one charge for its calling thread rather than copying sibling
charges. Completed joinable records and zombie child initial records remain
charged until join/process reaping. Detached reaping and session teardown
release charges. Admission allocation failure rolls back its reservation and
fresh-store startup failure restores exactly one initial charge.

Host ABI 1.1 adds `waste_session_set_thread_limit` and
`waste_session_thread_usage` without altering the 1.0 native C options/result
layouts. The browser adapter negotiates `maxThreads` through the versioned
reserved options word at byte 40 and reports its peak at result byte 316;
ABI 1.0 calls retain zero reserved fields and their original feature mask.
The default session limit is 1,024 retained records, with the existing hard
64-record per-process bound. Runtime quota exhaustion has a distinct thread
limit cause and preserves output/files for inspection. These host features do
not expose guest pthread creation or claim a byte budget for evaluator storage.

The portable lifecycle probe now has 79 native/browser checks. Native allocation
injection additionally verifies thread-charge rollback at all four admission
allocation points and both two-thread provider-growth points. Public C and
standalone browser/worker tests exercise a real compiled Awk `system` call:
`maxProcesses = 2, maxThreads = 1` reaches the thread limit before creating a
child, while allowing two thread slots succeeds and reports a peak of two.
ABI 1.0 reserved-field behavior is checked. The retained-artifact branch was
later found to be skipped by space-separated test arguments; its argument
handling and actual artifact coverage are corrected in the word-wait step below.
Current evidence is under
`build/engine/logs/java-thread-quota-*`.

Verification passes for 79 lifecycle checks in each C runtime and 70 native
allocation/charge-rollback checks across the six measured failure points.
The wider native regression/embedding gates, the current
standalone browser/worker consumers, packaged AWK/M4/DOT consumers, a separately
compiled native-package consumer and both actual offline Chromium pages pass.
The browser shell retains its 26 executor files/1,486 assertions and the Java
compiler/DSO baseline remains green. Host JDK audit still reports ready.
Exec/sibling commit policy, remaining thread-owned storage accounting and the
compiled guest pthread/TLS profile remain open; JVM and PlantUML are not built.

### Exec commit and sibling teardown

Image commit now prepares replacement module/startup/brk/guard/stack and
resident-DSO region arrays before changing the original layout or candidate
memory access callback. Allocation or layout rejection preserves the caller,
siblings, waits, join claims, close-on-exec descriptors and caught signal
dispositions. Successful commit discards old thread evaluator states, cancels
all waits and collapses both execution and kernel lists to the caller. A worker
calling exec moves into the embedded initial slots, retaining its TID and mask,
the next-TID cursor and process alarm. It transfers its existing session charge
and releases sibling charges, so replacement works with a one-record limit.
WAST-handler replacement uses the same commit boundary and signal reset.

The shared private lifecycle probe now passes 128 checks in both C runtimes.
New cases drive actual guest exec yields from a worker with either a sleeping
or already-exited initial thread, failed exec followed by both original
continuations completing, handler replacement with a sibling wake result,
invalid-layout retry and one-slot quota replacement. Native allocation
injection passes 106 checks across four admission, two provider-growth and two
exec-region allocation points; both exec allocation failures preserve and
resume the original two suspended guest contexts. Evidence is under
`build/engine/logs/java-thread-exec-*`.

The broader native exec/continuation/checkpoint, kernel/select/signal, embedding
and terminal gates pass, including the 198 context checks and all 26 installed
executor regressions. Current standalone browser/worker consumers,
the production-worker compiler/DSO scenario and both
actual offline Chromium pages pass. The Bash page retains 1,486 executor
assertions and its wait/signal/terminal/launcher checks without external
requests. Native Java compiler/DSO WAST remains green and the host JDK audit
reports ready. These gates establish the commit/rollback behavior described
above; they do not establish threaded guest libc or a running JVM.

At this milestone the loader still prepared dependencies in the resident
namespace. The next implementation step below isolates those objects and
verifies fresh thread admission after replacement. Stage 1, guest pthread/TLS
acceptance and the JVM/application stages remain open.

### Isolated replacement namespaces

Replacement loading now creates a private module/provider registry, memory,
table and kernel view. The loader temporarily selects that view while resolving
dependencies, then restores the original process before returning. Active
segments, relocations, GOT globals and table growth affect only the candidate.
Its image or WAST request owns all prepared objects; disposal and allocation
failure release them without publishing registrations or consuming a thread
slot. Final commit publishes the new namespace together with the image and
destroys the abandoned process graph. Library constructors run after commit;
the driver publishes the new selection before initialization can fault. WAST
handlers use a fresh libc context with matching allocator/environment/stdio
initialization instead of borrowing the previous image's libc.

Fork copies namespace registrations while retaining their canonical engine
identities, source root and parent call-binding storage. Evaluator/provider
clones still own the child's process state. A parent's dlclose or later exec
therefore leaves the child's inherited providers callable. Child dlclose
removes only its own inherited registration. Instance ownership is separate
from the existing shared immutable-code reference count. Checkpoints enumerate
every process namespace and graph. Legacy language definitions retain their
store/sandbox lifetime independently of these process-owned namespaces.

The portable lifecycle probe passes 157 checks natively with ASan/UBSan and in
the browser C build. It verifies data/relocation/table/global isolation after
dependency loading followed by a missing entry, both original threads resuming,
successful publication, constructors running exactly once after commit,
fresh thread admission against the replacement ABI aliases, parent unload and
repeated exec with a callable forked child, child dlclose/reaping, constructor
traps faulting the committed image and terminal PID exhaustion. Failed fork
admission no longer consumes a PID, and exhaustion never recycles a stale ID.

Native injection passes 992 checks over four admission, two provider-growth,
two exec-region, 91 namespace-preparation and seven namespace-fork allocation
points. Successful optional allocation fallbacks retain a complete candidate;
failed preparation and explicitly discarded candidates release all tracked
allocations and preserve the original suspended contexts. Fork failures restore
canonical ownership and process/thread reservations, and the same store can
retry. Evidence is under `build/engine/logs/java-exec-namespace-*`.

The wider native sanitizer/embedding, continuation/checkpoint, kernel/select,
signal and terminal gates pass, including all 26 installed executor files.
Current standalone browser/worker consumers, rebuilt
package consumers and a separately compiled native-package consumer pass.
Both final Chromium runs pass as actual offline `file://` pages: Bash retains
its 1,486 executor assertions plus wait/clock/signal/terminal and launcher
interruption checks, with no external runtime requests. The Java compiler/DSO
baseline passes natively (28 assertions) and in the production worker (29,
including its launcher assertion). Host JDK audit remains ready.

This establishes address-space and namespace preparation/commit ownership.
Arbitrary Wasm start functions and optional startup hooks still execute during
preflight; rollback of their external system effects is not established.
Yielding library initialization, complete thread-owned storage accounting,
compiled pthread/TLS acceptance and the later JVM/PlantUML stages remain open.

### Stage 2 atomic instructions and scheduler waits

The engine now carries Wasm memory sharedness independently of POSIX page
backing through text/binary parsing, validation, instantiation and strict import
matching. It implements all 67 standard SC atomic operations, including packed
RMW/compare-exchange, fence, wait32/wait64 and notify. Atomic memory arguments
require exact natural alignment; effective alignment, bounds, truncation and
integer wrap follow the instruction width. Atomic operations may use unshared
memory, but waits trap on it and notify returns zero after validating access.

Each instruction completes between scheduler checkpoints on the existing
single execution worker. Read/modify/write and compare/enqueue cannot be
interleaved by another guest context. Ordinary and atomic operations use the
same protected paged-memory APIs. This is not a host multicore implementation:
a future parallel backend must coordinate every shared access and memory
growth, including ordinary loads/stores and bulk/host memory operations.

Each thread owns one inline, bounded wait record. The copied memory/address
interest matches either the same memory object/offset or explicit shared-page
backing/offset. Notification commits once without comparing the word again;
expired deadlines cannot be notified. Finite waits use the existing aggregate
monotonic timer path. Unmap, backing replacement, lost read permission, exec,
thread/process completion and teardown invalidate or release wait identities
before reuse. The later synchronization-parking milestone below replaces the
initial all-indefinite scheduler error with an explicit cancellable parked wait.
Blocking synchronous callbacks and checkpoint capture/restore with live atomic
waits return unsupported instead of publishing an unusable continuation.

Current evidence is under `build/engine/logs/java-atomic-*`:

- All 245 canonical `atomic-memory.wast` assertions pass with native ASan/UBSan
  and through the actual offline browser. The first module's 221 assertions
  also pass in V8 using WASTE-encoded bytes (`make -C src/cli-rt atomic-reference`),
  independently checking opcode encoding and results against another engine.
- The same 216 private lifecycle checks pass in both C runtimes, including
  competing waiters, timeout/notify ordering, wait64/shared aliases, mapping
  reuse, then-current deadlock/fatal cleanup, clock rejection and checkpoint rejection.
  Existing allocation injection retains its 992 checks.
- The real Clang/LLD C11 shared-memory executable passes 24 canonical WAST
  assertions natively and 25 in the production worker including its launcher.
  The existing mixed-signature DSO baseline remains 28 native/29 worker.
- Actual `file://` Chromium passes all 27 executor files/1,731 assertions and
  its wait, clock, signal, terminal and launcher checks without external requests.

At this milestone stage 2 remained open for the versioned libc wait/wake
contract, matched threaded/legacy provider artifacts and compiled C/C++ publication across real
guest threads. These instruction and internal scheduling gates do not enable
guest pthreads, TLS initialization, a threaded C++ runtime or JVM execution.

### Versioned libc word waits

`waste/wait.h` and the installed shared libc now provide `waste_wait_word` and
`waste_wake_word` over scalar-typed `waste_kernel.wait_word_v1/wake_word_v1`
imports. Both runtimes reject incompatible declarations at load time. The
primitive uses the existing inline queue, with absolute monotonic or realtime
deadlines, negative error returns without errno changes, and caught signal
delivery before EINTR regardless of SA_RESTART. Realtime expiry uses its own
clock on each service, not a permanent monotonic translation. Missing clocks
and mapping invalidation complete explicitly. Synchronous callbacks cannot
consume a suspended invocation's notification. The full contract is in
[word-waits.md](word-waits.md); deferred pthread cancellation remains stage 4.

Evidence under `build/engine/logs/java-word-wait-*` establishes:

- 273 shared private lifecycle checks pass in native ASan/UBSan and browser C,
  including actual mixed Wasm/libc peer wakeups, absolute deadlines, realtime
  movement, caught signals, missing clocks, mapping reuse and nested callbacks.
  The existing 198 context checks and 992 allocation-failure checks pass too.
- All 22 portable raw ABI assertions pass natively. The production worker uses
  the same script with an injected clock and explicit timer resume. The
  compiled public-wrapper probe passes 16 canonical assertions in native
  Bash and 17 with the browser launcher, including a real timed wait and errno.
- The wider native sanitizer, continuation/exec/checkpoint, kernel/select/signal,
  embedding and terminal gates pass. Current package/standalone consumers and
  actual offline command-page execution also pass.
- Actual offline Chromium passes the new 22-check word-wait timer/resume
  contract, all 27 executor files/1,731 assertions and the existing wait,
  signal, terminal and launcher sessions without external runtime requests.

The legacy-artifact test now accepts both `--legacy-engine PATH` and
`--legacy-engine=PATH`, rejects unknown arguments and prints explicit evidence
when that branch runs. Earlier space-separated invocations had skipped it;
the historical retained-artifact claims above have been corrected. Actual ABI
1.0 direct/worker execution, version negotiation, rejection of unsupported
thread limits and reuse now pass using the retained command artifact with a
matching libc snapshot. The engine SHA-256 is
`64f7fb9b6e548093e9ec497847b463ef367857715d58e06f4744f2915e5dcc5e`;
the libc SHA-256 is
`48d255592c4d01cf5c7ca136076544064fb2b75ebb8713219f3d64e515345c81`.
This does not claim that an old engine can import new kernel capabilities.

The new public headers and their installed libc signatures pass the focused
provider check. The full `guest-sdk-check` currently fails on OpenSSL public
declarations outside its registered libc/ncurses provider set; it is not green.
The provider probe also now uses the available repository fallback linker
explicitly instead of assuming the Clang driver can find wasm-ld in PATH.
At that milestone matched provider profiles, compiled-thread publication and
stack/TLS allocation remained open. The next step establishes the profiles.

### Matched legacy and shared-memory providers

`LIBC_PROFILE=legacy` retains the existing libc paths and memory type.
`LIBC_PROFILE=shared-v1` builds the same sources into separate objects and
installs matching shared-memory providers under `/lib/waste/shared-v1/` and
`/usr/lib/waste/shared-v1/`. The executable's typed runtime memory import
selects its process profile before dependencies load. The loader preserves
strict memory matching and resolves shared dependencies only in the selected
directories. The installer rejects wrong-profile artifacts before publication.
See [guest-memory-profiles.md](guest-memory-profiles.md) for the contract.

Opposite-profile DSOs fail before guest segments, table growth or constructors
can modify the process. Failed exec preserves the old graph and siblings;
successful exec can switch profiles. Fork retains its own profile and provider
graph even after its parent execs another profile. The shared libc omits the
five legacy mutex no-op implementations; the mutex milestone below replaces
them with actual synchronization in shared-v1.

Evidence under `build/engine/logs/java-shared-profile-*` establishes:

- Both compiled profiles complete the 28 typed-call assertions and two
  opposite-profile DSO rejection assertions in native Bash. The shared DSO
  compiles as C++ with an atomic counter. The three existing compiler, atomic
  and word-wait scenarios still pass. At this milestone a negative compile
  probe verified unavailable mutexes; it now checks mutex availability and
  rejects the still-unimplemented condition-variable calls instead.
- Each production-worker scenario passes 31 checks including its launcher.
  Actual offline Chromium passes both scenarios, all 27 executor files/1,731
  assertions, the 22-check word-wait session and existing terminal/launcher
  sessions without external runtime requests.
- The shared lifecycle probe passes 300 checks natively with ASan/UBSan and
  in browser C; the context probe retains its 198 checks. Allocation injection
  passes 1,019 checks, including all 94 measured exec-preparation allocation
  points. New cases cover missing/wrong-profile dependencies, rollback,
  constructor count, forked provider ownership and parent/child exec selection.
- Both installed library aliases match their build artifacts with mode 0644;
  unchanged builds reuse both profiles. Current standalone embedding consumers
  and the retained ABI 1.0 engine with its matching libc snapshot pass.

This closes the profile-artifact item, not stage 2 acceptance. Publication
between actual compiled guest threads, thread-owned stack/TLS allocation,
thread-safe libc and all later pthread/JVM/PlantUML gates remain open. C++
compilation here does not establish a threaded C++ standard library.

### Native TLS template execution

`test-java-tls-template` now compiles C TLS into an executable and C++ TLS
into a real shared-v1 DSO. It explicitly exports the linker-generated
`__tls_base`, `__tls_size`, `__tls_align` and `__wasm_init_tls` interface.
The observer initializes two aligned copies per module, mutates each,
reinitializes one from the retained passive template and reads the other's
unchanged storage. Sleep/resume occurs between mutations and observations.
Canonical WAST checks initialized 32/64-bit values, zero-filled storage,
alignment, template bounds, surrounding guards and independent module state.

The official Make target passes all 115 assertions in native Bash. The
production-worker scenario executes the same compiled bytes and passes 116
checks including its launcher. Actual offline Chromium also passes those
116 checks, both 31-check memory-profile scenarios, the 27 executor files/1,731
assertions and existing wait/terminal/launcher sessions without external
runtime requests. The installed corpus audit and Python/JavaScript/shell
checks pass. Evidence lives under
`build/engine/logs/java-tls-template-*`; compiler commands, actual interfaces
and diagnostics are retained in `build/aux/java/tls-probes/report.json`.

At that milestone the [native TLS contract](guest-tls.md) identified the next
ownership change: preserve one initialized module-local base per thread,
including every provider. The internal admission API then accepted one base
and rejected distinct TLS aliases; the following step extends it. Fixed probe
buffers and explicit initializer calls
do not implement storage allocation, automatic startup, keys, errno or dynamic
C++ TLS lifetime. Stage 0's combined ABI probe/decision item and stage 3 remain
open until those requirements and the remaining FFI/layout choices are met.

### Per-module TLS context switching

Thread module slots now retain each module's ABI TLS global and its thread's
saved base. Selection captures all live values before restoring the target
graph, without allocation. Stack aliases retain one C stack per thread;
ordinary module globals and process memory remain shared. The internal
`native_store_create_thread_with_tls` API accepts exactly one prepared binding
per distinct TLS global. It rejects missing, duplicate, foreign or non-TLS
bindings before publishing an ID. Its single-base predecessor preserves its
checked alias-only behavior.

A new provider alias inherits the current live base and every dormant saved
base. Loading an independent TLS template after peers exist still rejects
admission until storage/init for every thread can be prepared. Fork retains
only its caller, clones the live defining globals and later enrolls child-owned
objects. Parent selection does not modify the child's bases. Supplied TLS
storage remains owned and initialized by the internal caller; automatic
allocation, guards, initialization transactions and public pthreads remain open.

The portable private gate now embeds actual C and C++ compiler output. Each
module executes native TLS accesses and volatile C stack locals across blocking
imports on two evaluator contexts. Resumption preserves its own initialized
TLS and C frames while both threads update the same ordinary module counter.
Separate cases cover explicit aliases, invalid binding sets, failed growth,
forked admission and join teardown. Build inputs and generated guest bytes
live under `src/engine/test/java-runtime/` and
`build/engine/test/tls-context/`; both C probes consume the same bytes.

The new prepared-context allocation probe measures all five allocations for
its two-module graph and injects failure at each. Failed admission retains no
partial graph, consumed TID or extra quota charge; the same store subsequently
admits and selects the full graph. This covers context storage, not future
stack/TLS allocation. Multi-context checkpoints now reject explicitly before
modifying an old snapshot or live state because the snapshot implementation
does not retain dormant frames, TLS caches or join records.

Current evidence under `build/engine/logs/java-module-tls-*` establishes:

- 355 lifecycle checks pass natively with ASan/UBSan and in the browser C
  probe, including actual C/C++ TLS/frame suspension, forked module globals
  and checkpoint rejection. The existing process/context probe retains its
  198 checks in both runtimes.
- Native allocation injection passes 1,063 checks over four single-base
  admission, five prepared-TLS admission, two provider-growth, two exec-region,
  94 exec-preparation and seven fork-snapshot allocation points. No thread
  allocation or quota charge remains after teardown in these measured paths.
- Native i32, continuation, checkpoint, exec, kernel/select/signal, embedding,
  terminal and direct-start gates pass. Current standalone Node/worker
  consumers and the retained ABI 1.0 engine with its matching libc pass.
- All six compiler scenarios pass against the rebuilt native command: typed
  DSO, atomics, word waits, both memory profiles and explicit TLS templates.
  Actual offline Chromium passes both 31-check memory-profile scenarios, the
  116-check template scenario, all 27 executor files/1,731 assertions and
  existing wait/terminal/launcher sessions without external runtime requests.
  The standalone command page also passes its actual `file://`/Blob-worker
  AWK/M4/DOT, cancellation/reuse and SVG-parity gate without external requests.

This establishes prepared internal TLS contexts and emitted compiler-frame
preservation. It does not complete stage 3: automatic storage, main-thread
initialization ordering, dynamic TLS admission, errno, keys/destructors,
thread-safe libc and public pthread/C++ runtime acceptance remain open.

### Engine-owned stack and TLS arenas

`thread_storage.c` adds internal arena preparation and ownership transfer.
Preparation validates wasm32 bounds, stack/guard sizes and power-of-two TLS
alignments, chooses a nonoverlapping sparse address range and prepares all
metadata and backing before publication. Existing memory objects, backing
references, unrelated waits and `memory.size` retain their identities. Stack
and TLS pages are committed and charged to the session page budget; guard
pages have no backing. Zero guard sizes and alignments larger than a Wasm
page are supported. VMAs remain ordered when multiple arenas allocate downward.

The prepared arena is process-owned until successful thread admission transfers
it to one TID. Template initialization is still the caller's responsibility;
the compiled ownership probe now discovers actual linker sizes/alignments and
initializes the engine-allocated candidate TLS blocks before transfer. Public
pthread creation remains disabled. Admission failure leaves the arena available
for cancellation or retry, and an owned arena cannot be attached twice.

Guards produce an explicit guest stack fault. Compiler stack-pointer writes
also check the selected arena's bounds and 16-byte alignment before changing
the global, catching decrements that skip a guard page. Normal data access
does not walk the arena list. Guest unmap and guard removal cannot dismantle
an owned arena; stack/TLS data protections can change. Reaping compacts the
resulting VMA fragments and releases backing without allocating, after the
evaluator has left the stack. Join, detached reaping, fatal teardown and exec
have separate ownership checks. Arena release invalidates word waits before
address reuse. Fork clones arena metadata and retains COW backing with the
calling thread's ownership; other copied stack bytes remain process storage.

Prepared or owned arenas make checkpoint capture/restore explicitly unsupported
until their ownership is included in snapshots. Rejection preserves an older
snapshot and the live process. This is separate from allocation rollback,
which prepares replacement metadata without modifying the original layout.

The native and browser C private gates pass the same 406 lifecycle checks and
the existing 198 process/context checks. Native allocation injection passes 1,167 checks, including
all nine arena-preparation allocations and eight owned-arena fork allocations.
New cases verify backing quotas, unchanged memory/layout on failure, same-store
reuse, multiple arenas, large TLS alignment, guard skipping, compiled C/C++
frames, fork COW, join/detach/exec/fatal teardown and wait invalidation/reuse.
Evidence is under `build/engine/logs/java-thread-storage-*`.

The wider native i32/continuation/checkpoint/exec, kernel/select/signal,
embedding, terminal and direct-start gates pass. All six canonical compiler
scenarios pass against the rebuilt native command. Rebuilt standalone Node
and worker consumers pass, including the actual retained ABI 1.0 engine with
its matching libc. Actual offline Chromium passes both memory-profile
scenarios, the 116-check TLS-template scenario, all 27 executor files/1,731
assertions and existing wait/terminal/launcher sessions without external
runtime requests.

Automatic discovery/init on the live guest create path, main-thread TLS before
constructors, user-supplied stack attributes, errno/destructors, dynamic TLS
loading and thread-safe libc remain stage-3/4 work. This arena backend does
not close the public pthread, JVM or PlantUML acceptance boundaries.

### Automatic secondary-thread TLS initialization

Internal live creation now discovers each distinct module's exported TLS
metadata, validates its initializer and prepares an engine-owned arena. The
creator retains its live evaluator/stack/TLS context while a private candidate
runs the linker initializers through ordinary driver yield/resume. Pump yields
retain the module cursor and evaluator continuation. Worker entry and the
returned handle wait for every template to complete. Empty templates and
concurrent creators retain independent bases, plans and completion results.
An explicit internal pending result is separate from negative errno, so thread
quota/ID-exhaustion EAGAIN cannot turn into a creation wait.

Initializer validation permits module-local direct calls and template/relocation
effects, rejects host services, indirect calls, memory growth, table/segment
mutation and ordinary global writes, and confines memory writes to the owned
arena. Completion validates the planned TLS base and restored stack pointer.
Failed initialization discards candidate state without shared writes escaping;
allocation errors return ENOMEM to the original creator. Defining modules stay
pinned through the whole phase. Creator exit/removal cancels an unpublished
candidate; exec destroys all old plans at commit. Caught handlers are deferred
during the phase, while fatal process signals and host cancellation remain live.
Private post-admission TIDs consumed by failed initialization are never recycled.

The native ASan/UBSan and browser C probes pass the same 488 lifecycle checks,
including actual compiled C/C++ template initialization, pump/resume,
simultaneous creators, failed initialization/retry, module pinning, creator
removal, cancellation, fatal signals, exec and limit rejection/retry. Native
allocation injection
passes 1,576 checks, adding all 14 warm automatic-admission, 18 cold
admission/materialization and three initializer evaluator allocation points to
the existing ownership gates. The separate
198-check context probe remains green. Evidence is under
`build/engine/logs/java-auto-tls-*`.

The wider native continuation/checkpoint/exec, kernel/select/signal, embedding,
terminal and direct-start gates pass. Current standalone Node/worker consumers
and the retained ABI 1.0 artifact pass. Both actual offline Chromium pages
pass; Bash retains all 27 executor files/1,731 assertions, both memory profiles,
the 116-check TLS-template scenario and existing wait/terminal/launcher sessions
without external runtime requests.

This closes internal automatic secondary-thread template startup. Main-thread
TLS before libc bootstrap/constructors, public pthread entrypoints/attributes,
thread-local errno, keys/destructors, dynamic TLS loading and thread-safe libc
remain open. The stage-3 checklist and JVM/PlantUML acceptance remain incomplete.

### Main-thread TLS startup and constructor ordering

Shared-v1 images with TLS now prepare an owned guarded main stack and distinct
blocks for every preloaded module. Initial metadata/arena preparation completes
before start returns; TLS code runs through the invocation driver's ordinary
pump/resume path. Preloaded DSO constructors are deferred, and imports of the
temporary resource stack are rebound to the executable's stack global before
graph admission. Private conflicting stacks still fail validation. The current
main stack commits 1 MiB plus TLS/padding, with an unbacked 64-KiB guard; legacy
image startup remains on its existing profile.

TLS completion precedes the deferred startup hook, executable data relocator,
allocator/environment/stdio bootstrap, preloaded DSO constructors and CRT entry.
Exec uses the same phase after publishing its replacement namespace. Metadata
failure at fresh startup restores the empty store and original kernel.
Post-commit TLS/bootstrap/constructor traps now take the ordinary process
completion path, retaining the trap category and status 127, so the abandoned
exec caller cannot resume. Cancellation and fatal signals remain effective
during pending TLS initialization.

Both C runtimes pass the same 517 lifecycle checks and the separate 198 context
checks. New production startup cases verify two module TLS blocks and exact
hook/bootstrap/constructor ordering, pump/resume, preflight rejection, traps,
cancellation, fatal signals and exec. Native allocation injection passes 1,877
checks, including all 50 main-TLS graph/code/arena preparation allocations.
The actual compiled C constructor observes initialized/zeroed/aligned native
TLS exactly once before main. Canonical template WAST now has 123 assertions
(124 with the worker launcher), retaining its alternate-copy C/C++ checks.

Standalone direct and worker consumers compare the complete compiled binary
observation stream with native output; the actual offline standalone Blob
worker runs that same comparison. The Bash file-page gate runs the 124-check
scenario alongside the two memory profiles, existing executor regressions and
wait/terminal/launcher sessions. Current evidence is under
`build/engine/logs/java-main-tls-*` and `build/aux/java/main-tls-probes/`.

Public pthread creation/attributes, errno, keys/destructors, thread-safe libc,
late-loaded TLS and general resumable loader hooks/constructors remain open.
These main-thread changes do not close the stage-3 checklist or the JVM and
PlantUML acceptance boundaries.

### Public pthread lifecycle and thread-local errno

Shared-v1 now exposes create, routine return/exit, self/equal, join and detach,
with stack-size, guard-size and detach-state attributes. Its `pthread_t` is a
64-bit non-recycled TID; attributes are 32 bytes with checked initialization and
reserved fields. The legacy profile keeps lifecycle unavailable. The versioned
kernel wire format and supported boundary are recorded in
[guest-threads.md](guest-threads.md). Condition/key layouts and the full
pthread ABI/conformance gate remain unfinished.

Shared CRT supplies a typed `(routine, argument) -> pointer` trampoline. The
kernel validates actual table types and the owning process graph, initializes
all module TLS on an owned arena, and publishes detached state before entry can
run. A start routine's DSO stays pinned throughout the live thread. Join prepares
its output range before consuming a result. Synchronous callbacks reject these
blocking operations. Worker return values now have an engine-owned result slot
independent of whether the host requested application return values; the first
compiled probe exposed and fixed their previous loss with a NULL host buffer.

The matching shared libc uses compiler TLS for errno and explicitly exports its
template metadata/initializer. Legacy libc retains its previous slot. Libc
pthread functions return positive error numbers without changing errno and
map backing exhaustion during create to EAGAIN. A failed create leaves its
eight-byte output ID unchanged. The shared compiler/DSO baseline now has a
separate canonical expectation for its eight-byte pthread_t; legacy still
checks four bytes.

The public compiled C/C++ probe passes 125 canonical assertions over attribute
values/errors, stable identities, return/explicit-exit joins, detached creation,
shared counters, stack locals across sleeps, separate module TLS/errno, DSO
unload protection and exactly one process-constructor invocation. Ten additional
raw ABI checks reject wrong signatures and legacy/raw contexts. The production
worker scenario has 136 assertions including its launcher. Native, standalone
direct/worker and the actual offline Blob worker agree on the complete binary
observation stream; the offline Bash page runs the canonical expectations.
The private gates pass 523 lifecycle checks in both C runtimes and the existing
1,877 native allocation-failure checks. Evidence is under
`build/engine/logs/java-pthread-*` and `build/aux/java/pthread-probes/`.

This enables the lifecycle substrate for audited shared guests. It does not
establish concurrent safety for malloc/stdio/environment or the other libc
globals. Libc locking, keys/destructors, deferred cancellation/cleanup, directed
signals, atfork, externally supplied stacks, exhaustive public-wire/COW failure
injection and full C++ runtime acceptance remain open. Stages 3–9 and the JVM/
PlantUML acceptance boundaries remain incomplete.

### Core shared-v1 mutex milestone

Shared libc now replaces the five legacy no-ops with normal, error-checking
and recursive mutexes, plus try/timed locking and type attributes. Objects are
32 bytes with eight-byte alignment, a 64-bit owner TID, recursion depth and
an atomic wait word. Acquire/release transitions protect publication; compare/
enqueue and unconditional unlock notification use the existing engine-owned
word queues. Pthread errors are returned directly and errno remains unchanged.
Static initialization, busy destruction, invalid attributes and ownership
are checked. Timed waits use absolute realtime deadlines, retry caught-signal
interruptions and recheck the mutex after notification.

`test-java-mutex` installs matching providers, checks compiler availability and
runs 98 canonical assertions over a C executable and C++ DSO. Four workers
contend while sleeping inside the protected update, check the counter and its
complement, time out against a held lock, then make progress through timed
and ordinary locking. The contract and commands are in
[guest-threads.md](guest-threads.md). Native evidence is under
`build/engine/logs/java-mutex-*` and `build/aux/java/mutex-probes/`.
The same 98 assertions pass through the native ASan/UBSan runtime (leak
detection disabled in this environment). The actual offline Bash worker passes
99 including its launcher, alongside the existing profile/TLS/lifecycle and
executor regression gates. Standalone direct/Node worker and actual Chromium
Blob worker consumers match the complete native 384-byte observation stream.
The page remains self-contained over `file://` with no external runtime requests.

The following allocator and stream milestones cover heap and FILE state.
The stage-3 audit still requires environment and other global-state
synchronization and forced-interleaving acceptance. Conditions,
rwlocks, once, cancellation, keys/destructors and the remaining stage-4 work
remain required before the Java runtime can build.

### Shared allocator and mutation-scope milestone

Shared libc serializes malloc/free/realloc, aligned allocation, heap-break
changes and mutable heap queries with a static mutex. Internal unlocked helpers
avoid recursive acquisition; startup initializes TID/TLS before allocator
bootstrap and rejects repeated shared heap initialization. Legacy keeps its
existing single-thread behavior.

Engine-owned per-thread mutation depth prevents peer-thread selection and
caught handlers while heap metadata is incomplete. Host pumps, bounded policy
checks and scheduling of other processes remain active. The versioned private
enter/leave imports validate process memory/control, balance and bounded
nesting. Guest calls and nonblocking self/notification imports remain valid;
other host operations, nonlocal exits and direct Wasm waits fail before effects
can be published. Private fork/exec/thread mutation and checkpoint APIs reject
a suspended mutation owner. Fatal process termination discards the scope;
host interruption stops the session without completing it artificially.

`test-java-allocator` passes 66 canonical assertions over a fragmented heap,
four C/C++ workers, complete payload preservation across waits/realloc, aligned
allocation, calloc, errno, errors and reclaimed-fragment reuse after teardown
without further heap growth. Private scope
probes force nested mutation across opcode pumps, caught-signal delivery,
cross-process progress, cancellation/deadline/resource interruption, fatal
signals, depth overflow/underflow and rejected effects. These bring the shared
native/browser lifecycle gate to 562 checks; the 1,877 allocation-failure
checks remain passing. Contract and commands are in
[guest-threads.md](guest-threads.md), with evidence under
`build/engine/logs/java-mutation-*`, `java-allocator-*` and
`build/aux/java/allocator-probes/`.
The 66 canonical allocator assertions also pass through the native ASan/UBSan
runtime (without leak detection). The actual offline Bash page passes 67 with
its launcher, alongside profile/TLS/lifecycle/mutex scenarios and all 27
executor regression files/1,731 assertions. Standalone direct/Node worker and
the actual Chromium Blob worker match all 256 native observation bytes;
retained ABI 1.0 execution/reuse and no-external-request checks still pass.

This completes allocator/core-lock bootstrap and pure-mutation scheduling.
The broader libc-state audit, TLS destructors/keys, complete synchronization,
C++ runtime, Java runtime image and PlantUML remain required.

### Shared stream-state milestone

FILE state now has one implementation in `src/aux/libc/stdio-streams.c` for
both profiles; shared-v1 adds recursive per-stream locking and public
flockfile/ftrylockfile/funlockfile. Complete reads, writes, line reads and
formatted records retain their stream lock across suspension, while other
streams and threads remain runnable. Short mutation scopes protect metadata
and lock publication; no mutation scope spans descriptor I/O or a wait.

The registry lock protects only list/refcount publication. Global flush takes
a pinned snapshot before acquiring individual stream locks. Close unlinks a
stream before releasing its base reference, retaining storage for concurrent
flush snapshots. Allocation/publication failures release unpublished objects;
bootstrap publishes standard streams only after complete preparation. Shared
error-message scratch storage now uses compiler TLS. These semantics and the
existing eager-output profile are documented in [guest threads](guest-threads.md).

Input seek/tell now accounts for unread/pushed-back bytes and discards prefetch
on successful seek, avoiding replay from a mismatched descriptor offset. The
package regression reads to EOF after rewind to verify that behavior. The
broader system gate also exposed stale socket errno and runtime-table imports
in older fixtures; their expectations now match the existing EOPNOTSUPP
wrappers and loader-coordinated process table.

`test-java-stdio` runs 138 canonical C/C++ assertions for recursive exclusion,
grouped log records, complete shared-input lines, independent streams during
blocked input, concurrent global flush/close, per-thread messages and logical
input positions. Two 128-KiB writes on a shared pipe-backed FILE retain complete
records across partial writes and backpressure. Legacy libc package/system
checks and the existing ABI/profile/TLS/lifecycle/mutex/allocator scenarios
also pass. Evidence is under `build/engine/logs/java-stdio-*` and
`build/aux/java/stdio-probes/`.
All 138 compiled assertions pass through the native ASan/UBSan runtime
(without leak detection). The actual offline page passes 139 including the
launcher and 71 legacy stdio/system checks, alongside the prior Java scenarios
and executor regressions. Standalone direct/Node worker and Chromium Blob
worker consumers match all 544 native observation bytes without external
runtime requests; retained ABI 1.0 execution still passes. The focused
libc/ncurses provider gate verifies 1,025 declarations/signatures, excluding
the separate OpenSSL declaration/provider audit.

The remaining libc-state audit (identity records and loader helpers), fork lock reinitialization and
deferred-cancellation cleanup are still required. This is not full C/POSIX
stdio or thread-safe-libc conformance, and no JVM/PlantUML completion is claimed.

### Exit-registration synchronization milestone

Shared libc protects exit-list publication and claim/removal with a normal
mutex plus mutation scope. Nodes are allocated before publication and copied/
retired before freeing or invoking a callback. Finalization restarts from the
head after callbacks so reentry and new registration cannot reuse a stale
cursor. A separate recursive dispatch mutex serializes competing finalizers
across callback suspension while the registry remains available to other
threads. The gate explicitly joins a registrar thread from an active callback.
Normal exit seals registration under the list lock after draining accepted
callbacks, before waiting for stdio. Return from main uses the same libc path
without a preliminary CRT flush, allowing callbacks to release peer-owned
streams before shutdown waits for them.

`test-java-exit` passes 130 compiled C/C++ assertions over concurrent claims,
once-only callbacks, nonoverlapping dispatch, selective/repeated/reentrant
LIFO behavior, errno, compiler-emitted DSO destruction and normal process exit.
Legacy adds 21 assertions over the same registry semantics with yielding
callbacks. A staged negative control without dispatch ownership records
cross-thread callback overlap, which the production observer rejects.
The companion admission scenario adds 12 assertions across return from main
and explicit exit while another thread owns a stream and attempts late
registrations. Accepted callbacks all run before admission closes; rejected
registrations return -1/ENOMEM and the stream is released for shutdown.
Restoring the preliminary CRT flush in a staged negative control makes this
same executable hit its deadline before producing observations.
Evidence is under `build/engine/logs/java-exit-*` and
`build/aux/java/exit-probes/`; the contract is in
[guest threads](guest-threads.md#process-exit-registrations).

Native ASan/UBSan passes the 130 compiled exit assertions and 12 admission
assertions, plus the complete libc package/system suites (leak detection
disabled). The actual offline page passes 131, 13 and 22 assertions for the
compiled, admission and legacy scenarios respectively, alongside all prior
Java scenarios and 27 executor regressions/1,731 assertions. Native, standalone
direct, Node worker and Chromium Blob worker consumers agree on the compiled
exit probe's 512 bytes and admission probe's 16 bytes without external runtime
requests. Retained ABI 1.0 execution and the 7,995-check native embedding gate
also pass. Negative controls live only under build/; installed production
providers remain unchanged by them.

Shared libc's plain `atexit` now retains code for callbacks obtained through
`dlsym`, keeping the lease until callback return. A final close is refused
while the registration is pending or executing; after an explicit drain it
succeeds. Claimed nodes remain on an owner-tagged list so fork can release
vanished peers' leases without following their stacks or invoking callbacks.
Pending callbacks remain private in each process. The new compiled pin probe
passes 38 canonical WAST assertions, including invalid-target rejection,
errno preservation, pending/running close refusal, both fork cases, once-only
draining, successful close and stale lookup rejection. Standalone, Node worker
and actual offline Chromium agree with native on all 144 observation bytes;
Chromium requests only the page and Blob worker and reports no host errors.
Run `test-java-exit-browser`; evidence is in
`build/java-process-atexit-{native,command,browser}.log`, the exit-probe report
and `exitPins` in `build/engine/logs/embedding-offline-results.json`.
The same 144-byte artifact passes the current ASan/UBSan native runner with
leak detection disabled (`build/java-process-atexit-sanitize.{bin,log}`).
After publishing the provider and refreshing the compact command package,
the installed JVM, direct command API and offline Chromium again pass both
automatic class-loader unload cycles and subsequent Java reuse. Evidence is
in `build/java-process-atexit-java-{native,command,browser}.log` and the
class-loader unload command/browser JSON reports.
The DSO CRT's local/scoped plain registrations and automatic finalization are
covered in the loader milestone below. C++ code/home ownership and callback
publication/fork admission now have the scoped-registration evidence below.
Arbitrary pointers hidden in callback arguments, cancellation during
finalization and broader libc/loader snapshot coverage remain open.

### Environment synchronization milestone

Both provider profiles now implement copied environment updates in place of
the success stubs. Shared-v1 protects API lookup, removal and publication with
a normal mutex and short mutation scope. Candidate allocation/free stays
outside that scope; writers recheck lookup and capacity after reacquisition.
Immutable copied strings are interned until image replacement so returned
values survive concurrent replacement/removal. The old pointer vector is
reclaimed after publication. Direct `environ` access and borrowed-string
mutation still require caller synchronization. `execv` takes a private vector
snapshot before entering the kernel and releases it on rejected exec.

`test-java-environment` passes 106 compiled C/C++ assertions over four workers,
long copied values, concurrent set/get/unset, duplicates, borrowed and empty
vectors, invalid names, errno, repeated-value heap reuse, bounded exhaustion
at both value and vector allocation, and exec snapshot allocation failure.
A child changes its private environment and execs a staged copy of the same
guest; the replacement observes those changes and the parent retains its own.
The legacy package fixture adds 27 assertions. Native ASan/UBSan passes the
compiled gate and full libc package/system suites with leak detection disabled.
The lifecycle, TLS, mutex, allocator, stdio and exit compiler scenarios also
pass against the new providers. Evidence is under
`build/engine/logs/java-environment-*` and
`build/aux/java/environment-probes/`; ownership and test instructions are in
[guest environment](guest-environment.md).

The actual offline Bash page passes 107 compiled and 28 legacy environment
assertions, alongside the prior Java scenarios and all 27 executor regressions
(1,731 assertions). Standalone direct, Node worker and Chromium Blob worker
consumers match the native probe's 416 bytes without external runtime requests;
retained ABI 1.0 execution and the native command-session gate also pass.
The focused libc/ncurses provider audit verifies 1,025 declarations/signatures,
excluding the separate unresolved OpenSSL declaration/provider audit.

This is quiescent fork/exec coverage. Fork lock repair, deferred cancellation,
locale/time/random/identity/loader state and the other pthread/JVM/PlantUML
requirements remain open. Unique historical environment values retain guest
heap until image teardown and stay subject to ordinary guest resource limits.

### Libc scratch, locale, calendar and random-state milestone

Shared-v1 now keeps strtok, numeric message, cursor-formatting, broken-down
time and pending dlerror state in compiler TLS. Reentrant time conversion
writes caller storage directly, with bounded Gregorian eras, negative epochs,
field normalization and transactional EOVERFLOW results. Locale records are
static immutable data; copied process-wide gettext domain selections use
short synchronized publication and retain interned names until image teardown.
Locale/langinfo declarations now have C linkage for actual C++ callers.

Rand transitions use atomic compare/exchange for one process stream, while
arc4random uses runtime entropy and aborts the guest on failure. Temporary-file
name counters are atomic and creation remains engine-owned O_EXCL. The audit
also exposed an embedding adapter mismatch: public entropy callbacks return
zero on success, but internal POSIX expects a count. The adapter now translates
success and rejects invalid positive statuses as EIO.

`test-java-libc-state` passes 130 compiled C/C++ assertions and 31 legacy
calendar/locale/message assertions. Native ASan/UBSan capability injection
verifies absent/error/invalid entropy, interruption/retry, successful entropy
and session reuse after abort. Contracts and commands are in
[libc state](guest-libc-state.md); evidence lives under
`build/engine/logs/java-libc-state-*` and `build/aux/java/libc-state-probes/`.
The existing compiler/profile/TLS/lifecycle/mutex/allocator/stdio/exit/environment
gates also run against these providers.

All compiler scenarios pass through the native ASan/UBSan runtime, along with
37 libc package files/1,077 assertions and 10 libc system files/55 assertions
(leak detection disabled). The actual offline Bash page passes 131 compiled
state and 32 legacy checks, the previous Java scenarios and 27 executor files/
1,731 assertions. Native, standalone direct, Node worker and Chromium Blob
worker consumers agree on all 512 observation bytes. Five injected entropy
cases also pass in the real Blob worker without external runtime requests.
Retained ABI 1.0 execution and the native command-session gate pass. The focused
libc/ncurses SDK audit verifies 1,026 declarations/signatures, excluding the
separate unresolved OpenSSL declaration/provider audit.

This retains the fixed UTF-8/UTC and identity-gettext profiles. It does not add
locale objects, timezone/DST databases, catalogs or complete rand/time/stdio
conformance. Identity records, loader initialization/unload, atfork, cancellation,
keys/destructors, remaining pthread/C++ facilities and JVM/PlantUML execution
remain required. Unique domain and environment histories retain guest heap.

### Process credential authority milestone

Real/effective/saved UIDs and GIDs and a bounded supplementary-group vector
now live in the process kernel. Libc queries and updates use scalar versioned
imports, so all threads observe one state and fork/exec retain it. Privileged
setters update all relevant IDs; unprivileged callers can only select real or
saved IDs. Exec saves effective IDs in its private candidate, preserving the
original tuple on rejected preparation. Group updates validate the full input
before publication, and existing directory/shm checks include supplementary
membership. `_SC_NGROUPS_MAX` reports the actual 64-entry bound.

Private identity helpers cannot override kernel IDs. Hostname fixture updates
copy their input, publish under a short identity mutex/mutation scope and
retire old storage after readers finish. Heap bootstrap resets fixture-owned
account/hostname state while retaining kernel credentials. The public C
shm_open wrapper now normalizes errors through a versioned kernel import;
legacy direct env.shm_open keeps its raw-error convention.

`test-java-credentials` passes 114 compiled C/C++ assertions over concurrent
group/hostname updates, a process-wide UID drop, privilege errors, supplementary
group permissions, per-thread errno and two fork/exec inheritance/isolation
cases. Private native kernel checks pass 360 assertions; the exec matrix passes
70 checks including saved-ID preparation/rollback. The native command-session
gate and its resource/allocation-failure guards also pass. The complete compiled
probe set passes with ASan/UBSan. Actual offline Chromium passes the shared
credential scenario (115 assertions) and its legacy companion (116), and the
standalone API/worker reproduce the native 448-byte observations. The installed
libc package/system tests pass with sanitizers; the focused libc/ncurses SDK
audit verifies 1,029 declarations (the full OpenSSL SDK audit remains separate).
Commands, ownership
and API limits are in [guest credentials](guest-credentials.md); evidence is
under `build/engine/logs/java-credentials-*` and
`build/aux/java/credential-probes/`.

Account record/cursor synchronization, resource-limit facade state, loader
ownership, complete file permission/ownership and set-ID execution semantics,
atfork/cancellation/keys/destructors and the JVM/PlantUML stages remain open.
This is process credential authority, not full Unix security conformance.

### Account snapshot and enumeration milestone

The image-local passwd/group/service fixture setters now copy strings and
member/alias vectors before publication. A short mutex/mutation scope owns
publication, interning and the process-wide enumeration cursors; allocation
and duplicate-candidate destruction remain outside it. Failed allocation
preserves the previous record and cursor. Shared-v1 non-reentrant result
structs use compiler TLS, and reentrant passwd lookup selects and copies one
immutable version, preserving caller buffers on ERANGE. Rewind permits one
successful enumeration claim across competing threads; exhaustion is a bounded
state rather than an incrementing counter. `getgrouplist` includes the configured
group when the requested user is a member, without duplicating the base GID.

`test-java-accounts` adds 107 canonical compiled C/C++ assertions, with 108 in
its production-worker scenario and 87 legacy assertions (88 with the launcher).
The full compiled probe set passes ASan/UBSan with these providers. A staged
negative control that borrows a caller's directory string reduces each worker's
32 valid lookups to zero, confirming ownership regression detection. The
installed libc package/system gates pass 1,105/55 assertions with sanitizers;
the focused libc/ncurses SDK provider audit verifies 1,032 declarations.
Actual offline Chromium passes the shared/legacy account scenarios (108/88)
and all 27 installed executor regressions (1,731 assertions). The standalone
API and actual Blob worker reproduce the native 420-byte observations, with
the retained ABI-1.0 consumer, cancellation/reuse and offline checks passing.
See [guest accounts](guest-accounts.md) for commands and lifetime/API boundaries;
evidence is under `build/engine/logs/java-accounts-*`,
`build/aux/java/account-probes/` and `build/aux/java/account-negative/`.

Distinct fixture histories retain guest heap until image teardown; repeated
versions reuse storage. Returned strings/vectors are read-only to callers.
This does not add NSS, mounted account-file parsing, group/service reentrant
APIs or async-signal safety. Resource-limit facade state, loader ownership,
complete TLS/key/destructor lifetime, atfork/cancellation and the remaining
pthread/JVM/image/PlantUML stages remain open.

### Enforced process resource limits

The image-local resource-limit table and lazy initializer have been removed.
Unsigned 64-bit `rlim_t` retains the two-field layout with UINT64_MAX infinity;
scalar versioned imports transfer an explicit 16-byte little-endian pair.
`RLIMIT_NOFILE` now belongs to the process kernel, is shared by threads,
inherits privately across fork and survives exec. Defaults equal the physical
256-slot table. The full tuple is validated before publication: soft above hard
fails EINVAL, and hard-limit raises without effective UID zero or beyond the
physical table fail EPERM. Reducing a limit preserves existing descriptors.
`RLIMIT_STACK` starts at `RLIM_INFINITY`; reducing its soft limit causes future
thread creation with a larger requested C stack to fail with EAGAIN before
allocating stack/TLS storage or publishing the output thread ID. Existing
stacks remain valid, and fork copies the limit with the process kernel.
`RLIMIT_FSIZE` starts unlimited and applies to regular-file growth. A write that
crosses the soft cap writes the prefix that fits and queues `SIGXFSZ`; writes
with no room and truncate/allocation growth fail with `EFBIG`. Existing files
are not shrunk by lowering the cap. Threads share the limit, while fork/exec
checks confirm it is copied and retained. The POSIX `write` wrapper translates
the engine's negative-errno result to `-1` and `errno`.

Open/dup/pipe and shared-memory descriptor admission use the soft bound.
Pipe admission requires both slots, failed creation publishes no pathname or
shm object, and dup2 rejects a new target before closing it. The same-fd dup2
no-op remains valid on an existing high descriptor. Invalid dup2 targets now
return EBADF; F_DUPFD minima outside OPEN_MAX return EINVAL, distinct from
EMFILE exhaustion within the allowed range. Public and retained env
getdtablesize and sysconf(_SC_OPEN_MAX) query live state. The retained private
setdtablesize spelling atomically updates only the soft limit, preserving the
hard limit without a read/modify/write race.

`test-java-resource-limits` passes 136 compiled C/C++ assertions and 47 legacy
assertions (137/48 with worker launchers). Checks cover coherent tuples,
privilege changes, actual descriptor admission, stack-limit rejection and
unchanged thread handles, file-size boundary writes and EFBIG failures, retained
descriptors, failed creation side effects, unsigned infinity, fork/exec
inheritance/isolation and failed exec preservation.
Raw ABI checks prove partially mapped output remains untouched and incomplete
input cannot publish either field. Native kernel and exec-matrix gates pass
393/73 checks. See
[guest resource limits](guest-resource-limits.md); evidence is under
`build/engine/logs/java-rlimit-*` and `build/aux/java/rlimit-probes/`.

The full compiled probe set passes ASan/UBSan (101 recorded compile/run
commands), as do 1,105 libc package and 92 libc-system assertions. The command
session ownership/allocation-failure guards pass with the new providers, and
the focused libc/ncurses SDK audit verifies 1,032 declarations. Actual offline
Chromium passes the 137/48 resource scenarios, all earlier compiled scenarios
and all 27 installed executor regressions (1,731 assertions). Standalone API
and actual Blob worker outputs match the native 536-byte observations, with
retained ABI-1.0, cancellation/reuse and offline/no-external-request checks
passing. The offline runner now saves executor failure JSON before asserting,
so a failed gate retains its diagnostic evidence.

CPU, DATA, CORE, RSS and AS resource classes return ENOSYS; unknown selectors
return EINVAL, and neither path accesses caller buffers. The remaining limits
still need accounting/admission where required. The pinned Linux HotSpot path queries
STACK/NOFILE, and its POSIX code queries AS and diagnostic limits, so the Zero
OS port must use real capability/stack information for those paths. Loader
ownership, TLS/key/destructor lifetime, the other synchronization/process
features, FFI, JVM/image and PlantUML acceptance remain open.

### Process-private condition variables

Shared-v1 now provides condition init/destroy, signal/broadcast,
wait/timedwait and clock/process-sharing attributes. Static initialization
selects realtime; monotonic absolute deadlines are supported. Process-shared
attributes return ENOTSUP and legacy declarations remain unavailable.
Condition objects retain the 32-byte, four-byte-aligned guest layout.

An allocation-free image-owned guard and short mutation scope serialize queue
publication with one mutex unlock. Each waiter has its own stack word, so
notification before kernel enrollment remains visible without a wrapping
sequence. FIFO signal selection and broadcast remove records before waking
them. Timeout removal and notification choose one completion under the guard;
spurious/interrupted raw wakes retry the original absolute deadline. Returning
waits reacquire the supplied mutex and preserve errno. Dynamic mutex binding
ends when the queue is empty, independently of old waiters' mutex reacquisition.

Unblocked waiters no longer dereference the condition. The image-owned guard
lets completion inspect its own notification word before deciding whether it
still owns a condition reference. Destroy/reuse is therefore valid after
unblocking, even while the waiter still needs its mutex. This avoids retaining
a condition reference across reacquisition or locking memory another thread
has already freed. Queued waiters still cause destroy to return EBUSY.

`test-java-conditions` passes 128 canonical compiled C/C++ assertions, plus
61 private controlled-schedule assertions (129/62 with launchers). Functional
coverage includes both clocks, error paths, recursive depth, mutex binding,
destruction/reuse, errno and four-thread monitor handoff. The staged positive
provider adds explicit word gates before kernel enrollment and before mutex
reacquisition; early/late signals, expired deadlines and object reuse are
forced rather than inferred from sleeps. A staged negative control publishes
after unlocking and is detected by six WAST failures. Neither staged provider
is installed into the production VFS.

The full compiled suite and controlled companion pass ASan/UBSan. Installed
libc package/system gates pass 1,105/92 assertions and command-session ownership
and allocation-failure guards pass with these providers. The focused
libc/ncurses SDK audit checks 1,039 declarations, retaining legacy condition
unavailability. Actual offline Chromium passes all earlier scenarios, all
27 executor regressions (1,731 assertions), and the 129/62 condition scenarios.
Native, standalone API and actual Blob-worker observations match at 504/236
bytes, retaining ABI-1.0, cancellation/reuse and offline hosting acceptance.
See [guest conditions](guest-conditions.md); evidence is under
`build/engine/logs/java-condition-*`, `build/aux/java/condition-probes/` and
`build/aux/java/condition-schedules/`.

Deferred pthread cancellation and its cleanup/reacquisition acceptance are
still required, so the combined condition-stage item remains open. Keys/TLS
destructors, once/rwlocks/semaphores, signals/atfork, loader ownership, further
resource classes and the FFI/JVM/image/PlantUML stages remain open.

The FFI inspection also confirmed a required ownership boundary: ordinary
host imports are invoked again after a yield. A dynamic-call bridge must own
the copied signature, arguments, result destination and target/module lifetime
per invocation; rereading a mutable guest descriptor on resume could select
another function or buffer. Reuse existing typed linked-call/continuation
machinery without reducing that requirement to a synchronous callback.

### Synchronization parking for idle JVM threads

The scheduler now publishes `EXEC_YIELD_PARK` (12) when all threads are blocked
on indefinite internal waits and no input interest or guest deadline can make
progress. Each thread retains its real word/atomic/join/child wait registration;
repeated host resumes do not retry blocked imports. Notification and eligible
signals still resume through the ordinary readiness path. A lack of runnable
threads alone cannot distinguish an idle JVM from an application deadlock.
Hosts can cancel or time out either, without pretending stdin is ready.

Host policy is checked before the early scheduler-readiness return, fixing a
path that otherwise bypassed timeout and cancellation on every parked resume.
The native adapter polls control events and host deadlines without reading
stdin. Browser workers service policy through a 16 ms host heartbeat, which
neither creates a guest deadline nor advances frozen guest clocks.

Command-session ABI 1.2 adds feature 32 and parked wait kind 4, retaining the
original C and Wasm record layouts. ABI 1.0/1.1 clients retain their original
feature masks and fail with an explicit ABI diagnostic if a command parks.
The JavaScript wrapper negotiates 1.2 while still running the retained 1.0
engine/provider artifacts. See [embedding](embedding.md) and
[guest threads](guest-threads.md).

Evidence under `build/engine/logs/java-park-*` includes:

- The same 566 private thread checks pass in native ASan/UBSan and browser C,
  including repeated indefinite waits, host notification and fatal cleanup.
  Native admission/allocation injection passes 1,877 checks.
- The public native API gate passes 8,072 checks, including parked cancellation,
  a controlled host-clock timeout, teardown/reuse, queued input/EOF and old ABI
  rejection. The existing 44 ownership checks and all 90 allocation-failure
  points/406 checks also pass.
- Canonical `guest-session/parking.wast` passes seven assertions with two
  signals sent only after explicit PARK, in native, browser exports, production
  worker and actual offline Chromium. Late notification finds no retained wait.
- The standalone direct/Node worker and actual offline Blob worker pass
  indefinite-wait timeout, cancellation and fresh-session reuse. Actual Chromium
  also passes all 27 executor files/1,731 assertions, 129 condition-variable
  assertions and 62 controlled condition-schedule assertions with no external
  runtime requests.
- Browser-export controls verify parked resumes with a controlled host clock;
  production-worker controls reach PARK before both scheduled timeout and
  cancellation, without input events. Native control probes reach PARK and
  return their documented timeout/cancellation statuses (124/125), consuming
  zero input bytes.

This is a scheduler prerequisite for OpenJDK's indefinite semaphore/monitor
waits. The subsequent milestone below adds unnamed semaphore operations.
Deferred pthread cancellation, FFI, the JVM port, the target Java image and
offline PlantUML acceptance remain open.

### Unnamed process-private semaphores

Shared-v1 now provides `sem_init`, `sem_destroy`, `sem_post`, `sem_wait`,
`sem_trywait`, `sem_timedwait` and `sem_getvalue`, covering the pinned
`hotspot/os/posix/semaphore_posix.cpp` calls. The fixed 32-byte/eight-byte-aligned
object holds tokens and active slow-wait references in one atomic word.
Calls use semaphore return/errno semantics, release/acquire token publication,
absolute realtime deadlines and negative-error engine waits. Posting allocates
nothing, takes no mutex and works from caught signal handlers. The post/wake
mutation scope ends before any last-consumer destruction/unmapping; the poster
performs no further object access. See [guest semaphores](guest-semaphores.md).

The real alarm-handler fixture exposed a native adapter readiness bug: a host
policy poll could retire an expired alarm into a queued caught signal, then
sleep again because no timer or descriptor wait remained. The adapter now
queries engine-owned internal-wait readiness before polling host descriptors.
The query preserves kernel thread selection, never consumes a signal or
descriptor wait, and leaves evaluator selection to the shared driver. Child
wait timer readiness is likewise a non-consuming clock check.

`make -C src/aux test-java-semaphores` installs the matching providers, compiles
C/C++ observers and runs both the production and staged forced-schedule gates.
Evidence under `build/engine/logs/java-semaphore-*` includes:

- All 161 canonical compiled assertions pass natively with ASan/UBSan, covering
  errors/errno, token bounds and overflow rollback, expired/immediate/elapsed
  deadlines, busy destruction, 64 ordered handoffs across four C/C++ workers,
  TLS errno and real `SIGALRM` handler posting.
- All 69 controlled assertions pass with posting before kernel enrollment,
  an expired deadline with an available token, timeout reference release,
  spurious wake tolerance and destruction/unmapping before `sem_post` returns.
  A deliberately late-waking provider traps after the unmap (command status
  127); exactly three assertions fail (66 pass). Only staged copies under
  `build/` contain those gates. Both ASan reports are retained as
  `report-asan.json` in the corresponding `build/aux/java/semaphore-*` directory.
- Native sanitizer and browser C run the same 570 private thread checks,
  including a queued alarm whose deadline has already been retired. Native
  admission injection passes 1,877 checks, with 198 process-lifecycle, 12 process
  contract, 73 exec-matrix, 24 exec-lifecycle and 43 continuation checks.
- The public native embedding gate, 44 ownership checks and all 90 allocation
  failure points/406 checks pass. Legacy libc's 38 package files pass 1,105
  assertions and its 11 system files pass 92 assertions with ASan/UBSan.
- The actual offline page runs all 27 executor files/1,731 assertions, both
  semaphore scenarios (162/70 with launchers), terminal/wait/signal sessions and
  guest launcher interruption without external runtime requests. Standalone
  direct/Node worker and actual Blob worker match native observation bytes
  (636/268), including retained ABI 1.0 compatibility in the Node gate.
- The focused SDK provider/signature gate covers 1,049 declarations, including
  the seven legacy-unavailable semaphore calls and three unavailable named
  calls. As before, it excludes OpenSSL declarations; the full SDK gate is
  still open for that independent compatibility work.

Named semaphores remain compile-time unavailable, and nonzero `pshared`
returns `ENOTSUP`. Deferred pthread cancellation/cleanup integration remains
open; the combined stage-4 synchronization checkbox is deliberately incomplete.
No JVM executable, matching Java image or offline PlantUML acceptance exists yet.

### Retained callback code lifetime

Private versioned callback imports now retain a live process-owned function's
defining module independently of ordinary active frames. A final `dlclose`
returns `EBUSY` while any lease remains and preserves its open reference.
Admission validates table bounds, function-reference kind and live ownership
before reading target metadata. Release allocates nothing and is permitted in
short libc mutation scopes; admission grows its bounded pool outside them.
IDs are monotonic within a PID, including across exec, with explicit exhaustion
instead of reuse. See [callback code lifetime](guest-callback-lifetimes.md).

Fork copies lease records privately using stable library slots rather than
parent engine pointers. Exec drops the old records but preserves the serial.
Checkpoint capture/restore rejects live leases and preserves existing state.
The unloading state rejects registration, reopening and recursive close of the
module from its teardown hook. Existing active/suspended-frame guards remain
independent of leases.

These probes exposed two ownership faults. Failed engine cloning could leave
unvisited owned tables, memories or passive segments borrowing the source's
storage; rollback now clears ownership before any fallible allocation. Child
unload could leave a table entry naming the canonical source of a freed clone;
unload now resolves process bindings before clearing references in process
tables. Retain also verifies that an owner is live before dereferencing it.

`make -C src/aux test-java-callback-pins` builds a real C executable and C++
DSO. Current evidence under `build/engine/logs/java-callback-*` includes:

- All 78 compiled canonical lifetime assertions and eight raw profile/type
  assertions pass natively with ASan/UBSan. They cover blocking typed calls,
  unload rejection before invocation and after return, private fork leases,
  stale references and exec serial preservation. The ASan compiler report is
  retained in `build/aux/java/callback-pin-probes/report-asan.json`.
- Native sanitizer and browser C run the same 2,643 private thread checks.
  Allocation injection passes 2,034 checks, covering every measured callback
  admission/growth/fork failure (1/1/14 points), with rollback and retry.
- Native regressions pass 198 lifecycle, 12 process-contract, 73 exec-matrix,
  24 exec-lifecycle, 43 continuation and 32 checkpoint checks. Public embedding
  passes 8,072 checks, 44 ownership checks and all 90 allocation failure points
  with 406 checks. Wait and terminal session gates remain green.
- Legacy libc's 38 package files/1,105 assertions and 11 system files/92
  assertions pass with ASan/UBSan. The standalone package consumer passes.
- The rebuilt offline page passes 87 callback assertions with the launcher,
  all 27 executor files/1,731 assertions, semaphore scenarios (162/70), wait,
  parking, terminal and launcher-interruption sessions without external
  runtime requests. Standalone direct, Node worker and actual offline Blob
  worker match all 304 native callback observation bytes. The Node gate also
  exercises retained ABI 1.0 artifacts and parking cancellation/timeout reuse.

This is a prerequisite for pthread key and JNI/FFI registrations. The following
milestones add resumable finalization before join publication and stack/TLS
reclamation, including existing version-1 CRTs and explicit `pthread_exit`,
then generation-safe keys, destructor iteration and in-flight deletion.
C++ automatic TLS destructors,
cleanup/cancellation, resumable loader transactions and dynamic FFI remain open.
Child observations use pipes; shared regular-file offsets after fork remain
the independent system capability already tracked in the architecture notes.

### Resumable thread finalization before join publication

The private versioned `thread_set_finalizer_v1` binding now selects a retained
process-wide `() -> ()` guest dispatcher. Binding copies the resolved defining
module/function, allocates nothing, checks process/table/type identity, and is
idempotent for the same target. It preserves errno and rejects replacement or
final unload of its defining module with `EBUSY`. Changing the function table
cannot redirect an existing dispatcher. See
[thread finalization](guest-thread-finalization.md).

On secondary routine return or explicit `pthread_exit`, the driver saves the
original result, abandons the ended invocation's frames after ordinary C
returns, and restores the owned C stack top. It retains TLS, stack backing and
join ownership while dispatch can block repeatedly or create/join peers. Only
successful completion publishes the result; detached reclamation follows
selection of another context. A sole thread's provider frames are cleared
even when it has not enrolled scheduler slots. Existing version-1 CRT thread
trampolines are unchanged.

Initial-thread exit follows this phase too. Fork preserves the calling cleanup
phase/result and resolves its dispatcher through the private graph. Exec drops
the abandoned binding/phase, including WAST-handler replacement. Process return,
fatal/session stops and traps retain their distinct process-level behavior.
Checkpoint operations reject bound dispatchers and active finalization while
preserving existing snapshots.

Allocation injection exposed a paired evaluator-buffer retry bug: operand and
control storage could succeed independently, but retry treated them as one
allocation. Each buffer now has its own ownership check, preventing an
overwrite leak or use of its missing partner after partial failure.

`make -C src/aux test-java-thread-finalization` and evidence under
`build/engine/logs/java-finalization-*` establish:

- All 52 compiled canonical observations and six raw profile/signature
  assertions pass natively with ASan/UBSan. A retained C++ DSO dispatcher reads
  its linker TLS and calls into executable TLS, blocks before join, preserves
  ordinary/explicit results and finalizes detached threads and a fork child.
  `build/aux/java/finalization-probes/report-asan.json` retains the sanitizer
  compiler report.
- Native sanitizer and browser C run the same 2,742 private thread checks,
  including initial/last-thread exit, repeated waits, table replacement,
  peer creation/join, fork during root/provider cleanup, exec, interruption/
  traps, checkpoint rejection and an unenrolled sole thread exiting from a
  separate provider.
  Native allocation injection passes 2,076 checks and all five measured
  first-dispatch failure points, with successful retry in the same store.
- Native broader gates pass 198 lifecycle, 12 process-contract, 73 exec-matrix,
  24 exec-lifecycle, 43 continuation and 32 checkpoint checks, i32 smoke and
  all 27 executor regressions. Public embedding passes 8,072 API checks,
  44 ownership checks and all 90 failure points/406 checks. Legacy libc's
  38 package files/1,105 assertions and 11 system files/92 assertions pass with
  ASan/UBSan. Installed corpus auditing and the standalone package consumer pass.
- The production offline page passes 59 cleanup assertions with its launcher,
  87 callback-lifetime assertions, all 27 executor files/1,731 assertions,
  wait/parking/terminal sessions and launcher interruption without external
  runtime requests. Standalone direct/Node worker and actual offline Blob
  worker match all 200 native cleanup observation bytes. The Node gate also
  exercises retained ABI 1.0 artifacts and parked cancellation/timeout reuse.

The following milestone integrates generation-safe key definitions and TLS
values, destructor iterations/repopulation and module ownership of callbacks
captured before concurrent deletion. C++ TLS destructor
registration, cleanup/cancellation, dynamic FFI, the JVM port, matching Java
image and PlantUML acceptance remain open. The stage-3 combined checkbox stays
incomplete until those requirements are implemented and verified.

### Shared-v1 pthread keys and retained destructor calls

Shared libc now provides key create/delete/get/set with 128 live definitions,
compiler-TLS values and four destructor passes. Opaque handles use a nonzero
24-bit image serial and an eight-bit slot index; reuse cannot expose stale
values and serial exhaustion refuses wraparound. The fixed registry also has
room for 64 retired definitions, matching the statically checked kernel thread
bound. This permits all 128 live keys while deleted definitions still have
captured callbacks. See [pthread keys](guest-pthread-keys.md).

The dispatcher clears a value before calling its destructor and runs callouts
outside the registry lock. Repeated values, self-deletion and blocking calls
are supported. A definition retains its module lease until deletion and the
last captured invocation return; failed admission releases a temporary lease
and preserves the output handle and errno. Fork repair drops vanished peer
borrows, preserves a calling destructor's borrow, and runs before new lease
admission or public close. PID observation occurs inside the mutation scope;
the engine now permits its read-only `getpid` operation there.

Testing imported destructors exposed a loader dependency gap. Final unload now
rejects a provider still referenced by a live module's linked function import
or resolved `GOT.func` handle. Each engine records captured table slots rather
than rereading mutable GOT values, and fork resolves those edges in its own
graph. The fixed metadata adds 2,048 u32 slots (8 KiB) per engine instance,
without an additional allocation path. Data imports, cyclic dependency
collection and resumable loader transactions remain open. The following
constructor milestone resolves publication and failure ownership while keeping
the live-owner admission check.

`make -C src/aux test-java-keys` and evidence under
`build/engine/logs/java-keys-*` establish:

- All 130 compiled canonical assertions pass natively with ASan/UBSan. A C
  executable and two DSOs cover isolated/stale values, all live keys, failed
  admission, finite/persistent repopulation, NULL values, self-deletion,
  ordinary/explicit/initial-thread exits and C++ destructor TLS. They also
  cover imported addresses in private fork graphs, fork inside cleanup,
  concurrent deletion with two suspended callbacks and child repair before
  admission/close. The sanitizer report is retained at
  `build/aux/java/key-probes/report-asan.json`.
- The same sanitizer run passes the existing pthread, condition, semaphore,
  callback-retention and finalization compiled gates. Native/browser C retain
  all 2,742 private thread checks; native allocation injection passes 2,076
  checks, including all five first-dispatch failure points. Native broader
  gates pass 198 lifecycle, 12 process-contract, 73 exec-matrix, 24 exec-lifecycle,
  43 continuation and 32 checkpoint checks, i32 smoke and all 27 executor files.
- Public native embedding passes 8,090 API checks, 44 ownership checks and
  all 90 failure points/406 checks. Legacy libc's 38 package files/1,105
  assertions and 11 system files/92 assertions pass with ASan/UBSan. Installed
  corpus auditing and the standalone package consumer pass.
- The actual offline page passes 131 key assertions with its launcher, plus
  pthread (136), condition (129), semaphore (162), callback (87) and finalization
  (59) scenarios, all 27 executor files/1,731 assertions and wait/parking/terminal
  and launcher-interruption sessions without external runtime requests.
  Standalone direct/Node worker and actual Blob worker match all 512 native
  key observation bytes. Node also checks retained ABI 1.0 artifacts and
  parking cancellation/timeout reuse.
- Legacy/shared declaration probes enforce key availability boundaries.
  The focused legacy SDK gate verifies 1,049 declarations/providers/signatures,
  including the four unavailable legacy key declarations; shared signatures
  are exercised by compiled key imports. As before, this excludes OpenSSL
  declarations and does not close the independent full-SDK compatibility work.

C++ automatic TLS destructor registration, cleanup/cancellation, once/rwlocks,
atfork, remaining loader ownership, dynamic FFI, Zero, the target Java image and
offline PlantUML acceptance remain open. The combined stage-3 checkbox remains
incomplete for its C++ TLS and cleanup requirements.

### Constructor callback publication and terminal failure ownership

The loader now publishes an instantiated/admitted module's namespace and stable
library slot before exported relocation/constructor hooks. Real C/C++
constructors can register pthread-key callbacks through normal live-owner
validation. Self reopen/dlsym and nested loads preserve exactly-once
initialization, the original handle and caller relocation context. Final
close, fork and checkpoint capture cannot discard an initializing module;
reference overflow is rejected before incrementing.

Errors before publication remain ordinary load failures. Later instantiation
allocation failures now clear already-published active element references
before freeing the partial engine, closing a dangling imported-table owner
found by allocation injection. Exported hook signatures are checked before
publication. Once hooks start, externally visible effects cannot be rolled
back: the module and callback interests remain process-owned, the first hook
failure is sticky, and further execution/load/initialize/fork/checkpoint entry
refuses the failed image. Incomplete module teardown is skipped. Trap, explicit
exit and unsupported wait outcomes propagate as process failures, including
nested failures. See the [constructor contract](guest-callback-lifetimes.md#constructor-registration-and-failure).

`make -C src/aux test-java-constructor-keys` builds a C main, C++ constructor/key
DSO and nested C DSO. Its 50 canonical assertions check 112 success observation
bytes and exact output/status for trap, attempted wait, explicit exit and nested
trap. The destructor runs through resumable thread cleanup and observes TLS,
errno and cleared key values. Evidence is under
`build/engine/logs/java-constructor-*`:

- Native ASan/UBSan and browser C pass 2,760 private lifecycle checks. Native
  allocation injection passes 2,280 checks, including all 48 measured loader
  allocation points and the existing callback/thread/finalizer failure paths.
- The compiled native sanitizer run passes all 50 constructor assertions,
  typed-call, atomic, word-wait and opposite-profile checks. Node direct/worker
  consumers match the native 112-byte stream and retain ABI 1.0 and
  cancellation/timeout reuse coverage.
- Native broader sanitizer checks pass 8,069 embedding API checks, 44 ownership
  checks and all 90 embedding failure points/406 checks; 198 lifecycle,
  73 exec-matrix, 24 exec-lifecycle, 43 continuation and 32 checkpoint checks;
  i32 smoke and all 27 executor regressions. Replayed compiled key (130),
  callback (86), finalization (58), condition (128) and semaphore (161)
  assertions pass with the same current sanitizer engine.
- Actual offline Chromium passes all 51 constructor checks with its launcher,
  key/callback/finalization sessions and all 27 executor files/1,731 assertions,
  plus wait/parking/terminal/launcher interruption and no external requests.
  Actual standalone Blob worker matches all 112 constructor bytes and retains
  its cancellation/reuse checks. Installed corpus and package-consumer audits
  pass. Legacy libc retains 1,105 package and 92 system assertions with the
  current sanitizer engine. The source audit verifies all four clean pins and a ready host JDK;
  current VFS footprint is 826 regular files/119,258,185 bytes, without Java.

This closes synchronous exported-hook callback admission and its failure
ownership boundary. General resumable/concurrent loading, waits inside
constructors, arbitrary Wasm start registration, late-loaded TLS, data imports
and cycles remain open. C++ automatic TLS destruction, cleanup/cancellation,
once/rwlocks, FFI, Zero, the target image and offline PlantUML remain required.

### Compiler C++ TLS destruction and home DSO ownership

Shared-v1 libc now provides `__cxa_thread_atexit` and
`__cxa_thread_atexit_impl`. A fixed 1,024-node process registry (24 KiB) uses
per-thread head indices and reverse registration order. Calls run outside its
short mutation scope and retain their nodes/leases until returning, including
blocking and fork. Construction during destruction inserts the next callback.
The common libc dispatcher drains TLS before pthread keys without changing the
existing version-1 CRT trampoline. Normal libc exit drains the calling thread's
TLS before process exit registrations; immediate/fatal/session termination and
exec abandon it. See [C++ TLS destruction](guest-cxx-tls.md).

A private `(i32, i32) -> i32` DSO-aware callback retain import records both the
callback's defining module and a validated home DSO address in one lease.
Final unload checks both owners. This protects data even when callback code
belongs to the executable. Fork copies slot identities privately, and libc
repairs vanished peer nodes before admitting leases or closing libraries.
No node links borrow peer stacks/TLS. Failure publishes no node and releases
its acquired lease; fixed-node and callback-pool exhaustion are explicit.

The compiled gate uses a C lifecycle driver, a C++ executable and C++ DSO.
Initial-thread cases preload their provider before main TLS setup, and both
modules check nonzero templates. This replaces an invalid test setup that read
a dynamically loaded module's zero TLS base. The C++ executable also exercises
its actual compiler-generated registration and cross-module destruction order.
Fresh startup's static root ownership is accepted from its immutable exported
`__data_end` when the exec region catalogue has not yet been published.

`make -C src/aux test-java-tls-dtors` checks 140 observations and six private
profile/type boundaries (147 including the browser launcher). The ordinary
stream contains 324 bytes. Tests include ordinary/explicit/initial-thread
return, blocked and detached destruction, TLS/errno/TID observations, dynamic
registration, fork inside cleanup, vanished peers' interests, code versus home
DSO ownership, all 1,024 nodes and reuse, normal process exit from main/worker,
TLS before atexit, `_Exit`, fatal trap and exec. Regression replay exposed
a swallowed pump yield during synchronous loader teardown. Teardown now
defers cooperative pump slices; a trap or genuine wait retains its module
and propagates a terminal image failure through `dlclose`. Private and
compiled probes cover those failure paths. Evidence is recorded under
`build/engine/logs/java-tls-dtor-*` and the compiler report in
`build/aux/java/tls-dtor-probes`.

Verified gates for this milestone:

- Native ASan/UBSan and browser C pass the same 2,779 private lifecycle checks;
  allocation injection passes 2,280 checks, including all 48 loader allocation
  points and existing callback/finalizer/admission rollback paths.
- The 48-command compiler report has all required steps passing. Native
  sanitizer execution passes 140 observations and six profile/type checks;
  typed-call (28), atomic (24), word-wait (16) and profile (30 each) cases pass.
  The retained report is `build/aux/java/tls-dtor-probes/report-asan.json`.
- Actual offline Chromium passes all 147 TLS checks with its launcher,
  constructor (51), key (131), callback (87) and finalization (59) sessions,
  all 27 executor files/1,731 assertions and wait/parking/terminal/interrupt
  scenarios without external requests. Direct/Node worker and actual Blob
  worker match all 324 native bytes. Node retains ABI 1.0 and cancellation/
  timeout reuse coverage.
- Native compiled replays pass constructor (50), key (130), callback (86),
  finalization (58), condition (128) and semaphore (161) assertions with the
  current sanitizer runtime. Legacy libc's 38 files/1,105 assertions and 11
  system files/92 assertions pass. Broader native gates retain 8,072 embedding
  API checks, 44 ownership checks, all 90 failure points/406 checks; lifecycle,
  exec, continuation/checkpoint, i32 smoke and all 27 executor regressions pass.
- Installed corpus, standalone package consumer and static checks pass. The
  source audit verifies four clean dependency pins and a ready host JDK.
  VFS footprint is 832 regular files/119,291,878 bytes, without a Java image.

This implements compiler TLS termination for initialized templates. Cleanup
records/cancellation, once/rwlocks, threaded C++ static guards, late-loaded TLS,
resumable/concurrent loader transactions, FFI, Zero, the target Java image and
offline PlantUML remain required. The combined stage-3 checkbox stays open for
thread cleanup records.

### Pthread cleanup scopes and stack-preserving finalization

Shared-v1 paired cleanup macros now register and pop real code interests,
execute handlers in reverse order on explicit thread exit, and support nested
and blocking calls. Routine/argument/execute expressions are evaluated once.
The common libc dispatcher drains cleanup, compiler C++ TLS, then keys. A normal
pop can suppress a callback, and a callback invoked by manual pop can call
`pthread_exit` without retaining an abandoned borrow. Process exit/fatal stops
and exec keep their separate lifetime rules. See
[cleanup handlers](guest-pthread-cleanup.md).

The old finalizer resets the owned C stack to its top, which is unsafe for
handler arguments in the exiting routine's stack frames. The added private
`thread_set_finalizer_v2` retains a `(i32 reason) -> ()` dispatcher and preserves
the actual C stack pointer after evaluator calls return. Preflight checks owned
bounds/alignment before changing frames, waits or run state. Reasons distinguish
routine return from explicit thread exit. Fork copies the version/reason and
exec discards them, including the compatibility handler path. V1's original
`()->()` dispatcher and fresh-stack behavior remain supported; neither requires
a new thread CRT.

Cleanup and C++ TLS share 1,024 fixed 32-byte process-resident records (32 KiB).
Per-thread pending/active heads use indices, never peer stack links. The public
macro frame is one four-byte generation-tagged token. PID repair discards
vanished peer interests before admission or close. Popped callbacks retain their
node/lease through return; a suppressed handler releases code immediately, even
while its registering thread stays alive. Void push fails with a process trap
on resource/generation exhaustion rather than accepting a lost registration.

`make -C src/aux test-java-cleanup` and evidence under
`build/engine/logs/java-cleanup-*` establish:

- The 95-command compiler report passes all required steps. Native ASan/UBSan
  passes 139 cleanup observations and six v2 import/profile boundaries. Tests
  use a C driver, C initial-thread executable and C++ provider, with nonzero TLS
  templates and volatile stack canaries. They cover minimum-size stacks,
  nested/manual-pop/explicit/initial-thread exit, detached waits, fork, code
  interests, two 1,000-scope reuse rounds and exhaustion, process exit/fatal
  behavior, and successful/rejected exec. The retained report is
  `build/aux/java/cleanup-probes/report-asan.json`.
- Native and browser C pass the same 2,813 private lifecycle checks. Native
  allocation injection passes 2,346 checks, including all five v1 and six v2
  first-dispatch allocations, preserved reason/result/owner on mandatory
  failure, retry, and an optional shrink that can succeed without shrinking.
  Private checks verify stack-pointer preservation, preflight rollback and
  forked reason/version ownership while keeping the v1 contract.
- The same sanitizer compiler run retains typed-call (28), atomic (24),
  word-wait (16), pthread (135), condition (128), semaphore (161), key (130),
  callback (86), finalization (58), constructor (50), C++ TLS (146), and both
  memory-profile (30 each) assertion gates.
- Actual offline Chromium passes all 146 cleanup checks with its launcher,
  C++ TLS (147), key (131), callback (87), finalization (59), constructor (51),
  all 27 executor files/1,731 assertions and wait/parking/terminal/interrupt
  scenarios without external requests. Direct/Node worker and actual Blob
  worker match all 340 native cleanup bytes. The compiled loader-cancellation
  case also passes in the standalone and actual Blob worker, matching the
  native 8-byte result for constructor-time `pthread_testcancel()` and failed
  image reuse. Node retains ABI 1.0 and cancellation/timeout reuse coverage.
- Broader native sanitizer gates pass 8,108 embedding API checks, 44 ownership
  checks and all 90 embedding failure points/406 checks; lifecycle, exec,
  continuation/checkpoint, i32 smoke and all 27 executor regressions pass.
- Legacy libc retains 1,105 package and 92 system assertions with the current
  sanitizer runtime. The focused legacy SDK gate checks 1,051 declarations,
  providers and signatures, including unavailable cleanup helpers and keys.
  Shared helper signatures are exercised by compiled C/C++ macro use. OpenSSL
  declarations remain excluded from this focused check; full-SDK compatibility
  remains separate unfinished work.
- Installed corpus, standalone package consumer and static checks pass. The
  source audit verifies all four clean dependency pins and a ready host JDK.
  Current VFS footprint is 839 regular files/119,325,428 bytes, without a Java
  image.

This completes the combined stage-3 key/C++ TLS/cleanup/errno prerequisite for
shared-v1. The cleanup regression now also covers `pause()` as a deferred
cancellation point; its implementation waits through the existing interruptible
`select()` path. Run `make -C src/aux test-java-cleanup-browser` for the paired
native and actual Chromium probe. Full cancellation-point coverage and
cancel-state/reacquisition semantics remain open, alongside once/rwlocks,
thread-directed signals, atfork, threaded C++ guards, late-loaded TLS and
resumable loader transactions, FFI, Zero, the target Java image and offline
PlantUML acceptance.

### Once publication, initializer retry and fork admission

Shared-v1 now provides real `pthread_once` over four-byte zero-initialized
controls. Acquire/release publication prevents callers from observing a
partly initialized result. Contenders use engine word waits; completed calls
take an acquire-load fast path. The initializer runs outside mutation scopes
and may block or nest on another control. Explicit `pthread_exit` invokes a
stack-preserving cleanup that resets the control and wakes retrying callers.
Same-control recursion parks instead of returning success or running the
initializer twice. Deferred pthread cancellation remains unavailable.

Fork now waits for active initializers and bars fresh admission while they
drain. Existing owners can nest while that gate is closed. Fork from inside an
initializer returns `EDEADLK`. Private zero-argument scalar imports maintain
per-thread/process counts without allocating; driver predicates map waits to
existing host PARK/SELECT states. Stop/exec clear accounting and checkpoint
rejects it. Direct host fork APIs also guard active initialization.

Once attempts retain both cleanup and initializer code in process-resident
termination records. The extra interest occupies existing record padding, so
the shared 1,024-record pool remains 32 KiB. Peer repair after fork releases
both interests without following discarded stack arguments. Callback admission
failure rolls back acquired interests before publishing a record. Details and
resource bounds are in [guest once initialization](guest-once.md).

`make -C src/aux test-java-once` and current evidence in
`build/engine/logs/java-once-*` establish:

- The 70-command sanitizer compiler report passes every required step. Once
  contributes 124 compiled observations, two capture/status assertions and 12
  strict signature/profile checks (138). It covers C/C++ contending callers,
  publication, preserved errno, repeat calls, exit/retry with stack cleanup,
  self-fork failure, foreign fork, fresh/nested admission and paired code
  interests. The independent child-repair probe forces an initializer lease
  to exist before its first invocation. Native recursive entry produces one
  `ONCE` marker and waits until host timeout. Evidence is retained in
  `build/aux/java/once-probes/report-asan.json`.
- Native/browser C pass the same 2,862 private lifecycle checks; native
  allocation injection retains 2,346 checks. New checks cover scopes, arity,
  count overflow/underflow, terminal/checkpoint guards, barrier readiness and
  process stop. Existing finalizer v1/v2 failure/rollback contracts still pass.
- The same sanitizer compiler run passes cleanup (145), C++ TLS (146), key
  (130), typed-call (28), atomic (24), word-wait (16) and both memory-profile
  (30 each) gates. Native embedding API (8,072), ownership (44), all 90 fault
  points (406 checks), process lifecycle, exec transitions, continuation and
  checkpoint gates pass. I32 smoke and all 27 executor regression files pass.
- Actual offline Chromium passes once (140 with launcher), cleanup (146), C++
  TLS (147), keys (131) and existing wait/parking/terminal/launcher scenarios
  without external runtime requests. Direct/Node worker and actual Blob worker
  match all 536 native once observation bytes; recursive timeout/cancellation
  checks precede successful session reuse. Node also retains ABI 1.0 coverage.
- Legacy libc's 1,105 package and 92 system assertions pass with the current
  sanitizer runtime. Focused SDK inspection verifies 1,051 declarations,
  providers and signatures, including the legacy once rejection. OpenSSL
  declarations remain outside this focused check; full-SDK compatibility is
  still unfinished. Installed corpus checks, standalone package consumption
  and static checks pass. Source audit verifies four clean pins and a ready
  host JDK; VFS footprint is 845 regular files/119,351,686 bytes, without a Java
  executable or target runtime image.

This completes non-cancellation once behavior. The combined synchronization
checkbox stays open for rwlocks and deferred-cancellation integration. Signals,
atfork, threaded C++ guards, late-loaded TLS, resumable loader transactions,
FFI, Zero, the target Java image and offline PlantUML remain required.

### Process-private read/write locks and controlled handoff

Shared-v1 now implements read/write init/destroy, static initialization,
read/write acquisition, try/timed variants, unlock and process-sharing
attributes. Objects retain the 32-byte size with eight-byte shared-profile
alignment. Recursive reads preserve their owner depth. FIFO admission batches
contiguous readers and prevents new readers from bypassing queued writers;
existing owners may recurse without waiting behind a writer that needs their
earlier claim to finish. Wrong-owner/self-deadlock cases return explicit errors.
Legacy declarations, process-shared locks and nonstandard kind attributes stay
unavailable. See [read/write locks](guest-rwlocks.md).

An allocation-free process registry holds 1,024 read-owner records and 64
waiter records (18 KiB). It uses u64 TIDs and indices, without peer stack/TLS
links. Read slots are reserved before enqueue and counters cannot wrap. Grants
install ownership and a durable notification within a short mutation scope;
timed removal arbitrates against grant under the same guard. Outstanding calls
and owners prevent destruction. After retirement an error path never touches
the old object, so another thread may destroy/reuse it before that return.
Fork repair removes vanished wait operations and unclaimed reservations while
preserving held application locks, including grants not yet resumed by peers.

`make -C src/aux test-java-rwlock` and evidence under
`build/engine/logs/java-rwlock-*` establish:

- The production provider passes 227 C/C++ observations plus capture/status
  assertions (229). Tests force FIFO writer/reader order, concurrent reader
  batches, recursive acquisition while writers wait, timed/try/deadlock errors,
  errno preservation, parent/child independence, and admission/reuse at the
  1,024-reader-record bound. Write ownership needs no reader record. Legacy
  declaration rejection and provider export checks remain explicit.
- Staged scheduling gates pass 75 observations plus capture/status (77). They
  force grants before kernel enrollment, a grant after raw timeout but before
  retirement, a timeout before object destruction/reuse, a timed-out head
  writer admitting queued readers while an earlier reader still holds, and
  fork while a granted peer has not resumed. The deliberately broken provider
  loses durable early grants and produces ten detected failures. Production
  providers and upstream sources receive no instrumentation.
- The 91-command ASan/UBSan compiler run passes all required steps, retaining
  mutex (98), condition (128), semaphore (161), once (138), cleanup (145), keys
  (130), C++ TLS (146), typed-call (28), atomic (24), word-wait (16) and both
  memory-profile (30 each) gates. Recursive once still waits for a fresh host
  timeout report. LeakSanitizer coverage is not claimed.
- Actual offline Chromium passes production rwlocks (230 with launcher),
  controlled schedules (78), once (139), cleanup (146), all 27 executor
  regression files/1,731 assertions and existing wait/parking/terminal/launcher
  scenarios with no external runtime requests. Direct/Node worker and actual
  Blob worker match all 908 production and 300 controlled native output bytes;
  once recursion/cancellation/reuse and retained host ABI 1.0 coverage pass.
- Legacy libc retains 1,105 package and 92 system assertions under ASan/UBSan.
  Focused SDK inspection checks 1,057 declarations/providers/signatures,
  including legacy rwlock rejection; OpenSSL remains excluded from that
  focused check. Installed corpus, package consumer and static checks pass.
  The current source audit verifies four clean pins and a ready host JDK;
  VFS footprint is 852 regular files/119,401,212 bytes, without a Java
  executable or target runtime image. Compiler evidence is retained in
  `build/aux/java/rwlock-probes/report-asan.json`; controlled and detected
  negative results are in `build/aux/java/rwlock-schedules/report.json`.

This implements the read/write lock prerequisite without changing engine or
host ABI. The combined synchronization item remains open for deferred once
cancellation and semaphore cancellation points. Thread-directed signals,
atfork, C++ guards, late-loaded TLS, resumable loader transactions, FFI, Zero,
the target Java image and offline PlantUML remain required.

### Stage 5 scalar-call bridge and private libffi adapter

The versioned `waste_kernel.call_scalar_v1` capability now resolves only live
process-owned guest definitions. Public guest libc exposes
`waste_call_scalar`; its request copies up to 257 scalar arguments and captures
the result address before invoking the actual checked Wasm signature. This
supports i32/i64/f32/f64 and wasm32 pointers without aligning addresses down.
The [scalar-call contract](guest-scalar-calls.md) records wire layouts, errors,
lifetime and the supported private libffi profile.

Active requests retain caller/target code across repeated ordinary returns,
thread switches, nested callbacks and caught signals. Per-activation tokens
prevent reusing a previous call's copied request at the same evaluator depth.
Fork copies only the caller's requests and remaps both engine references;
thread exit, exec and fatal/session stops retire them. Completed storage forms
a bounded per-process cache without retained code interests. The warmed
admission probe reaches the real target wait with zero allocations.

Result storage is checked before target entry and on completion. Unmapping or
replacing its mapping invalidates the captured output, including reuse of the
same address; side effects already performed by the target are not undone.
Copy-on-write and pure permission changes retain the mapping identity. Failed
namespace cloning now destroys partial capsule state, including copied scalar
requests, before returning failure.

`java-ffi` stages the pinned upstream type definitions and builds the authored
scalar backend under `build/aux/java/ffi`. It supports fixed scalar CIFs,
integer widening, float/double, void and discarded results. Aggregates,
long double, complex values and variadic preparation fail explicitly. Audited
Zero interpreter/signature-handler sources use `ffi_prep_cif` and `ffi_call`,
with no closure API references. This private profile disables closures; the
eventual target native-library selection still requires its own closure audit.
No Java executable or target image is installed by these targets.

The Zero HotSpot build generates 206 exact call signatures from 1,609 native
declarations in the 64 target boot modules. Matching `ffi_call` requests now
use ordinary Wasm indirect calls through the process-owned table; unmatched
scalar signatures retain the checked bridge fallback. The current integration
builds cleanly, but it does not yet prove JNI startup, because runtime launches
with the generated dispatcher remain to be recorded.

The engine/parser call envelope now admits 257 arguments, including the JNI
environment/class additions to a maximal static Java native signature.
Operand and validation stacks hold 512 values, and typed-block parameter
metadata is wide enough for the new bound. The canonical boundary regression
covers direct/indirect/reference and tail calls plus block/loop/if parameters.
The separate unsupported 258-argument executable exports its function and
checks the linked type, preventing compiler argument elimination from erasing
the negative control. Its call is rejected during validation before execution.

Current evidence:

- Native ASan/UBSan execution passes 111 scalar observer assertions and five
  strict import/application boundaries. The compiled observer covers narrow
  signed/unsigned integers, pointers, mixed/unaligned wide values, exact NaN
  payloads and signed zero, 257 arguments, concurrent and nested blocking
  callbacks, a nonblocking call from a caught signal handler, fork/thread
  exit, blocked unload, stale targets and replacement result mappings.
- The same authored private lifecycle probe passes 2,871 checks in native and
  browser C. Native fault injection passes 2,436 checks across the complete
  current thread/loader paths, including all 15 measured scalar-fork allocation
  points, cold request failure and allocation-free warm admission.
- Direct/Node worker and actual offline Blob worker compare all 436 native
  observation bytes. Parked-call timeout/cancellation, target trap, unsupported
  arity and successful reuse pass. Command-session outcomes remain distinct;
  the CLI retains its existing exit-127 translation for image traps.
- Actual `file://` Bash runs the scalar scenario's 117 assertions, once (139),
  read/write locks (230), all 28 installed executor regressions/1,740 assertions
  and existing wait/terminal/launcher checks without external requests.
- Broader native sanitizer gates pass 8,100 embedding API checks, 44 ownership
  checks and all 90 embedding allocation failure points/406 checks, plus
  process lifecycle, exec transitions, continuations and checkpoint checks.
  The focused libc/ncurses SDK gate verifies 1,058 function declarations and
  the new public scalar import signature. The full SDK gate still fails on
  the previously recorded OpenSSL provider declarations; it is not claimed
  complete by this focused result.
- Legacy libc sanitizer execution retains 1,105 package and 92 system
  assertions. Installed libc bytes match the selected build outputs with mode
  0644. The private archive's unchanged repeat build does no work. Installed
  corpus/static checks and standalone package consumption pass. Frontend
  packaging checks current VFS app bytes, preserving local edits instead of
  requiring an implicit template reinstall.
- The source audit verifies all four clean pins and a ready host JDK. The
  current VFS has 861 regular files/119,464,528 bytes, without a Java executable
  or target image; this source footprint is not a resident-memory measurement.

Compiler evidence is in `build/aux/java/scalar-probes/report.json` and
`build/engine/logs/java-scalar-*`. General resumable loader transactions,
late-loaded TLS, C++ guards, deferred cancellation, thread-directed signals
and atfork remain required. The Zero OS/GC/safepoint port, matching target
Java runtime image and offline PlantUML acceptance are still unimplemented.

### Resumable `dlopen` constructor and dependency prototype

The loader now resumes guest `dlopen` when a published library constructor
yields, including when that library is a dependency of another DSO. Published
libraries track relocation/constructor stages and the caller engine, thread,
call depth and stateful `dlopen` token. A heap-owned transaction records each
load path, binding scope and acquired dependency handles. On resume the loader
re-discovers imports and skips handles already retained by that transaction,
so completed dependencies are neither reinitialized nor reference-counted a
second time. The transaction remains available while the yielding child
constructor resumes; once the parent publishes, its dependency handles move
onto the parent library. Library-list entries are reacquired after guest hooks
because nested loads may grow the list. A nested loader failure remains
terminal even when the enclosing constructor subsequently yields.

The lifecycle fixture blocks in an imported constructor callback, checks that
the owner is already published and marked initializing, then resumes the same
`dlopen` call. Its guest-side constructor counter remains one across the yield
while the imported callback is entered again, and process teardown invokes the
completed library's destructor once. A second case loads a parent with two
providers: one initializes before the other yields. It verifies the first
provider's reference survives the yield without being incremented again, then
checks the parent owns both handles after resumption. A second guest thread that
opens that parent during the child constructor parks on the active load path;
parent publication wakes it, and the retry receives the same handle while
incrementing its user reference. The cases pass under the native ASan/UBSan
lifecycle executable. The first full target run exposed a fixture that used
descriptor 64 as invalid even though this engine supports 256 file descriptors;
because that input was accepted, later checks inherited a pending spawn. The
fixture now uses `POSIX_KERNEL_FD_MAX`, and the complete `thread-lifecycle`
target passes 3,442 lifecycle checks plus its allocation
failure guards under ASan/UBSan. The shared browser engine also compiles with
`make -C src/html-rt BUILD_DIR=../../build/html-rt thread-lifecycle-probe` and
the browser C harness runs the same `thread-lifecycle.c` artifact with 3,442
checks and zero failures:
`node src/html-rt/test/process-lifecycle.cjs build/html-rt/thread-lifecycle-check.wasm`.
This executes the yielding-loader paths with the browser engine's C objects
and allocator. The offline page now covers compiled C cancellation in DSO
constructors and destructors. `test-java-external-jni-browser` also exercises
production Java `System.load` of a guest DSO through the command API and
Chromium worker. It does not run these lifecycle fixture's yielding
owner/waiter or dependency-unwind cases through the Java worker.

The owner-removal regression now verifies that removing a suspended
initializer clears its transactions, marks the in-progress image failed,
retains already acquired providers through process teardown, and wakes a
same-path waiter into the terminal loader error. Suspended transactions also
reject exec, fork and checkpoint operations in the lifecycle fixture. The
dependency fixture now imports a mutable global from a provider DSO, observes
shared updates through the importer, and confirms the provider is released
only after the importer closes. Two more cases verify an imported shared
memory aliases provider pages across writes, and an imported table invokes
provider-owned code. The private lifecycle gate now covers mutable global,
shared-memory, table and exception-tag dependency retention. The tag fixture
checks that importer and provider resolve the same tag object; cross-module
exception propagation and broader multi-resource/interposition behavior
remain open. Guest `dlclose` can now
resume a yielding destructor, including a provider destructor while unwinding
a parent DSO's dependency references in reverse order. The parent stays
unpublished but retained with a dependency cursor until the child resumes.
Removing the destructor owner marks teardown terminal, and process cleanup does
not invoke the partial destructor again. A same-path caller parks while unload
is active, wakes after the parent and providers retire, then reloads the full
dependency graph successfully. Load transactions retain their direct-import
scan cursor, global visibility and original `RTLD_NOW`/`RTLD_LAZY` flags across
constructor yields; a resumed activation with changed flags is rejected while
the original transaction remains available to resume. Wasm import resolution
is eager for both binding modes. Other guest-cancellation paths and broader
production Java-worker resumable/concurrent loader execution, including broader
dependency graphs and interrupted automatic class-loader teardown, remain open.
Direct constructors, one imported-provider constructor and explicit JNI-driven
yielding teardown now have Java acceptance below.

### Directed pending signals and synchronous acceptance

Shared-v1 libc now provides `pthread_sigmask`, `pthread_kill` and `sigwait`
through strictly typed versioned imports. `pthread_t` is available to both
signal and pthread declarations through `sys/types.h`, preserving each memory
profile's existing width. The wrappers return positive errors without changing
errno; legacy declarations remain unavailable.

Each kernel thread owns its directed pending set beside its mask and wait.
The process retains dispositions, action masks, the process pending set and
alarm. Creation inherits only a mask; `sigpending` reads the blocked calling
thread/process union. Readiness scans use the selected thread's union without
consuming a peer's signal. Caught handlers run on the target, including a
parked Wasm atomic waiter, without inventing an atomic completion result.
SIGKILL and other fatal directed actions stop the whole process. Coalescing,
ignored-action retirement and synchronous acceptance share these same queues.
See [thread signals](guest-thread-signals.md) for the selected profile.

`sigwait` copies its selection into the existing kernel wait record and
resumes through SELECT. Unrelated caught handlers do not expose EINTR or
replace the copied selection. Output preparation precedes acceptance. Blocked
default notifications such as SIGCHLD remain available to synchronous waits;
unblocked default ignored notifications do not interrupt syscalls.

The exec probe exposed lost state in its fork-style preflight kernel copy.
Commit now transfers the live process queue, caller queue, restored mask and
alarm before retiring the old kernel. Peers' queues disappear with their
threads. Fork still clears both pending queues and the alarm.

Signal delivery also exposed a general evaluator boundary: a handler could
jump out of an opcode checkpoint or atomic wait without reaching a call
opcode's frame-restoration check. Both paths now use the existing validated
jump-frame restoration. An abandoned atomic instruction retires its word
interest before a new wait can reuse it. Private tests force both delivery
paths and verify a subsequent timeout-zero wait, rather than counting a
handler acknowledgement alone.

Current evidence:

- `test-java-signals` passes 177 canonical C/C++ observer assertions and nine
  strict application/import boundaries with ASan/UBSan, plus the existing
  pthread, typed-call, atomic, word-wait and provider-profile baselines.
  The observer covers masks/errors/aliasing, exact handler identity,
  simultaneous waiters, coalescing, CPU-bound delivery, stale handles,
  fork clearing, process-wide fatal signals and exec state retention.
- Native and browser C lifecycle probes pass 2,905 checks; all current native
  thread/loader allocation-injection paths retain 2,436 checks, including the
  15 scalar-fork failure points. Existing signal/pselect unit checks pass.
- Direct/Node worker and actual offline Blob worker compare all 700 native
  signal observation bytes. Parked `sigwait` timeout/cancellation and session
  reuse pass alongside the scalar and once consumers. Executable copies in
  `/tmp` now carry explicit 0755 modes in these consumers; a failed child
  report closes the parent's pipe writer so it fails without hanging.
- The actual `file://` Bash page passes the signal scenario (187), pthread
  baseline (136), scalar bridge (117), all 28 executor regression files/1,740
  assertions, and existing wait/terminal/launcher scenarios without external
  requests. Compiled C/C++ checkpoints pass 218 assertions plus 12 evaluator
  assertions natively with sanitizers and 231 including the production worker
  launcher. That worker verifies current VFS controller bytes, preserving local
  edits instead of requiring a template reinstall.
- Broader native gates pass 8,096 embedding checks, 44 ownership checks,
  all 90 embedding allocation failure points/406 checks, process lifecycle,
  exec transitions, continuations, checkpoint storage and i32 smoke. Legacy
  libc retains 1,105 package and 92 system assertions with sanitizers.
  Focused libc/ncurses SDK inspection covers 1,060 declarations and checks the
  new shared signatures and legacy rejection. Full SDK compatibility still
  has the previously recorded OpenSSL provider gap.
- Installed corpus, frontend/package consumers and static checks pass.
  The four source pins remain clean and host JDK 21 is ready. Current VFS
  footprint is 867 regular files/119,495,797 bytes, without a Java executable
  or target runtime image. Logs are under
  `build/engine/logs/java-thread-signals-*`; compiler evidence is in
  `build/aux/java/signal-probes/report.json`.

The complete signal item remains open for resumable handler waits and cancellation
integration. Temporary-pselect handler-mask scope is verified in the milestone
below. Timed/metadata signal waits, queued real-time payloads and
stop/continue scheduling remain outside this profile. Atfork, C++ guards,
late-loaded TLS and resumable loader transactions are still required, as are
the Zero OS/GC/safepoint port, matching target image and PlantUML acceptance.

### Temporary pselect masks at handler entry

A new guest regression reproduced premature restoration of pselect's original
mask before its caught handler ran. The previous fixture's only original bit
was also the handler's self bit, concealing the difference. The new fixture
uses distinct original, temporary and action bits across all four mask words;
the old engine reports 18,434 instead of the expected first handler word 16,898.

Claiming a signal now captures its effective entry mask before cancelling the
wait. The adapter takes the mask and number together and passes the copied mask
explicitly to handler entry. Cancellation still restores the interrupted
caller's original mask; the handler combines its temporary mask, action mask
and self bit, then restores that original caller scope. Nested handlers use
their actual entry scopes rather than a retained old delivery.

Current evidence:

- Native ASan/UBSan and browser C lifecycle probes pass 2,937 checks, including
  pre-admission and post-yield pselect interruption, the generic interrupt path,
  exactly-once delivery transfer, nested handlers, kernel context inheritance
  and fork within the handler. Native allocation injection retains 2,436 checks.
- The native signal gate passes its 68 private checks and all 143 canonical
  signal-mask assertions. The actual offline `file://` Bash page passes all
  28 executor files/1,749 assertions, the 187-check compiled signal scenario,
  wait/terminal sessions and launcher interruption without external requests.
- Native embedding passes 8,106 checks, 44 ownership checks and all 90
  allocation-failure points/406 checks. Continuation (43), exec lifecycle (24)
  and store checkpoint (32) gates pass. Direct and Node-worker consumers retain
  complete compiled-signal byte parity, parked-wait cancellation and reuse.
- Installed corpus refresh/audit passes. Evidence is under
  `build/engine/logs/java-pselect-mask-*`.
- The refreshed sanitizer runner also passes the compiled C/C++ signal,
  pthread lifecycle, typed-call, atomic, word-wait and provider-profile gates.

The context-inheritance check exercises engine-owned context admission, not
public pthread creation from a synchronous handler. Blocking/resumable handlers
and deferred cancellation remain open. The matching Java image is installed,
but the current `-version` launch aborts during early class loading as recorded
in the stage 7 checkpoint.

### Explicit OpenJDK WASTE target and compiled HotSpot bootstrap

The pinned source now has a package-owned `wasm32-unknown-waste` target with
HotSpot CPU `zero`. Exact build/common-HotSpot patches and licensed BSD/Zero
adaptations are staged only under `build/aux/java/zero`; the dependency checkout
and existing pristine source export remain untouched. Configure succeeds with
guest headers, installed shared-v1 libc and private libffi.
See [the target profile](../src/aux/java/zero/README.md).

The selected JVM features are `jni-check serialgc static-build zero`. Optional
compilers, other collectors, JVMCI/JVMTI/JFR, CDS, management/serviceability and
the foreign-function fallback linker are disabled explicitly. Required
VM/service/reference-handler startup still needs execution acceptance. Target
classes, native libraries and an executable remain unbuilt.

The target preserves actual SDK integer/pointer types, native Wasm TLS,
`.so.wasm` library naming and the engine's pathname bound. It uses explicit
Zero frame anchors and SC atomic/fence builtins. Native ELF decoding is
unavailable. Null and Java stack checks must be explicit: engine stack guards
are guest process faults without recoverable native signal contexts.

The compiler driver validates linked function imports against actual providers
and reviewed SDK runtime signatures. Negative probes reject an absent
capability, a mismatched libc signature and a mismatched runtime signature.
The C++ CRT adapter covers Clang's two-argument entry and no-argument wrapper;
constructors/TLS and ordinary pthread startup run in both forms. Configure/CRT
caching observes profile, provider, guest-header and compiler inputs. The fixed
source date comes from the pinned commit.

Current evidence:

- `java-zero-configure` succeeds; an unchanged repeat preserves configuration.
- `test-java-zero-bootstrap` passes 92 canonical assertions through native Bash
  with ASan/UBSan. It compiles the pinned HotSpot `Atomic` API using upstream
  configured feature/flag Makefiles, checking narrow/word/pointer/64-bit
  operations, signed wrap, constructors/TLS and cross-thread publication.
- Browser C, production Node-worker and actual offline Chromium pass 93 checks
  over those same binaries, including the launcher. The offline page retains
  all 28 executor files/1,749 assertions and its wait/terminal/launcher gates
  without external requests.
- The earlier full HotSpot attempt compiled 245 translation units before
  failing at the POSIX signal-context boundary. The signal adapter below moves
  that build further; neither attempt establishes a successful archive or JVM.
  The earlier failure remains in `build/engine/logs/java-zero-hotspot-final.log`;
  bootstrap inputs/hashes are in `build/aux/java/zero/probes/report.json` and
  gate logs are under `build/engine/logs/java-zero-*`.
- Source-pin/submodule, installed-corpus, syntax and whitespace checks pass.
  At the 2026-11-10 checkpoint, `java-audit` reported the host JDK ready and
  recorded 1,221 regular files/273,901,747 bytes in the VFS. The current
  2026-11-11 inventory is recorded in the runtime-image budget below.

Stage 6 remains open for the remaining OS/signal layer, real stack/resource
queries, full-width native IDs through common diagnostics, memory reservations
and safepoint/GC/root execution. The threaded C++ runtime, prior stage-4
interactions, broad JVM acceptance and PlantUML acceptance also remain open.

### Zero ordinary signal adapter

The WASTE Zero target replaces native `siginfo_t`/`ucontext_t` dispatch with
one-argument guest handlers. A private queue retains bounded atomic counts and
one semaphore token per occurrence; initialization and repeated configuration
preserve notifications. Normal startup installs SIGQUIT and ignores a default
SIGPIPE while retaining existing SIGPIPE handlers. Reduced-signal startup
preserves caller dispositions and masks. Worker/VM masks save all four words
of the caller mask and respect ignored shutdown signals.

The Signal Dispatcher wrapper compiles with real HotSpot thread state types
and blocks through `ThreadBlockInVM`/`OSThreadWaitState`. Its Java safepoint and
root behavior remains unproven until the JVM runs. The native asynchronous
sampler and JFR crash-recovery implementation are excluded with JFR disabled;
the target exposes only the general assertion query, with no callable sampler
construction API. Ordinary Java safepoints and handshakes remain required.

Current evidence:

- `test-java-zero-signals` passes 102 canonical WAST assertions through native
  Bash with ASan/UBSan. The executable links the actual queue implementation
  with real HotSpot `Atomic` and guest libc. It checks pre-initialization and
  invalid inputs, early/repeated notifications, handler preservation, errno,
  full-width masks, `sigwait` ownership, 128 events from four producers,
  unrelated caught signals, directed wakeup and the dispatcher exit event.
- A separate idle queue produces its marker and remains blocked until native
  timeout, without exiting. Standalone direct/worker/actual offline Blob-worker
  consumers verify timeout and cancellation, then run successfully with native
  output parity. The tests do not establish guest pthread cancellation.
- Browser C, production worker and actual offline Bash pass 103 checks over
  the identical compiled artifact. The offline page retains all 28 executor
  files/1,749 assertions, wait/terminal/launcher gates and no external requests.
- The bootstrap still passes 92 native assertions. Its negative compiler
  controls now also reject a known runtime name with a wrong function signature.
- Patches compose in a temporary staging tree before publishing changed
  files. Forced reconstruction verifies obsolete-overlay removal and byte/
  modification-time preservation for all 35 unchanged managed inputs, including
  overlapping patches. Dependency checkouts remain read-only.
- The full HotSpot attempt now has 351 compiled translation units and fails
  on missing `tm_gmtoff`, `ctime`, `wcsftime`, `wcstombs` and `sys/times.h`.
  Its startup pause-file delay uses actual guest `nanosleep` instead of adding
  a dummy poll API. This is still an incomplete JVM build.

Evidence is under `build/engine/logs/java-zero-signals-*` and
`build/aux/java/zero/signal-probes/report.json`. Native VM fault/error reporting,
full OS/stack/time/resource queries, signal/fork lifecycle, safepoint/GC/root
execution, threaded C++ support and the matching launcher/image remain open.

### Public calendar/text APIs and Zero diagnostics

The guest libc now supplies `ctime`, `asctime`, their reentrant variants and
`wcsftime`, retaining the existing fixed-UTC `tm` ABI. Shared-v1 non-reentrant
date strings use caller-thread TLS; reentrant calls publish only complete
bounded results. Invalid fields and unrepresentable years fail explicitly.
Narrow/wide calendar formatting shares its documented subset and UTC zone
output, supports full-width literal text and checks capacity in the correct
units. Extended `%Y` arithmetic no longer overflows signed int.

Public `wcstombs` and `wcsrtombs` support UTF-8 boundaries, resumable source
cursors and source-preserving length queries. Invalid scalar values fail with
EILSEQ. Successful calls preserve errno. Authored `stdlib.h`/`limits.h` expose
matching runtime/compile-time four-byte encoding bounds without changing the
compiler support snapshot. See [calendar/text contracts](guest-libc-state.md#calendar-conversion).

CPU accounting remains unavailable. The public `tms` layout and `times` allow
optional statistics to fail with ENOSYS without altering output; the known
`_SC_CLK_TCK` query also reports ENOSYS. This does not fabricate CPU usage from
the wall clock or complete the resource-accounting work.

The WASTE HotSpot adaptation uses the declared UTC profile instead of assuming
GNU/BSD `tm_gmtoff` extensions. Diagnostic date text uses caller-owned storage
and handles absent clocks/unrepresentable dates. The actual common `os.cpp`
translation unit compiles. The full build now has 352 translation-unit objects
and stops at missing `sys/utsname.h`; no JVM archive/launcher/image is complete.

Current evidence:

- `test-java-zero-calendar` passes 117 compiled C++ and 18 direct legacy WAST
  assertions through native Bash with ASan/UBSan. It checks complete date/UTF-8
  bytes, concurrent TLS pointer separation and `_r` independence, invalid and
  extreme years, capacity/canary boundaries, wide literals, restart/length-query
  ownership, encoding macros and explicit unavailable CPU statistics.
- Browser C, production worker and actual offline Chromium pass the same
  scenario with its launcher assertion (136 checks). The offline page retains
  28 executor files/1,749 assertions and wait/terminal/launcher gates without
  external runtime requests.
- Standalone direct, Node-worker and actual offline Blob-worker consumers
  match all 460 bytes from native execution.
- All 39 legacy libc WAST files pass 1,123 assertions. Existing compiled
  libc-state coverage passes 130 assertions, direct legacy state passes 31,
  and the native entropy capability/reuse gate passes its five cases.
- The focused libc/ncurses SDK provider check passes 1,069 declarations and
  signatures, including the new APIs; the known OpenSSL gaps remain excluded.

Evidence is under `build/engine/logs/java-zero-calendar-*` and
`build/aux/java/zero/calendar-probes/report.json`. Stage 6 remains open for
the remaining OS/memory/stack hooks, full-width thread diagnostics and actual
safepoint/GC/root execution. The matching JVM, native libraries, runtime image
and offline PlantUML acceptance remain required.

### Guest OS identity and boot-history diagnostics

Public `sys/utsname.h`/`uname` now expose WASTE's guest identity, with the
existing protected, copied image-local hostname. The five 256-byte fields
are terminated and zero-filled. Host kernel/CPU metadata is not substituted.
Success preserves errno; NULL output, missing hostname and a hostname longer
than 255 bytes fail explicitly without publishing partial output. See
[guest identity](guest-credentials.md#guest-boundary-and-fixture-ownership).

The WASTE HotSpot adaptation checks failed identity queries before reading
their results. Optional OS-uptime diagnostics report that boot history is
unavailable; they do not use host `utmpx` or mislabel VM elapsed time as OS
uptime. Execution of these VM diagnostic paths remains unverified until the
JVM boots.

Current evidence:

- `test-java-zero-system` passes 69 compiled C++ and 11 direct legacy-provider
  WAST assertions through native Bash with ASan/UBSan. It observes ABI offsets,
  all identity strings, initialized tails, caller canaries, fixture-copy
  ownership, maximum/failing names, and 96 snapshots concurrent with 64 updates.
- Browser C, production worker and actual offline Chromium pass the same
  scenario plus its launcher (81 checks). Standalone direct/worker/offline
  consumers match all 268 native observation bytes. The offline page retains
  its 28 executor files/1,749 assertions and wait/terminal/launcher gates without
  external runtime requests.
- The calendar probe still passes 135 native assertions after the host runner
  refactor. All 40 legacy libc files pass 1,134 assertions. The focused
  libc/ncurses provider check passes 1,070 declarations/signatures; existing
  OpenSSL gaps remain excluded.
- The full HotSpot attempt retains 355 compiled translation-unit objects but
  fails on file-offset/mapping/scheduling/loader/spawning assumptions, including
  its required 64-bit `off_t`. No successful JVM archive, launcher or target
  image is established by these objects.

Evidence is under `build/engine/logs/java-zero-system-*` and
`build/aux/java/zero/system-probes/report.json`. Next port work includes real
positional/wide-offset file operations, memory reservation semantics,
cooperative yielding, default symbol lookup and process spawning. Existing
offset assertions and capability failures remain intact. JVM execution,
matching runtime contents and offline PlantUML acceptance remain required.

### Cooperative scheduling through public libc

`sched_yield` now hands off through the shared engine scheduler in both libc
profiles. Its strict, versioned `() -> i32` import validates application
ownership and leaves the caller runnable. The evaluator retains a token and
returns `EXEC_YIELD_PUMP` through ordinary C returns; no clock, descriptor,
kernel wait or host thread is needed. The driver rotates processes before
thread cursors. Direct, indirect, reference and tail calls resume once without
replaying wrapper effects. Tokens survive continuation capture and fork.
After rebuilding the saved call chain, the next caller opcode checks pending
signals. Success preserves errno; synchronous signal callbacks return
`-1/ENOSYS`. See [the public contract](guest-threads.md#cooperative-yielding).

Current evidence:

- Native ASan/UBSan and browser C pass the same 3,071 lifecycle checks,
  including all six call forms in both memory profiles, clockless process/thread
  fairness, continuation capture, signal/`longjmp` recovery, activation
  exhaustion and fork of a pending ordinary/tail import. The native allocation
  injection gate still passes 2,436 checks.
- `test-java-zero-yield` passes 38 actual C++ and 11 actual legacy C WAST
  assertions through native Bash with ASan/UBSan. Three threads publish data
  across 96 rounds, preserving each thread's errno. A directed signal jumps
  from a callback through the linked libc into the application's saved frame;
  a subsequent yield and join complete normally.
- Browser C, the production worker and actual offline Chromium pass the
  same scenario plus its launcher (50 assertions). Standalone direct, Node
  worker and file/Blob-worker consumers match 144 shared-profile and 36 legacy
  observation bytes. An endless yield loop remains interruptible by timeout
  and session cancellation, followed by successful reuse. The offline page
  also passes its 28 executor files/1,749 assertions and existing wait,
  terminal and launcher gates without external runtime requests.
- Broader native gates pass: 43 continuation, 32 checkpoint, 73 exec-matrix,
  24 exec-lifecycle checks and i32 smoke. All 40 legacy libc files pass 1,134
  assertions. The focused libc/ncurses SDK gate checks 1,070 function declarations
  and signatures, including the newly available scheduler symbol; existing
  OpenSSL gaps remain outside that focused check.
- The refreshed Zero bootstrap, signal, calendar, identity and scheduler
  reports match the same current patch/configuration and artifact fingerprints.
  The full HotSpot attempt retains 357 translation-unit objects and no longer
  rejects `sched_yield`. It still fails on required wide file offsets,
  positional I/O, reservation flags, process limits, default symbol lookup and
  spawning. These objects do not establish a JVM archive, launcher or runtime
  image.

Evidence is under `build/engine/logs/java-yield-*` and
`build/aux/java/zero/yield-probes/report.json`. Stage 6 remains open for the
remaining OS/memory/thread/safepoint integration. Building the launcher and
matching target image, running Java programs and GC/service threads, and
offline PlantUML acceptance remain required for completion.

### Large-file ABI, positional I/O and pathname bounds

The public SDK now supports `_FILE_OFFSET_BITS=64` independently of the
legacy/shared-v1 memory profile. It selects distinct wide seek, truncate,
stream, record-lock, advice and allocation symbols; default offset symbols
remain compatible with installed binaries. `off64_t` is always signed 64-bit.
The corrected wide-result formatter names coexist with their old i32 exports.
The existing 128-byte stat layout stays intact. See
[the file-offset contract](guest-file-offsets.md) for layouts and error behavior.

The engine owns checked 64-bit descriptor cursors. Narrow result overflow and
invalid relative arithmetic leave them unchanged. Real `pread`/`pwrite`
validate the complete actual guest range before publication and transfer
requested available bytes through bounded scratch. They preserve shared
cursors, including during thread switches, and positional writes ignore
`O_APPEND`. `posix_fallocate` commits actual zero-filled backing while
preserving prior bytes, larger file size and cursor. Advice validates real
descriptors and ranges; the resident mount may ignore its cache hint.
Wide record-lock waits retain their full resolved ranges, with overflow errors
when a legacy query cannot represent a conflicting result.

Wide cursor arithmetic is separate from storage capacity: the materialized
mount has a portable `UINT32_MAX` per-file bound and existing session budgets.
Writes, allocation and truncation beyond it fail before allocation. No sparse
backing or complete cancellation-point contract is claimed. `PATH_MAX` now
exposes the actual 256-byte pathname bound, including its terminator, with
a compile-time agreement check against engine storage.

The Zero target selects the large-file ABI explicitly. Its compiler commands
now use configuration-specific paths whose identities include implicit flags,
the driver, tools, CRTs, provider and SDK/C++ headers. This makes ABI changes
visible to OpenJDK's existing compiler-command dependency tracking, including
headers passed with `-isystem`. CRT caching tracks generated header dependencies.
An unchanged profile keeps its command/configuration stable.

Current evidence:

- `test-java-zero-file` passes 130 C++ and 26 actual legacy-provider C WAST
  assertions through native Bash with ASan/UBSan. Observations cover positions
  above 4 GiB, coexistence with a separately compiled narrow declaration,
  overflow without cursor movement, real 8-KiB transfers, invalid buffers,
  EOF, append flags, stream buffering, locking, backing allocation, error/errno
  conventions and two threads exchanging 64 records without moving the cursor.
- Browser C, the production worker and actual offline Chromium pass that same
  scenario plus its launcher (157 assertions). Standalone direct, Node worker
  and file/Blob-worker consumers match all 512 shared-profile and 96 legacy
  observation bytes. The offline page passes all 29 executor files/1,784
  assertions and its existing wait, terminal and launcher gates without
  external runtime requests.
- `positional-io.wast` contributes 35 portable assertions for cross-chunk
  buffer failures, complete transfers, checked arithmetic, descriptor errors
  and rejection of incompatible versioned import signatures. It passes native
  ASan/UBSan and the actual offline page. Private native kernel checks pass
  417 cases, including wide lock conflicts and narrow output overflow; native
  and browser C lifecycle checks pass 3,071 cases, and allocation injection
  retains its 2,436 passing checks.
- The ABI gate passes eight combinations of memory profile, offset width and
  include order against actual provider types. The focused libc/ncurses SDK
  check passes 1,084 declarations/signatures, excluding existing OpenSSL gaps.
  All 40 legacy libc files retain their 1,134 passing assertions. Refreshed
  Zero bootstrap, signal, calendar, identity, scheduler and file reports share
  the current configuration/patch and actual artifact fingerprints.
- The current full HotSpot attempt retains 357 translation-unit objects.
  It accepts `PATH_MAX`, its unchanged 64-bit `off_t` assertion, `pread` and
  `posix_fallocate`. It still rejects `MAP_NORESERVE`, `RLIMIT_NPROC`,
  `RTLD_DEFAULT` and `posix_spawn`. This is not a completed JVM archive,
  launcher or matching runtime image.

Evidence is under `build/engine/logs/java-largefile-*` and
`build/aux/java/zero/file-probes/report.json`. Remaining work includes genuine
memory reservation/commit/protection, further process/resource and loader
capabilities, full Zero thread/safepoint/root integration, the target launcher
and matching image, and actual Java/GC/PlantUML acceptance. The goal remains open.

## Default and named dynamic symbol lookup

The current published process namespace supports `RTLD_DEFAULT` and
reference-counted `dlopen(NULL, flags)`. Default lookup searches the root before
published modules; a named handle searches that DSO. Function lookup admits a
nonzero shared-table slot and preserves pointer identity. Data lookup relocates
immutable i32 address exports using the owning DSO's base with overflow checks.
Fork retains canonical function pointers and private data/main-handle references;
exec clears process-namespace references.

The new typed `dlsym_v2` import separates status from address, including a valid
address of zero, prepares output before table mutation and preserves it on
failure. Installed legacy callers retain `dlsym_v1`. Bounded `dylink.0` export
metadata is validated before DSO regions or initialization, excludes hidden,
local and undefined exports, recognizes absolute data and rejects unsupported
dynamic TLS addresses. Public shared-v1 error state remains thread-local and
consumed once. See [guest dynamic lookup](guest-dynamic-lookup.md).

Verification:

- `test-java-zero-lookup` compiles the actual configured HotSpot C++ flags, a
  legacy C caller, both lookup providers, and a generated PIC dependency pair.
  Native Bash with ASan/UBSan passes 124 canonical assertions for root
  precedence, real function invocation,
  `pthread_condattr_setclock`, relocated/mutated data, TLS/hidden rejection,
  independent thread errors, fork isolation, unload and process-handle lifetime.
  Two guest threads also cross a release barrier before `dlopen` of the same
  DSO; the probe checks stable handle/function identity, independent reference
  closes, stale-handle rejection after final close, and successful reload.
  Loader hooks currently run synchronously with cooperative yields deferred, so
  this exercises competing callers and ownership, not overlapping resumable
  initialization or constructor waits.
  The dependent DSO recursively loads its named provider, invokes it and
  remains local to its handle.
  Provider exports are explicit: `--export-all` deliberately promotes hidden
  input symbols. The legacy probe selects a real libc export (`atoi`), rather
  than a kernel import that is not re-exported by libc.
- Browser C, the production worker and actual offline Chromium pass the same
  scenario plus its launcher (125 assertions). Direct, Node worker and offline
  file/Blob-worker consumers match all 368 shared and 112 legacy observation
  bytes. The offline page passes all 30 executor files/1,808 assertions and its
  wait, terminal and launcher gates without external runtime requests.
- `default-lookup.wast` owns 24 raw boundary assertions for zero-address success,
  output preservation, invalid output before table growth, pointer identity,
  main-handle retirement and strict versioned import types. Private native and
  browser lifecycle checks pass 3,104 cases; native allocation injection retains
  2,436 passing checks. Continuation, checkpoint and exec-matrix gates retain
  their 43, 32 and 73 checks. Compiled constructor/nested-load/failure and
  callback-code lifetime probes pass with the new loader.
- All seven Zero reports (bootstrap, signals, calendar, identity, scheduler,
  files and lookup) share current patch/configuration fingerprints and matching
  artifact hashes. The focused libc/ncurses SDK passes 1,084 function checks,
  excluding existing OpenSSL gaps; all eight large-file ABI combinations pass.
- The full HotSpot build accepts `RTLD_DEFAULT`; remaining compiler diagnostics
  include `MAP_NORESERVE`, `RLIMIT_NPROC` and unavailable `posix_spawn`. The
  launcher and matching target image now build and `java -version` plus the
  focused Java acceptance pass. GC/safepoint, broader Java and PlantUML
  acceptance remain open.

Evidence is under `build/engine/logs/java-default-lookup-*` and
`build/aux/java/zero/lookup-probes/report.json`. The loader still publishes a flat
namespace: `RTLD_LOCAL`/`RTLD_GLOBAL` do not select separate visibility scopes.
  Dependency search/interposition and broader imported-resource combinations,
  concurrent/cyclic loads and resumable initialization/unload transactions
  remain explicit requirements. The later DSO import and constructor-yield
  lifecycle coverage does not complete this loader milestone.
This milestone does not complete the loader or the Java goal.

## Live task limits and fork admission

`RLIMIT_NPROC` now queries and changes an enforced process-owned unsigned
64-bit soft/hard pair through the existing typed resource ABI. Both initially
equal infinity. At fork/pthread creation, the shared engine counts live threads
across the session's processes with the caller's current real UID. The caller's
own soft limit decides admission; completed joinable threads and zombie
processes do not consume live slots. Real UID zero is exempt, while effective
UID zero is required to raise a hard limit. Existing process/thread capacities
and retained-record session budgets remain independently enforced.

Quota denial precedes ID/handle publication and returns EAGAIN. The fork import
checks before evaluator capture, so an expected refusal returns -1/errno instead
of becoming a driver trap. Admission does not schedule another guest task before
publication. Live UID scanning avoids stale charges after credential changes.
Threads share one tuple; fork copies it privately and exec retains it, even
when the current count exceeds a subsequently reduced bound. Failed exec
preparation preserves it. See [guest resource limits](guest-resource-limits.md#live-task-limits).

Verification:

- `test-java-zero-tasks` uses actual configured HotSpot C++ flags plus a C
  caller against legacy libc. Native Bash with ASan/UBSan passes 117 canonical
  assertions (91 shared, 26 legacy). They cover root exemption, shared UID
  contention between processes/threads, unchanged failed handles and errno,
  completed/zombie task release, live limit reduction, private fork changes,
  successful/failed exec, privilege and caller-pointer errors.
- Browser C, the production worker and actual offline Chromium pass that same
  scenario plus its launcher (118 assertions). Standalone direct, Node worker
  and offline file/Blob-worker consumers match 356 shared and 96 legacy
  observation bytes. The page retains all 30 executor files/1,808 assertions,
  wait/terminal/launcher checks and no external runtime requests.
- Private kernel checks pass 425 cases. Native and browser lifecycle gates
  pass 3,119 cases, including different UID groups, invalid process ownership,
  pre-allocation denial, unchanged identifiers and zombie exclusion. Allocation
  injection retains 2,436 checks. Continuation, checkpoint and exec-matrix gates
  retain 43, 32 and 73 checks. The focused libc/ncurses SDK passes 1,084 function
  checks, excluding existing OpenSSL gaps; all eight large-file ABI combinations
  pass.
- All eight Zero reports now share the current patch/configuration fingerprints
  and matching artifact hashes, including the new task probe and refreshed
  bootstrap, signals, calendar, identity, scheduler, files and lookup gates.
- The current HotSpot attempt retains 357 translation-unit objects and accepts
  `RLIMIT_NPROC`. The remaining diagnostics are `MAP_NORESERVE` (two sites) and
  unavailable `posix_spawn`. No completed JVM archive, launcher or image exists.

Evidence is under `build/engine/logs/java-task-limits-*` and
`build/aux/java/zero/tasks-probes/report.json`. This is a guest session resource
class, not host UID accounting, Linux capabilities or complete resource/POSIX
conformance. Address-space/data/CPU/core/RSS limits, initial-stack admission,
full memory reservation/commit/protection, spawning, remaining pthread/loader work and
the actual JVM, matching image and offline PlantUML acceptance remain required.
General driver-level fork allocation/clone failure still needs transactional
rollback and ordinary error returns; quota refusal is checked before that path.

## Anonymous virtual memory and Zero's backend

The guest mapping ABI now accepts unsigned wasm32 addresses and lengths,
including upper-half pointers and reservations larger than INT32_MAX. Mapping
does not grow Wasm linear memory. `MAP_NORESERVE` retains anonymous demand-backed
storage; PROT_NONE publishes directly without a second permission allocation.
The engine does not reserve host swap or guarantee physical backing for later
writes. Session memory quotas remain charged to actual backing and COW pages.

Private anonymous `MAP_FIXED` replacement prepares region fragments, retained
file ownership records and memory mappings before committing. It discards only
replaced backing, invalidates atomic/scalar interests, preserves outside
fragments and leaves fork peers' old pages alive. Failure retains old bytes,
permissions, ownership and the output address. Engine-owned image/heap/startup/
stack/TLS regions cannot be replaced. Incoming file/shared fixed replacement
now uses prepared backing and one transaction; its current acceptance is recorded
in the stage-6 mapping item and [VM profile](guest-virtual-memory.md). Public mprotect/munmap
failure returns now follow -1/errno. See [guest virtual memory](guest-virtual-memory.md).

The authored target memory backend implements aligned and requested-address
reservation, commit, uncommit, protection and release through those guest POSIX
operations. Requested addresses use NOREPLACE. Uncommit replaces pages with
fresh protected zero storage; recommit changes accessibility. Aligned trimming
cleans up only its still-owned suffix if an already released prefix could have
been reused. The HotSpot bridge supplies its real memory-method definitions;
no native host mapping or browser-specific path is involved.

Verification:

- `test-java-zero-memory` compiles the HotSpot-facing bridge and links that
  backend source into an observer with actual configured VM flags. Native Bash
  with ASan/UBSan passes 120 canonical assertions (94 shared, 26 legacy). They
  cover a 2.5-GiB sparse reservation, unchanged linear size, upper-half pointers,
  alignment, collisions, overflow, invalid protections, engine-stack protection,
  zero-fill after uncommit, fork isolation and partial replacement of a real
  file mapping without changing its file contents.
- Browser C, the production worker and actual offline Chromium pass the same
  scenario plus its launcher (121 assertions). Standalone direct, Node worker
  and offline file/Blob-worker consumers match 368 shared and 96 legacy bytes.
  The offline page retains all 30 executor files/1,808 assertions, its wait/
  terminal/launcher checks and no external runtime requests.
- Native and browser lifecycle gates pass 3,131 checks. Native allocation
  injection passes 2,456 checks, including all three replacement allocation
  points with page/file/reference/topology rollback and same-process retry.
  The i32-smoke and 30-file native sanitizer corpus pass; private process
  lifecycle, checkpoint, continuation and exec-matrix gates retain 198, 32,
  43 and 73 checks. The focused libc/ncurses SDK passes 1,084 function checks,
  excluding existing OpenSSL gaps; all eight large-file ABI combinations pass.
  All 40 legacy libc files retain 1,134 passing assertions; frontend packaging
  checks preserve current authored VFS bytes and offline references.
- All nine Zero reports share current patch/configuration fingerprints and
  matching artifact hashes. The memory report also hashes the compiled VM
  bridge object. A fresh full HotSpot attempt retains 358 objects and now
  reports only unavailable `posix_spawn` as its current compile diagnostic.
  This is not a completed JVM archive, launcher, matching image or GC gate.

Evidence is under `build/engine/logs/java-vm-*` and
`build/aux/java/zero/memory-probes/report.json`. File/shared fixed transactions,
broader mapping/error/fault/resource semantics, spawning, OS initialization,
safepoint/root integration and actual Java/GC/PlantUML acceptance remain required.
The full goal remains open.

## Fresh-image spawning

Public `posix_spawn`/`posix_spawnp` now use an engine-owned fresh-image
transition. The calling thread owns copied bounded inputs across an ordinary
evaluator yield; the driver prepares a private child kernel and namespace
without cloning the parent's image/evaluator. PID output and process-count
publication follow successful preparation. Failed candidates restore the
parent and retain no live child; observed candidate IDs are never recycled.

Attributes provide real/effective-ID reset, process groups, signal defaults
and starting masks. Ordered close/open/dup actions precede close-on-exec.
In-range already-closed descriptors are harmless, same-fd duplication clears
close-on-exec, and action paths have owned copies. PATH search uses the
parent's environment. The common loader preserves ordinary pathname errors
and resolves bounded explicit interpreter scripts, including the installed
`/bin/sh` Bash/POSIX-mode wrapper. See [guest spawn](guest-spawn.md) for the
contract, limits and unsupported scheduling/synchronous-caller cases.

Current evidence:

- Native ASan/UBSan Bash passes 194 parent assertions and the two assertions
  inside spawned WAST children. Production worker and actual offline Chromium
  pass all 197 including the launcher. Concurrent pthread callers, fresh
  globals, exact arguments/environment, descriptor/signal isolation, scripts,
  PATH, ordinary errors and task-limit refusal/retry are covered.
- Standalone direct, Node worker and actual offline Blob-worker consumers
  match 664 shared and 96 legacy bytes. Their explicit `portable` mode uses a
  binary child in the file-action case; full-runtime WAST-child coverage is
  retained separately. No server or cross-origin isolation is introduced.
- Native and browser private lifecycle suites pass 3,248 checks. Native
  allocation injection passes 2,768 checks, including all six spawn input-copy
  and two child-kernel allocation points. Pending-request/checkpoint lifetime,
  input mutation, empty child namespace and retired PID ownership are checked.
  This does not claim exhaustive fault injection of the whole driver path.
- Source-loader, process lifecycle, checkpoint, continuation and exec gates
  pass. The focused libc/ncurses SDK checks 1,086 functions, excluding the
  existing OpenSSL provider gaps. All ten Zero compiler/runtime reports have
  current patch/configuration fingerprints and artifact hashes.
- The full HotSpot compile progresses from 358 to 500 objects after enabling
  spawn and correcting diagnostics to preserve 64-bit thread identities.
  Its current compiler failure is `vmError_posix.cpp` requiring `siginfo_t`,
  native `ucontext_t` and native signal-handler installation. These require
  an actual WASTE VM-error/fault adapter. The partial archive is not a JVM.

Evidence: `build/engine/logs/java-spawn-*`,
`build/aux/java/zero/spawn-probes/report.json` and the offline embedding report.
VM error/fault delivery, remaining OS hooks, safepoint/root/GC integration,
the Java executable and matching target image, and offline PlantUML remain
required. The full goal remains open.

## Checked memory reads and the full HotSpot archive

The engine now provides a typed four-byte checked-read import, with a public
`waste_probe_read32` libc wrapper in both profiles. It reads only the caller's
guest memory, prepares the complete output before copying, preserves failed
destination bytes across COW allocation failure, and applies existing
protection/guard/file checks. Zero's actual SafeFetch implementation uses this
boundary, preserving errno without TLS-key or native signal/longjmp recovery.
See [memory probes and error support](guest-memory-probes.md).

A target-private ordinary-signal core and `vmError_waste.cpp` replace the
native siginfo/ucontext adapter. The core preserves installation masks/errno,
retains a full guest pthread identity for reporter interruption and rejects
dead targets. The VM-facing adapter reports absent native context honestly;
it does not convert evaluator faults into POSIX signal recovery. Native CLI
evidence now adds an execution outcome and original diagnostic while retaining
existing shell statuses. Actual VMError execution and automatic guest-fault
diagnostic integration remain open.

Verification:

- Native ASan/UBSan Bash passes 118 compiled assertions (100 shared, 18 legacy).
  Production worker and actual offline Chromium pass 119 with the launcher.
  Protected/unmapped/truncated-file reads, zero/unaligned/overlapping pointers,
  page crossings, per-thread errno, SafeFetch inside handlers and acknowledged reporter
  notifications are exercised.
- Native/direct/Node-worker and actual offline Blob-worker consumers match
  392 shared and 64 legacy bytes. Separate executions retain an evaluator
  trap versus explicit exit 127, callback exit 70, parked timeout, cancellation and session reuse.
- Native/browser private lifecycle gates pass 3,285 checks. Native allocation
  injection passes 2,866, including every checked-read output-COW allocation
  point (two single-page, four page-crossing). All 31 executor files pass,
  including 15 new raw checked-read/type assertions. The focused libc/ncurses
  SDK checks 1,087 functions; existing OpenSSL provider gaps remain excluded.
- The actual full HotSpot build succeeds after replacing native error/safe
  fetch assumptions and excluding ELF-specific WhiteBox support on WASTE.
  `libjvm.a` contains all 530 configured Wasm objects, 9,156,148 bytes. The link
  probe checks the upstream archive command's object inventory and each
  member's bytes rather than accepting an empty/partial archive.
- `java-zero-link-probe` calls real JNI_CreateJavaVM and DestroyJavaVM entry
  points. At that milestone its link report identified 75 unresolved symbols: target OS
  initialization/thread/stack/resource/library methods, Zero copy/SpinPause
  primitives, threaded C++ guards/runtime values, environ and fmodf. This is
  an executable-link failure, not a completed Java command or image.

Evidence is under `build/engine/logs/java-errors-*`,
`build/aux/java/zero/errors-probes/report.json` and
`build/aux/java/zero/link-probe/report.json`. The full goal remains open for
those real platform/runtime implementations, linked JVM startup, target native
libraries/classes, safepoint/root/GC acceptance and offline PlantUML.

## Owned thread stack metadata and Zero thread hooks

Shared-v1 libc now exposes a bounded `waste_get_thread_info` query backed by
actual engine-owned C-stack, guard and TLS arena metadata. It retains full
64-bit thread identities, samples the live compiler stack global for the
caller, and reports saved pointers for dormant peers. Failed full-record
output preparation preserves destination bytes. Legacy/untracked stacks are
explicitly unsupported. Finalization retains metadata; terminal threads do
not. The compiled probe exposed and resolved a real last-sibling-join issue:
discarding scheduler graph enrollment must not discard the surviving initial
thread's stack query. See [thread metadata](guest-thread-metadata.md).

The WASTE HotSpot adapter now implements stack/PID/TID queries, pthread
creation with its monitor-based suspended-start handshake, main/attached-thread
records, start notification and signal-mask restoration on detach. The shared
HotSpot identity type and persisted logger/tty/error/compiler/NMT fields retain
64 bits on wasm32, with zero as an unused sentinel. Native pointer-sized
arithmetic remains unchanged. Stack policy retains Zero's 32-bit base minima
and defaults before common guard/shadow/configuration adjustments; real VM
bootstrap must still validate and measure these choices.

Verification:

- Native ASan/UBSan Bash passes 110 compiled assertions; production worker and
  actual offline Chromium pass 111 with the launcher. The observer links and
  executes actual HotSpot stack/PID/TID methods across three guest threads.
  It checks rounded disjoint stacks, guard/TLS separation, blocked peers,
  errno, invalid/unaligned output, post-join lifetime and fork.
- Standalone direct, Node worker and actual offline Blob worker match 416
  shared and eight legacy observation bytes. Both offline pages retain
  `file://` boot without a server, external runtime requests or isolation.
- Native and browser private lifecycle probes pass 3,332 checks. Native
  allocation injection passes 2,966, including every measured two single-page
  and four cross-page metadata-output COW failure. Full/high-bit identities,
  `UINT64_MAX`, live/saved pointers, finalization and graph retirement are checked.
- All 32 installed executor regression files pass, including five new strict
  raw-ABI/type assertions. Existing native source-loader, process/checkpoint,
  continuation/exec and embedding ownership/allocation gates pass. The focused
  libc/ncurses SDK checks 1,088 functions; known OpenSSL gaps stay excluded.
- The full archive now contains 531 configured Wasm objects, 9,161,708 bytes.
  The actual JNI link reduces its unresolved list from 75 to 64, including the
  newly reachable complete thread call graph and stack policy. Archive members
  and bytes are audited against the upstream object command. The thread
  creation/attach/detach routines compile but have not run inside a JVM.

Evidence: `build/engine/logs/java-thread-info-*`,
`build/aux/java/zero/threads-probes/report.json` and
`build/aux/java/zero/link-probe/report.json`. Remaining target OS hooks, Zero
copy/pause primitives, the threaded C++ runtime, linked VM startup, matching
target native libraries/classes, safepoint/root/GC and offline PlantUML remain
required. The full goal stays open.

## Atomic Zero copy and cooperative pause

WASTE now supplies Zero's overlapping byte, short, int and long copy entry
points with sequentially consistent Wasm atomic operations for each element.
Direction follows the guest addresses, zero counts touch no memory, and the
array-copy variants retain the same per-element atomicity. The shared Zero
byte-copy dispatch selects this path on WASTE. HotSpot requires natural element
alignment, including eight bytes for long arrays; atomicity applies to each
element rather than a whole array copy.

`SpinPause` requests a guest scheduler handoff and preserves errno. A context
that cannot suspend may decline the hint without changing errno. The compiled
probe exercises overlap in both directions, unchanged source/canary data,
zero-sized copies, four concurrent reader/writer widths, protected page
boundaries and signal-handler use. The object disassembly is audited for actual
Wasm atomic loads and stores at all four widths.

Native ASan/UBSan Bash passes 1,043 assertions. The production worker and
actual offline Chromium pass 1,044 including the launcher. Native, standalone,
Node worker and offline Blob worker match 4,164 observation bytes; spinning
jobs also pass timeout, cancellation and subsequent reuse. The offline pages
remain self-contained. Evidence is under `build/engine/logs/java-primitives-*`
and `build/aux/java/zero/primitives-probes/report.json`.

The full archive contains 533 Wasm objects (9,166,098 bytes). The real JNI
link now reports 56 unresolved definitions, down from 64; it still cannot
produce a JVM. Threaded C++ runtime support, OS hooks, VM startup, target image,
GC/safepoint acceptance and offline PlantUML remain open.

## Binary32 remainder provider

Guest libc now exports `fmodf` using the pinned LLVM libc generic binary32
implementation in both legacy and shared-v1 profiles. The public math header
has the matching typed declaration. The legacy provider passes twelve native
ASan/UBSan WAST assertions and thirteen in both the production worker and the
actual offline browser, including the launcher. They cover signed zero,
subnormals, NaN/infinity, domain errno and unchanged errno on success. A
compiled shared-v1 probe checks the result bits and errno natively. Logs are
under `build/engine/logs/java-fmodf-*`.

The JNI link now resolves `fmodf` against shared libc and reports 55 remaining
symbols. This does not establish Java startup or the target runtime image.

## Zero frame diagnostics

The WASTE Zero adapter provides a diagnostic current frame with the sampled
guest compiler stack pointer and an absent native PC. Native signal contexts,
registers and C-frame senders are unavailable: context queries return empty
frames, and diagnostic output states that the native context is unavailable.
The empty Zero frame uses its default constructor, since the two-argument
constructor dereferences its ZeroFrame argument. The POSIX-style Java call
wrapper invokes the actual Java call directly; it does not claim native fault
recovery or evaluator-fault-to-VM reporting.

`make -C src/aux test-java-zero-frame` links the actual frame and thread adapter
objects into a compiled probe. Native ASan/UBSan Bash passes eleven assertions;
the production worker and actual offline Chromium pass twelve including the
launcher. These check the guest stack bounds, absent PC, null and non-null
unavailable contexts, and empty sender. The diagnostic printing and Java call
wrapper compile in the full archive but still need live JVM acceptance.

The full HotSpot archive contained 534 Wasm objects, 9,167,840 bytes. Its JNI
executable link then reported 48 unresolved definitions, down from 55. Logs
are under `build/engine/logs/java-frame-*`. This was a historical snapshot
before the current image refresh. Basic `java -version`, classpath main,
manifest-main JAR startup and one compressed-JAR resource lookup are now
verified as summarized in Stage 7; the C++ runtime, remaining OS hooks, broader
Java I/O, GC/safepoints and offline PlantUML remain open.

## HotSpot guest file hooks

The WASTE OS adapter opens files with close-on-exec, rejects directories and
oversized paths, and preserves filesystem errors while closing failed opens.
Its seek hook uses the actual 64-bit `off_t` profile, including offsets beyond
4 GiB. Modification-time comparison uses guest `stat` seconds and nanoseconds
with overflow-free ordering. A failed `stat` returns -1 and leaves its errno.
Explicit timestamp setting (`futimens`/`utimensat`) remains unsupported.

`make -C src/aux test-java-zero-os-files` links the actual adapter object into
a shared-v1 observer. Native ASan/UBSan Bash passes 25 assertions, and the
production worker and actual offline Chromium pass 26 including the launcher.
The checks cover close-on-exec, 64-bit cursor behavior, directories, path
limits, missing files and comparison against actual file metadata. They do not
establish JVM class-library or Java file API behavior. Evidence is under
`build/engine/logs/java-os-files-*`.

The full archive has 535 Wasm objects, 9,169,030 bytes. The JNI link now
reports 45 unresolved definitions, down from 48. Remaining OS and C++ runtime
hooks, linked VM startup, the target image, GC/safepoints and offline PlantUML
remain required.

## HotSpot guest library hooks

The WASTE HotSpot adapter loads libraries through the existing guest `dlopen`
service, copies bounded loader errors, and provides a `dlclose`-based platform
unload hook. Function pointers are guest table slots, so reverse native address
decoding reports unavailable with empty output and offset -1. No native PC,
ELF base address or symbol is invented. The existing guest loader's flat
namespace and other limitations remain in [dynamic lookup](guest-dynamic-lookup.md).

`make -C src/aux test-java-zero-os-library` compiles the actual adapter and
loads the real PIC lookup provider. Native ASan/UBSan Bash passes 19 assertions;
the production worker and actual offline Chromium pass 20 including the
launcher. They cover missing libraries, bounded/truncated error buffers,
successful loading and invocation, unavailable reverse lookup, and closing the
handle through libc. The HotSpot platform-unload wrapper compiles but has not
been exercised through a running JVM.

The full archive now contains 536 Wasm objects, 9,170,516 bytes. The actual JNI
link reports 41 unresolved definitions, down from 45. Logs are under
`build/engine/logs/java-os-library-*`; linked VM startup, remaining OS/C++
runtime hooks, target image, GC/safepoints and offline PlantUML remain open.

## HotSpot mapping capability boundaries

The WASTE memory adapter now provides ordinary `munmap`, delegates pre-touch
iteration to HotSpot's common atomic page-touch loop, and reports that large
pages are unavailable. A requested large-page configuration falls back to
ordinary guest pages with a warning; special-page reservations return an
unsupported error. These VM-facing methods compile in the full archive and
still require live JVM acceptance.

At that adapter checkpoint the requested-address file-map hook returned ENOSYS
without changing an existing mapping. It now uses transactional shared-file
replacement. Coherent inode views, backing retirement, actual file-backed Java
heaps and the current evidence are recorded in the stage-6 mapping item and
[VM profile](guest-virtual-memory.md).

That adapter checkpoint's native ASan/UBSan memory probe passed 134 assertions, including the
explicit unsupported result, retained mapping contents, unchanged file bytes
and invalid descriptor. The production worker and actual offline Chromium pass
135 with the launcher. Standalone direct, Node worker and offline Blob worker
match 424 shared and 96 legacy bytes. Evidence is under
`build/engine/logs/java-memory-map-*` and `memory-probes/report.json`.

The full archive contains 536 Wasm objects, 9,171,846 bytes. The JNI link reports
32 unresolved symbols, down from 41; this reduction includes methods that
explicitly return unsupported and is not evidence that file-backed heaps or
large pages work. JVM startup, C++ runtime, remaining OS hooks, coherent shared
file mappings, target image, GC/safepoints and offline PlantUML remain open.

## C++ ABI terminal calls and nothrow tag

The selected target now supplies the unversioned libc++ `std::nothrow` object
and the pure/deleted virtual-call entrypoints. The latter call guest `abort`,
so the process receives SIGABRT instead of continuing with an invalid virtual
call. Native ASan/UBSan Bash passes ten assertions; the production worker and
actual offline Chromium pass eleven including the launcher. Separate native
executions confirm signal 6 and status 134. The test observes nothrow tag
identity across guest threads; it does not establish the complete C++ runtime.
Run `make -C src/aux test-java-zero-cxx-abi` to rebuild the archive and probe.

The full archive contains 537 Wasm objects, 9,172,440 bytes. The JNI link now
reports 30 unresolved symbols, down from 32. In particular, `__cxa_guard_acquire`
and `__cxa_guard_release` remain required. Compiler-generated local-static
guards need single initialization, waiting, recursion handling, thread-exit
cleanup and fork serialization with full-width guest identities; a simple
single-thread guard is insufficient. Logs are under
`build/engine/logs/java-cxx-*`. JVM startup, the target image, GC/safepoints,
coherent shared file mappings and offline PlantUML remain open.

## C++ local-static guards

The Zero archive now supplies the compiler's local-static guard entrypoints.
The guard uses the engine's once/fork admission barrier, a waitable atomic
word and thread-exit cleanup. A compiler-generated C++ probe exercises
contending threads, fork during initialization, nested initializers, retry
after initializer thread exit, explicit abort and recursive initialization.
Native ASan/UBSan Bash passes 40 assertions; the production worker passes 41 including its
launcher. See [guest C++ guards](guest-cxx-guards.md) for scope and limitations.

The refreshed archive has 538 Wasm objects, 9,175,506 bytes; the actual JNI
link still fails with 28 unresolved symbols. Resolving guards does not yet
establish JVM startup, the target image or PlantUML acceptance.

## HotSpot environment access

The libc provider exports a process-image environment pointer accessor so a
guest module can use the same `environ` state without an imported-data
relocation. WASTE's actual HotSpot `os::get_environ` calls that accessor.
Native ASan/UBSan Bash passes 14 assertions for pointer identity, changes via
libc and direct assignment, and fork isolation. The production worker and
offline Chromium pass 15 checks including the launcher. The existing environment
synchronization restrictions still apply; see [guest environment](guest-environment.md).
The refreshed archive has 539 Wasm objects, 9,175,928 bytes. The real JNI link
still fails, with 27 unresolved symbols.

## HotSpot system temporary directory

WASTE's HotSpot system temporary directory is `/tmp`, matching the upstream
Unix implementation and remaining distinct from Java's `java.io.tmpdir`.
The compiled native ASan/UBSan probe passes 10 assertions, including creating,
writing, closing and removing a temporary file in that directory; the worker
and offline Chromium pass 11 checks including the launcher. The real
JNI link now has 26 unresolved symbols; its 540-object archive is 9,176,472
bytes. The Java executable and image are still incomplete.

## Guest processor capacity

Both libc profiles expose the session's one effective processor through the
configured and online `sysconf` selectors. HotSpot uses the online value and
honors a positive `ActiveProcessorCount` override. The compiled native
ASan/UBSan probe passes 16 assertions covering both selectors, errno, override
values, a guest thread and fork. The production worker and offline Chromium
pass 17 checks including the launcher. The native libc system suite and the
browser worker also pass the two legacy-profile selector assertions. This is
the current single-worker session contract,
not a report of host CPU inventory; see [guest threads](guest-threads.md).
The real JNI link has 25 unresolved symbols and its 540-object archive is
9,176,672 bytes. JVM startup, the image and PlantUML remain open.

## Resident memory budget visibility

The engine now exposes a versioned session budget snapshot through both libc
profiles. It reports aggregate resident-page limit, usage and peak when a
budget is attached, and explicitly reports unknown accounting otherwise. The
snapshot accounts for destination-page preparation before sampling. Native
ASan/UBSan and browser C lifecycle tests cover output errors, ENOMEM and
64-bit counts. The compiled guest passes eight native assertions and nine
offline Bash checks including the launcher; direct and Node-worker standalone
sessions and the offline Chromium Blob worker report their configured 128- and
256-page budgets. See
[guest memory budgets](guest-memory-budgets.md).

This is not a physical-memory query or an address-space limit. The ordinary
native and Bash adapters have no resident budget; choosing and enforcing their
capacity and connecting it to JVM ergonomics remain open. The refreshed JNI
link still has 25 unresolved symbols. The legacy libc wrapper also passes its
native system tests and three offline-browser checks including the launcher.

## Early HotSpot OS initialization

The target's `os::init` validates and publishes the guest page size and
configured processor count, then calls HotSpot's shared POSIX initializer.
Invalid zero/non-power-of-two pages or zero processors abort before publishing
state. The native ASan/UBSan guest gate passes 27 assertions: an observer
checks publication order and fatal paths, and a second compiled probe links the
actual HotSpot POSIX initializer and `PlatformMonitor` to exercise pthread
attribute initialization, a timed wait and cross-thread notification. Its
isolated VM-global page-set, logging and error machinery are test scaffolding;
the real POSIX initializer, monitor, OSInfo storage and libc execute. The
production worker and offline Chromium Bash page pass 28 checks including the
launcher. The actual POSIX probe also has matching output through native,
direct and Node-worker sessions and the offline Chromium Blob worker. Full JVM
startup, `os::init_2` integration, image construction and safepoints remain open. The
refreshed JNI link reports 24 unresolved symbols in a 541-object, 9,177,844-byte
archive.

## Second-phase HotSpot OS initialization

The target now invokes the shared POSIX phase, rejects requested NUMA and
native thread priorities because those capabilities are not implemented,
and propagates signal and stack initialization failures. It raises the guest
descriptor soft limit to its hard limit when requested and registers
performance-data cleanup at process exit when enabled. The compiled native
ASan/UBSan probe passes 30 assertions, including descriptor changes and a real
exit callback. POSIX, signal and stack entrypoints are observers in that probe;
their complete VM integration remains a startup acceptance requirement.
The production worker and offline Chromium Bash page pass 31 checks including
the launcher. Direct, Node-worker and offline Chromium Blob-worker standalone
sessions match the native output and execute the exit callback.
The refreshed JNI link has 23 unresolved symbols in a 542-object,
9,179,818-byte archive; the Java executable and runtime image remain open.

## Static JVM executable path

`os::jvm_path` reports the resolved guest executable path because this target
links the JVM into that executable. It uses the process-owned path capability,
preserves the result across cwd and `argv[0]` changes, and returns an empty
string if a positive-sized output is too short. The native ASan/UBSan probe
passes 19 assertions including fork and re-exec. The production worker and
offline Chromium Bash page pass 20 checks including the launcher. Direct,
Node-worker and offline Chromium Blob-worker standalone sessions match those
observations. This identifies the executable;
discovering `java.home` and building the matching image remain separate work.
The actual JNI link now has 22 unresolved symbols; its archive contains 543
objects and 9,180,322 bytes.

## Java image discovery

The target validates an explicit absolute `WASTE_JAVA_HOME`, otherwise tries a
colocated `<home>/bin` image and finally the installed package location. It
canonicalizes guest paths and accepts modular or exploded image layouts.
HotSpot now initializes `java.home`, the boot-library path, native-library
search path and extension paths, then calls the upstream boot-path selection.
See [guest Java image discovery](guest-java-image.md) for precedence, failure
and scope. Native ASan/UBSan Bash passes 100 assertions against synthetic image
markers, including actual upstream boot-path selection and relocated re-exec.
The JVM-global property, heap and logging parts of those isolated probes are
test scaffolding; no Java classes or image content execute. The production
worker and offline Chromium Bash page pass 101 checks including the launcher;
direct, Node-worker and offline Chromium Blob-worker sessions run the same
compiled probes. The refreshed JNI link has 21 unresolved symbols in a
545-object, 9,186,344-byte archive. The matching image, basic VM startup,
resource lookup and package installation are verified in the native runner;
JAR breadth, JVM thread/GC acceptance, browser execution and PlantUML remain
open.

## Enforced runtime memory quota and HotSpot view

Native CLI and ordinary Bash adapters now attach an enforced 32,768-page
resident-memory quota by default (2 GiB). Native `wat`, `wasm`, and per-file
`wast` execution accept `--max-memory-pages N` (1 through 32,768); the browser
worker protocol accepts `executionLimits.maxMemoryPages`, with zero restoring
the default. The standalone session API retains its explicit caller-provided
quota. The cap measures engine-accounted resident guest pages across the
session; it is not a total host/browser memory guarantee or a guest address
space cap. HotSpot's WASTE memory adapter consumes this versioned snapshot for
its effective total/free-memory values and refuses startup when accounting is
missing or inconsistent. Its wasm32 view is clamped to 4 GiB, while production
adapter caps currently top out at 2 GiB.

The compiled HotSpot adapter was exercised against the real guest budget
provider: the native ASan/UBSan WAST passes 33 assertions, and custom 128-page
native Bash execution verifies the configured total and allocation/free
behavior. Direct and Node-worker tests pass at 128 and 256 pages and check
unaccounted/error cases; the production browser worker passes its cap scenario.
An offline Chromium Blob-worker acceptance hook checks the same compiled
HotSpot objects against those limits and error output. Adapter lifecycle checks
pass 61 native resource assertions, 3,356 browser lifecycle checks, and the
existing process-group and terminal-descriptor sanitizer gates. Remaining
constraints include host/browser overhead beyond the resident-page count,
sparse virtual reservations, and the absence of full JVM/collector integration.

The actual JNI executable link remains incomplete: 19 unresolved OS methods in
a 546-object, 9,187,618-byte archive. Java startup, runtime-image construction,
and PlantUML execution remain unimplemented.

## Objective and completion boundaries

Build an interpreter-only OpenJDK Java executable for WASTE's wasm32 guest
ABI. Install it as `/usr/bin/java`, backed by a matching Java runtime image,
and run the same installed guest bytes through the native C runtime, browser
Bash, and the standalone command-session API.

Implement reusable pthread and supporting system capabilities in the shared
C engine and guest libc. The user explicitly wants these capabilities even
where they require more work than a Java-specific workaround. Correct thread
semantics are part of the deliverable, rather than successful JVM startup
through no-op synchronization or disabled service threads.

Track three acceptance boundaries separately:

1. **Thread runtime:** compiled C/C++ guest programs have independent thread
   stacks, TLS, errno, waits and signal masks; share process resources; and
   synchronize correctly under the engine scheduler.
2. **Java command:** OpenJDK Zero boots, runs classes and JARs, handles Java
   threads, monitors, native methods, GC, I/O and shutdown, and remains
   cancellable in both C runtimes.
3. **PlantUML:** the installed JAR renders reviewed diagrams to SVG offline,
   using packaged fonts and a declared layout backend. This is the first
   substantial application acceptance gate, after Java command acceptance.

No implementation stage is complete merely because it compiles or prints
`java -version`. Preserve the scope of each gate when recording results.

## Chosen architecture

Start with OpenJDK **21u Zero**, pinned to a reviewed upstream revision during
stage 0. This is a proposed compatibility baseline, not a claim that an
unmodified upstream build targets WASTE. Reconsider the major version only
with a recorded build or compatibility reason before committing the port.

```text
PlantUML / other Java classes and JARs in the guest VFS
                    |
OpenJDK class libraries + Zero interpreter + native Java libraries
                    |  compiled as wasm32 guest code
          /usr/bin/java + WASTE shared guest libc
                    |
Shared C engine: processes, threads, memory, atomics, waits, signals, VFS
                    |
         native runtime or offline browser runtime
```

Initially link the JVM and required native Java libraries into one
`build/aux/java/java.wasm`; keep WASTE libc shared. Use OpenJDK's built-in
native-library registration mechanisms where applicable. This avoids making
separate `libjvm.so.wasm` distribution a prerequisite. Additional guest JNI
libraries can use WASTE's existing shared-library loader after its thread
and lifetime rules are verified.

Keep the Java runtime image under the proposed guest path
`/usr/lib/jvm/waste-openjdk-21/`, including `lib/modules`, configuration,
release metadata and notices. Discover `java.home` from the installed layout
and explicit configuration, independently of cwd and the spelling of argv[0].
The Wasm executable alone is not a complete Java installation.

Use **concurrent guest threads on one engine worker** first. Schedule them
at bounded opcode checkpoints and explicit blocking imports. This must provide
correct synchronization and forward progress without host pthreads, browser
workers per guest thread, SharedArrayBuffer or cross-origin isolation. Actual
execution on several host cores is later work; keep the ownership model ready
for it without claiming it in initial acceptance.

All suspension uses engine-owned evaluator state and ordinary `EXEC_YIELD`
return propagation. Do not add Asyncify or a second JavaScript JVM, scheduler,
filesystem, JNI resolver or process model.

## Verified starting point

The following observations describe repository code at plan creation; audit
them again when implementing, since other active work can change the baseline.

| Area | Existing implementation | Required work |
| --- | --- | --- |
| Scheduler | `src/engine/process_driver.{c,h}` selects processes and resumes explicit continuations. | Select process/thread identities, with independent thread continuations and waits. |
| Process resources | `src/engine/store.h` combines image ownership, continuations and virtual regions in `native_process_capsule`. | Separate shared process resources from thread execution state without cloning the process for each thread. |
| Waits and signals | `src/engine/lib/include/kernel.h` gives each process kernel one `posix_wait_record`, signal mask and pending set. | Per-thread waits/masks and directed pending signals; retain process pending signals, dispositions and alarms. |
| pthread declarations | `src/vfs/usr/include/pthread.h` exposes partial layouts; create/join, condition variables, keys and once are unavailable. | Implement and audit a versioned pthread ABI and a documented supported API set. |
| Mutex implementation | Shared-v1 `src/aux/libc/mutex.c` implements normal/error-checking/recursive ownership, contention, try/timed locking and attributes; legacy retains five no-ops. | Integrate locks into shared libc mutation and complete the remaining synchronization APIs. |
| libc state | Shared-v1 errno/messages use compiler TLS; heap mutation uses a static mutex and engine scopes. FILE state uses recursive locks and pinned global-flush snapshots. | Audit/synchronize the remaining global state and complete cancellation/fork integration. |
| Thread code generation | No guest emulated-TLS provider is established; `src/aux/clang/runtime.cmake` disables libc++/libc++abi threads. | A tested compiler TLS path and a separately validated threaded C++ runtime profile. |
| Wasm atomics | The opcode metadata marks primary prefix `0xfe` unsupported; a shared limit flag exists in parser data types. | Complete shared-memory and atomic instruction handling across all engine layers. Shared backing pages alone do not implement the Wasm threads feature. |
| Virtual memory | Process-owned regions, protections, page backing and mmap already exist. | JVM reserve/commit, alignment and stack requirements; TLS/stack accounting and explicit safepoint behavior. |
| Command embedding | `src/engine/session/` and `src/html-rt/command/` already launch installed commands and retain outputs. | Thread-aware quotas, teardown, cancellation and Java resource packaging. |
| Graphviz | `src/aux/dot` provides hierarchical layout, SVG, estimated font metrics and Expat-backed HTML-like labels; PlantUML renders the Unicode class fixture natively and in offline Chromium. A 512-node Java child probe drains large SVG and verbose stderr concurrently. | Record any remaining renderer compatibility requirements. |

Read [architecture.md](architecture.md), [techniques.md](techniques.md),
[guest-sdk.md](guest-sdk.md), [embedding.md](embedding.md),
[submodule-policy.md](submodule-policy.md), and the
[auxiliary-package skill](../skills/add-aux-binary/SKILL.md) before implementation.
Some older SDK prose describes capabilities superseded elsewhere; reconcile
claims against current providers and executable probes rather than assuming
every descriptive paragraph is current.

## Ownership and ABI contract

Establish this split before exposing thread creation:

| Owner | State |
| --- | --- |
| Session/store | Process and thread ID allocation, scheduler queues, shared budgets, host-service capabilities and cancellation generation. |
| Process | PID, parent/group/session, address space, image and library namespace, memory/table objects, ordinary Wasm globals, descriptors/OFDs, cwd, credentials, environment, pthread key definitions/destructor functions, signal dispositions, process-pending signals and alarm. |
| Thread | Opaque TID/handle generation, lifecycle/join state, evaluator frames and linked-call continuations, root entry/result, C stack, ABI stack/TLS context, errno, thread-specific key values, signal mask/thread-pending signals, cleanup records and one current wait. |
| Synchronization object | Type, initialized/generation state, owner/count or readers, waiter queues and lifetime references, scoped to its process or explicitly supported shared backing. |

Do not clone ordinary mutable Wasm globals or library data per thread. Imported
memory, tables, GOT bindings and process globals retain one process identity.
Give the compiler's ABI context globals, particularly `__stack_pointer` and
any selected TLS-base global, explicitly thread-local bindings or a checked
save/restore mechanism across **every** linked provider. Audit executor scratch
buffers, non-local-jump tokens and active-engine caches for the same split.

Version new kernel records under the guest `waste/abi/` boundary. Use fixed
width fields and integer guest addresses/handles, not host pointers or host
pthread layouts. Preserve supported legacy imports and static initializers
where possible. If a public layout or shared-memory import type must change,
make the ABI/profile selection explicit, rebuild affected consumers and fail
incompatible loads clearly. Never silently relax Wasm memory or call typing.

Wait queues must retain copied interests and stable identities, not pointers
into guest memory. Revalidate guest ranges on completion, and invalidate stale
waiters on object destruction, address reuse, unmapping, exec and teardown.
Acquisition, timeout, signal, cancellation and destruction must have one
serialized completion decision; retries cannot acquire a lock twice.

## Implementation stages

### 0. Pin the source and establish executable porting probes

- [x] Record the OpenJDK revision, boot/build JDK requirements, Clang/LLD
  versions and selected Java library dependencies. Add upstream inputs as
  read-only dependencies through an explicit source setup step; builds must
  not download or modify them implicitly.
- [x] Stage under `build/aux/java/source/`. Keep port patches, source/build
  profiles, scripts and dependency records in `src/aux/java/`. Separate host
  generators/build-JDK tools from guest objects and target image generation.
- [x] Audit the Zero interpreter, launcher, POSIX OS layer and native
  `java.base` dependencies. Produce a symbol/capability matrix identifying
  each dependency's owner, actual semantics, probe and implementing stage.
  Include compiler-rt, C++ ABI, TLS, atomics, math, JAR compression, large-file
  offsets, clocks, entropy, loader and mapping behavior.
- [x] Inspect existing Wasm ports as reference patch sets, preserving their
  provenance. Separate useful CPU/build changes from Emscripten-specific JS,
  pthread, filesystem and libffi dependencies.
  See the [pinned port review](../src/aux/java/reference-ports.md) and its
  provenance metadata; none of those hosting shortcuts establishes WASTE
  runtime acceptance.
- [x] Build production-path probes for mixed-signature calls, blocking and
  nested callbacks, compiler TLS, shared-library stack context and atomic code
  generation. Evidence is in `build/aux/java/probes/report.json` and the
  scalar-call acceptance described in Stage 5. These probes identify the ABI
  and runtime boundaries; they do not establish JVM acceptance.
- [x] Freeze and record the exact pthread layouts, stack/TLS strategy,
  shared-memory profile and FFI contract used by the Java target. The
  [pthread ABI](guest-threads.md), [thread-local storage ABI](guest-tls.md),
  [memory profiles](guest-memory-profiles.md) and
  [scalar-call ABI](guest-scalar-calls.md) document the selected layouts and
  compiler contract; compiled lifecycle and ABI probes pass. Broader JVM JNI
  callback reentrancy remains a separate open acceptance gate.
- [x] Measure the current VFS footprint. On 2026-11-11, the installed tree has
  1,233 regular files and 307,759,265 bytes, including the full Java image and
  bundled fonts; generated HTML transport and runtime allocations remain
  outside this figure.
- [x] Inventory the selected target modules, native archives and fonts; measure
  full/compact runtime package and page sizes, startup, guest thread/page use
  and command-engine Wasm memory; set Java-specific package/page budgets.
  Evidence and the compact nine-module closure are recorded in stages 8–9.
- [x] Measure host resident memory during native Java startup. On 2026-11-11,
  `java -version` took 10.29 seconds and peaked at 657,952 KiB RSS for the
  native runner process, including the engine, guest image and Wasm decode.
  The sample is recorded in `build/aux/java/native-startup-rss.json`.
- [x] Measure outer-browser memory during the installed PlantUML browser run.
  The rebuilt offline Chromium `file://` Graphviz class acceptance passed on
  2026-11-12 after 1,140.21 seconds. Across Chromium and its descendants, the
  sampled peak was 3,994,912 KiB summed RSS and 2,254,876 KiB summed PSS over
  15 processes; PSS apportions shared resident pages. The report is
  `build/html-rt/offline-browser-check/plantuml-graphviz-browser-memory.json`.
- [x] Measure observed Java thread-stack use during startup and rendering.
  With `WASTE_STACK_METRICS=1`, the HotSpot WASTE stack adapter records the
  deepest stack pointer sampled by its stack queries for each Java
  thread. Startup observed 8 threads and a maximum 432,800-byte depth in a
  1 MiB stack; the PlantUML Graphviz render observed 12 threads and a maximum
  465,600-byte depth in a 1 MiB stack. These are sampled depths, not an exact
  watermark between queries. Reports are
  `build/aux/java/runtime-tests/stack-usage-startup.json` and
  `build/aux/plantuml/class-graphviz-rss.json`; reproduce startup with
  `make -C src/aux test-java-stack-metrics`.
- [x] Measure host RSS during native PlantUML rendering. On 2026-11-12, the
  compact-profile Graphviz class render took 349.37 seconds and peaked at
  560,480 KiB RSS for the native runner, measured by sampling the runner's
  `/proc/<runner-pid>/status` `VmHWM` every 100 ms. The report is
  `build/aux/plantuml/class-graphviz-rss.json`; rerun the measurement with
  `make -C src/aux test-plantuml-graphviz-class-render`.

Acceptance: a reviewed dependency/ABI matrix and reproducible probes identify
the work needed to boot Zero without unavailable calls being accepted by
compile-only configure checks. Record unknowns with a named resolving gate;
do not interpret configure success as OS support.

### 1. Separate thread execution from shared process resources

- [x] Introduce engine-owned thread records and non-recycled integer TIDs.
  Every existing process begins with one initial thread; preserve ordinary
  single-thread command behavior while moving its execution state. Monotonic
  IDs refuse wraparound instead of recycling generations.
- [x] Move continuations, wait state, signal-mask/delivery scope and
  thread-specific non-local-control state out of the process singleton.
  Preserve existing process image, region, module and provider ownership.
- [x] Extend driver selection and active-context lookup to `(pid, tid)`.
  Schedule fairly across processes and their runnable threads; creating many
  threads must not indefinitely starve another process or host event pumping.
  Keep ordinary dispatch/context switching allocation-free; allocate bounded
  thread/continuation storage at lifecycle or explicit growth boundaries.
- [x] Generalize READ/WRITE/SELECT, sleep, record locks and child-wait paths
  to the calling thread. One blocked thread must leave sibling threads
  runnable. Retain independent process alarms and aggregate the earliest
  deadline across all thread waits and process alarms.
- [x] Define last-thread exit, initial-thread `pthread_exit`, return from C
  `main`, process `exit` and fatal signal behavior, and preserve WAST-handler
  child lifetimes. Returning from a worker routine exits that thread;
  returning from `main` exits the process.
  Internal synchronization deadlock must not be reported as ordinary stdin
  readiness or success; retain explicit diagnostic/cancellation behavior.
- [x] Add distinct per-session thread-slot quotas, allocation-failure rollback
  and joinable/detached lifetime accounting without charging shared
  memories/files twice. The evaluator has explicit call/operand/local/control bounds in
  `runtime_internal.h`, checked before frame growth; validation and Wasm loading
  reject declarations beyond the configured local limit. Allocation refusal is
  handled by the resource-failure gates. The bounded-storage audit is closed
  by these source guards, N/B lifecycle/allocation tests and current memory
  measurements in [the final audit](java-final-acceptance.md). A separate
  evaluator-byte quota is not exposed by this ABI. Thread limits are distinct from process limits.

Acceptance: private native sanitizer probes schedule two evaluator contexts
over one process memory/table graph; blocked and CPU-bound peers progress;
all existing single-thread scheduler/continuation/session gates still pass.
Browser tests execute the same paths through ordinary resume exports.

### 2. Implement shared-memory metadata, atomics and wait/notify

- [x] Carry sharedness, address width and maximum limits through WAT parsing,
  encoding, binary decoding, validation, instantiation and import matching.
  Support the actual threaded Clang/LLD output without weakening validation.
- [x] Implement the standard Wasm atomic load/store, RMW, compare-exchange,
  fence, wait32/wait64 and notify operations needed by the chosen profile.
  Test widths, alignment traps, bounds, integer wraparound and result values.
- [x] Implement non-interleaved atomic operations and required ordering in
  the single-worker executor. Route all relevant memory access paths through
  this model; do not rely on one compiler-generated C statement being one
  atomic guest action. Record requirements for a future multicore backend.
- [x] Add bounded engine wait queues keyed by address-space/backing identity
  and offset. Comparing a wait word and registering its waiter must be one
  indivisible operation. Implement mismatch, timeout and notification results
  and the specified behavior for non-shared memories.
- [x] Add a generic versioned libc wait/wake primitive where pthreads require
  behavior beyond the Wasm instruction interface, with explicit clock,
  interruption and cancellation contracts. Keep both on the same scheduler.
- [x] Define threaded/legacy guest profiles where distinct memory import
  types require distinct artifacts. Build matching libc and provider images
  from the same sources, explicitly selected by the runtime profile. Preserve
  legacy guest execution and reject mixed incompatible graphs.

Acceptance: portable WAST covers atomic language behavior and wait outcomes;
compiled C/C++ atomic probes cover emitted instructions and publication.
Controlled schedules prove no lost wake between compare and enqueue, timeout
and notify, or mapping destruction and late completion. Native/browser agree.

### 3. Add thread lifecycle, stacks, TLS and thread-safe libc

- [x] Implement create, return/exit, self/equal, join and detach, plus the
  attributes required for stack sizing, guard sizing and detached creation.
  Publish a thread only after its stack, evaluator, TLS and entry trampoline
  are valid; failure must release partial allocations.
- [x] Reserve nonoverlapping C stack/TLS regions with checked bounds, separate
  from Zero's own Java frame storage. Define guest guard faults and an explicit
  stack-overflow path without depending on host SIGSEGV recovery. Reclaim a
  thread's active stack only after control has left it.
- [x] Implement one verified compiler TLS strategy. Prefer linker TLS
  templates plus per-thread base/init support if the existing toolchain can
  provide it; use compiler-rt emulated TLS only as an explicit audited
  alternative. Verify `_Thread_local`, C++ `thread_local`, initialization,
  alignment and linked-module behavior; do not mix two implicit TLS models.
- [x] Implement pthread keys and destructor iterations, key deletion/reuse,
  C++ TLS destructor registration, thread cleanup records and thread-local
  errno. Make `__errno_location` return the calling thread's storage,
  including inside linked libraries.
  Thread-local errno, private callback code lifetime leases and driver-owned
  resumable thread finalization, the public key registry and destructor
  iteration, compiler C++ TLS destructors and paired cleanup scopes are
  implemented and verified below. Deferred cancellation routes through these
  records in stage 4; it is not enabled by this completed prerequisite.
- [x] Implement core normal-mutex exclusion/ownership over the stage-2 wait
  primitives and replace the shared-v1 mutex no-ops. The compiled
  `test-java-pthread` gate passes against both provider profiles.
- [x] Audit and synchronize the selected shared-libc state used by the JVM:
  allocator/memory growth, FILE locking/buffering, environment, locale/time,
  random state and exit/atexit handling. Preserve documented non-reentrant
  APIs without making their internals unsafe. On 2026-11-11,
  `test-java-allocator`, `test-java-stdio`, `test-java-environment`,
  `test-java-libc-state` and `test-java-exit` passed their concurrent compiled
  C/C++ probes in both provider profiles.
- [x] Bootstrap allocator/thread locks without recursive allocation or
  dependence on an uninitialized thread runtime. Locks protecting pure
  mutation must not yield or publish half-written state.
- [x] Add a threaded C++ runtime build profile, with working synchronization
  and static-local initialization guards. Keep the existing compiler's
  single-thread profile explicit until it is separately migrated and tested.
  `make -C src/aux clang-cxx-threaded` now configures isolated pthread-enabled
  libc++/libc++abi archives under `build/aux/clang/cxx-threaded`; C++ thread,
  synchronization, guard and teardown acceptance passes through
  `test-clang-cxx-threaded`: four `std::thread`s exercise `std::mutex`,
  `std::condition_variable`, concurrent local-static guards, thread-local
  destructors and process exit. The native gate passes 8 WAST checks, and the
  offline-browser gate passes the same scenario plus its launcher (9 checks).
  The thread-disabled `clang-cxx` bootstrap profile remains separate. The
  configure uses the bundled CMake with its bundled library path.

Acceptance: compiled guests show isolated stack addresses, errno and TLS,
shared globals/heap/tables, correct join/detach destruction, and concurrent
allocator/stdio use through forced scheduling points. Exercise thread-create
failure at each allocation and prove clean session reuse after destruction.

### 4. Complete synchronization and process/thread interactions

- [x] Provide public cooperative `sched_yield` through the engine scheduler,
  retaining runnable state and process-first fairness without a clock or fake
  wait. Verify both libc profiles, call forms, signal/non-local recovery,
  continuation/fork ownership and session interruption in both runtimes.
- [x] Extend core mutexes with error-checking and recursive behavior,
  try/timed locking, attributes and static initialization. Validate ownership
  and recursion; return pthread error numbers directly without setting errno.
  Keep semaphore APIs' distinct return/errno convention.
- [x] Implement condition init/destroy, signal/broadcast and wait/timedwait,
  including clock attributes. Atomically release the mutex and enqueue the
  waiter; reacquire the mutex before completing normal and timeout paths.
  Predicate loops, spurious/raw wakes and forced schedule cases are covered in
  [condition tests](guest-conditions.md). Deferred-cancellation integration
  remains a separate open requirement.
- [x] Implement `pthread_once`, rwlocks and semaphore operations required by
  the audited POSIX/OpenJDK profile. Include initializer reentry/exit retry,
  reader/writer progress and specified timeout/error behavior, excluding
  deferred-cancellation delivery.
  Unnamed process-private semaphore operations and forced schedules are
  implemented above. Once publication, initializer exit/retry and fork admission
  are implemented in [guest once initialization](guest-once.md); process-private
  read/write locks and controlled schedules are implemented in
  [guest read/write locks](guest-rwlocks.md). Deferred-cancellation integration
  remains open.
- [x] Complete deferred pthread cancellation and cleanup at all documented
  cancellation points. Shared-v1 now provides `pthread_cancel`, cancel-state
  control, deferred-only type selection, `pthread_testcancel`, engine-owned
  per-thread pending/enabled state and cancellation delivery for word waits,
  `pthread_join`, condition waits, semaphore waits, `select`, `pselect`, and
  `poll`, `sleep`, `nanosleep`, `clock_nanosleep` and `usleep`, `tcdrain`,
  descriptor `read`/`write`
  and `readv`/`writev`,
  blocking `fcntl(F_SETLKW)` record-lock waits, also exposed through cancellable
  `lockf(F_LOCK)`, `sigwait`, and blocking
  `wait`/`waitpid`/`waitid`, `open`, `openat`, `creat`, `close`, `pread`, `pwrite`, `fsync`,
  `fdatasync`, `msync`, `pause` and `sigsuspend`. The `msync` entry path checks pending cancellation
  before dispatching the synchronous mapping flush; the cleanup suite exercises
  a self-canceling worker and verifies that it never reaches the operation.
  Canceled blocking stdio reads and writes release the per-stream
  lock during cleanup. `fread`/`fgetc` also check pending cancellation after
  acquiring that lock even when buffered bytes mean no descriptor import runs;
  native and offline-browser acceptance queues cancellation while the worker is
  parked immediately before consuming a prefilled `FILE` buffer through both
  `fgetc`, `fread`, and `fgets`, then checks `PTHREAD_CANCELED`, one cleanup
  call, no return from any call, and successful stream-lock reacquisition. Deferred
  cancellation enters
  the existing pthread-exit finalizer, without host C++ exception machinery.
  Native and offline-browser acceptance cancel `pthread_cond_wait` and
  `pthread_cond_clockwait` waiters, `pselect`-,
  pipe-read-, full-pipe-write- and record-lock-waiting threads,
  including `lockf(F_LOCK)` after checking a child-held lock with `F_TEST`
  and `F_TLOCK`,
  verify cleanup sees the reacquired mutex for both condition cases, and check
  `PTHREAD_CANCELED`. Native and offline-browser acceptance cancel a thread
  parked in `sigwait` or blocked on a child with `waitpid` or `waitid(WNOWAIT)`;
  the browser cleanup session passes 244 checks, including deferred delivery
  at positional I/O, `open`, `openat`, `close`, file synchronization, and
  stream I/O after a disabled pending request. It also cancels threads blocked
  in `readv` and `writev`, checking cleanup and the canceled join result. The
  clockwait case also overrides a monotonic condition's clock with realtime
  for a timed wait and checks invalid-clock error behavior. The
  native and offline-browser cleanup suites also verify that a pending
  self-cancellation is delivered at `msync` before its synchronous flush,
  `clock_nanosleep` before entering its timed wait, and `pause`/`sigsuspend`
  before their signal waits. Process-alarm probes interrupt `nanosleep` and
  `pause` and `sigsuspend` through a caught handler. The clock-aware sleep
  accepts realtime and monotonic clocks, relative deadlines and absolute
  `TIMER_ABSTIME` deadlines; it returns error numbers directly and preserves
  `errno`. A process-alarm probe interrupts `nanosleep` and checks its returned
  remaining interval is normalized, nonzero and shorter than the request.
  Unsupported socket stubs also honor cancellation at `accept`, `connect`,
  `send`/`sendto`/`sendmsg`, and `recv`/`recvfrom`/`recvmsg` before returning
  `EOPNOTSUPP`.
  Blocking `pthread_rwlock_rdlock`, `pthread_rwlock_wrlock` and their timed
  variants now expose deferred cancellation while parked. Their cleanup removes
  the queued waiter, releases a grant that raced cancellation, and wakes the
  next eligible waiter. `make -C src/aux test-java-rwlock` passes 255 native
  WAST assertions and the controlled lost-grant schedule suite. The same
  253-word observation stream passes through the actual offline embedding page
  and Blob worker with `test-java-rwlock-browser`.
  `creat()` is provided through `open()` with `O_WRONLY | O_CREAT | O_TRUNC`;
  its isolated command verifies pending cancellation, cleanup execution,
  canceled join result and that the call does not return. The offline browser
  acceptance also passes this probe. In the compiled C loader probe, the DSO
  constructor publishes a readiness marker and suspends in `pause()` while
  `dlopen` is active. The main thread observes the marker and cancels the loader
  owner from another thread. Native, Node worker and offline Chromium runs
  verify the owner joins as `PTHREAD_CANCELED` and a subsequent load sees the
  failed image. The same gates cancel a separate thread while `dlclose` is
  suspended in the DSO's yielding destructor and verify the canceled join
  result and failed-image state in all three runtimes. The native cleanup WAST
  fixture now has 263
  assertions.
  This complements the engine lifecycle test for cancellation of a yielding
  constructor owner and its same-path waiter.
  The implemented `fclose`, `fflush`, `fseek`/`fseeko`, `ftell`/`ftello`, and
  `rewind` stream entry points now check pending cancellation around their
  stream operations, with `fclose` delivering only after close-state cleanup.
  The native cleanup suite now passes 263 assertions. Its offline Chromium gate
  separately verifies queued cancellation at `fseek`, `ftell`, `fflush`, and
  `fclose`, including one cleanup call, no operation return, and stream-lock
  recovery after each canceled call.
  Static finalizer termination now has its own repair before user cleanup.
  The common libc v2 entry point retires all claimed exit nodes owned by the
  terminating thread and drops every recursive dispatch-lock interest after
  the driver has discarded its abandoned evaluator frames. No new termination
  record or lease is needed, so the full 1,024-slot pool can still drain.
  Nonempty static drains bind the common dispatcher when no custom binding
  exists, outside mutation and followed by a fresh LIFO search. Empty drains
  do not claim that binding, and private custom v1/v2 dispatchers retain their
  existing cleanup contract. The retained v1 fixture now explicitly performs
  an empty static drain before installing its dispatcher, then drains a real
  atexit callback with that binding retained. Its 208-byte stream has 54 runtime
  and six boundary assertions (61 with the launcher).

  The compiled DSO-profile fixture adds 90 WAST assertions for two nested
  foreign-code callbacks ending in bare pthread_exit, explicit exit with
  stack-backed cleanup/TLS/key destructors, or deferred cancellation while
  waiting. Cleanup drains untouched plain/home registrations; neither claimed
  callback restarts. Correct join values, cleanup/TLS/key ordering, final close
  and full lease-pool recovery produce a 352-byte stream. Native WAST and the
  native ASan/UBSan runner pass; native, standalone, Node worker and actual
  offline Chromium agree on all 352 bytes. The same current fixture times out
  against the saved prior provider. The full scoped profile now passes 215 assertions
  (216 with the launcher), and the existing v1, cleanup, exit and seven forced
  callback/fork native gates pass. Their standalone/worker and offline
  Chromium parity cases also pass. The v1 compatibility stream passes native
  sanitizers and browser parity with both static-drain cases. Evidence is in
  `build/java-exit-termination-*.log`,
  `build/aux/java/exit-termination/report.json` and
  `build/aux/java/dso-profile/report.json`. The browser parity case is
  `exitScopeTermination` under `test-java-dso-profile-browser`. With the
  refreshed provider, the installed JVM, direct command API and actual offline
  Chromium again pass two automatic native-library unload cycles and Java reuse.
  This does not establish repeated exit from an already executing termination
  handler, interrupted loader dependency recovery or arbitrary private custom
  dispatcher cleanup.

  Repeated cancellation during termination now has a shared engine boundary.
  An explicit pending exit, an acted-on cancellation request or active
  finalization already owns the thread result. Further requests to a live
  terminating TID return success without queuing a second delivery. The same
  predicate covers explicit tests, word/descriptor waits, joins and scheduler
  readiness. Successful dispatcher entry clears pending and cancel-wait
  interests and starts cleanup with cancellation disabled, preserving the saved
  result. Accepted explicit exit and acted-on cancellation disable cancellation immediately;
  invalid-SP preflight preserves its input fields. Thread completion clears stale
  cancellation interests and subsequent requests return ESRCH.

  The compiled companion adds 80 canonical assertions across normal return
  with disabled pending cancellation, explicit exit and acted-on cancellation.
  Cleanup/TLS/key callbacks verify and retain disabled cancellation, wait while a peer
  makes two more requests at each stage, and call pthread_testcancel before
  completing. All eight stages finish in order; join retains 79, 71 or
  PTHREAD_CANCELED, stack arguments survive and all 1,024 callback slots are
  recovered. The prior engine exposes enabled cleanup state after explicit
  and canceled exits; the updated engine starts disabled. An earlier
  enable-during-finalization stress also trapped with `thread exit requires a
  live shared-v1 thread`; that is defensive evidence, separate from the final
  public-entry test. The native engine completes all 312 bytes.
  `test-java-dso-profile` now passes 295 assertions (296 with the launcher).
  Native warnings-as-errors ASan/UBSan and Node C lifecycle gates pass 3,536
  checks, and allocation-failure coverage remains 3,026 checks. Private checks
  include stale pending bits, state setters, genuine wait/wake, self-join
  errors, committed-result retention and cancellation-preserving rollback.
  Evidence is in `build/java-finalizer-recancel-*.log`,
  `build/aux/java/finalization-cancel-before.json` and the DSO-profile report.
  The embedding parity record is `finalizationRecancel` under the scoped gate.
  The 312-byte companion passes the native ASan/UBSan runner with the VFS held
  under its shared install lock. Native/standalone/Node worker and actual
  offline Chromium agree byte-for-byte; Chromium also passes all 3,536 private
  C checks with only file/Blob requests. The existing v1, key, cleanup and seven
  forced callback/fork gates pass natively and through their browser parity
  cases. Native Java again completes both automatic unload cycles and reuse.
  The first sanitizer attempt overlapped an install and failed mounting a JDK
  file; only the stable rerun is acceptance evidence, recorded in
  `build/aux/java/finalization-cancel-sanitize.json`.
  The state-entry correction follows the POSIX cleanup requirement referenced
  in glibc's `__do_cancel`; the earlier preserve-visible-state experiment was
  corrected before acceptance. Destructors keep cancellation disabled in the
  public regression; private stale/reenabled-bit probes check defensive guards.
  Direct repeated pthread_exit from an already running termination handler
  remains unsupported; this change adds no new POSIX cancellation points.

  Shared-v1 now provides `sigwaitinfo` and `sigtimedwait` through the versioned
  `thread_sigwaitinfo_v1` import. Both enter the existing deferred cancellation
  scope. The public functions return the accepted signal number, or `-1` with
  `errno`; timeout is `EAGAIN`, invalid timespec is `EINVAL`, and a caught
  unrelated signal runs its handler then returns `EINTR`, including handlers
  installed with `SA_RESTART`. Null timeout waits indefinitely and null output
  discards metadata. The shared `sys/siginfo.h` definition preserves the existing
  128-byte `waitid` layout while making it available from `signal.h`.

  Pending process and thread occurrences retain their first sender's code, PID,
  real UID and child status in bounded kernel-owned arrays. `kill` captures its
  caller, directed requests capture the calling process, and SIGCHLD captures
  the child's status. Internal notifications use kernel origin. Consumption,
  ignore and explicit clearing retire metadata with the bit. Fork clears both;
  exec preserves the caller/process queues, including candidate publication.
  The guest import prepares the complete optional output span before consuming
  an occurrence, writes explicit little-endian fields and zeroes reserved bytes.
  It stores copied selection and an absolute monotonic deadline in the wait
  record, with saturating duration arithmetic, and yields through the existing
  scheduler. Resumes retain no guest pointers and never restart the timeout.

  `test-java-signals` passes 271 canonical assertions (272 with the launcher),
  including the 1,028-byte C observer and exact import-signature boundaries.
  New observations cover timeout, invalid timespec, errno preservation, rejected
  output without consumption, zeroed reserved output, optional output,
  cancellation while blocked in both functions, directed wakeup for both, and
  caught unrelated-signal interruption for both. The lifecycle gate passes
  3,590 native ASan/UBSan checks; allocation-failure coverage remains 3,026.
  Earlier deadline and sender ownership milestones pass in Node Wasm and actual
  offline Chromium as recorded in `build/java-timed-signal-*.log` and
  `build/java-signal-metadata-*.log`. Public-function native evidence is in
  `build/java-sigwaitinfo-signals-acceptance.log` and the signal-probes report.
  With `SA_RESTART` handlers explicitly installed, the final fixture again
  passes all 271 canonical assertions. Native, standalone, worker and actual
  offline Chromium agree on all 1,028 bytes. The native ASan/UBSan runner
  matches all 257 words without diagnostics; Node and Chromium also pass all
  3,590 private lifecycle checks. The installed Java launcher passes `-version`
  against the refreshed provider. Evidence is in
  `build/java-sigwaitinfo-{signals,command,chromium}-restart.log`,
  `build/java-sigwaitinfo-sanitize.json`,
  `build/java-sigwaitinfo-jvm-version.log` and
  `build/engine/logs/embedding-offline-results.json` (`threadSignals`).
  See [thread signals](guest-thread-signals.md).

  System V message queues now have the C1 acceptance recorded above and in
  [the message queue contract](guest-message-queues.md). Remaining POSIX
  cancellation-point coverage now includes `aio_suspend` and
  `lio_listio(LIO_WAIT)` through the engine-owned AIO capability recorded in C1
  above. Both preserve the actual request after waiter cancellation. POSIX queue
  waits also have the C1 acceptance above. Queue/AIO completion notification
  restrictions and the complete cancellation inventory remain API-audit work.
  Whole-session cancellation and Java `Thread.interrupt` remain distinct
  from pthread cancellation.
- [x] Separate process-directed and thread-directed pending signals;
  implement mask inheritance, `pthread_sigmask`, `pthread_kill` and required
  synchronous signal waits. Dispositions/alarms remain process-owned. A
  process-directed signal goes to one eligible thread, and fatal process
  actions terminate all its threads with one process wait status.
  Shared-v1 `pthread_sigmask`, `pthread_kill` and `sigwait`, directed queues,
  mask inheritance and process-wide fatal actions now have compiled acceptance;
  see [thread signals](guest-thread-signals.md). Resumable handler waits
  and cancellation integration remain open. Temporary pselect handler masks
  and internal context inheritance are verified in the milestone above.
- [x] Implement `pthread_atfork` ordering, callback lifetime and known libc
  child-lock repair. Fork copies the process address space with only the
  calling thread; application locks retain their copied ownership rather than
  being silently unlocked. Exec commits one replacement image and removes
  sibling threads atomically; failure preserves the old process.
  Shared-v1 now provides `pthread_atfork` and a libc `fork` wrapper: it pins
  registered callbacks against `dlclose`, invokes prepare handlers in reverse
  registration order, and invokes the matching parent/child handlers in
  registration order, including parent handlers when fork fails. After
  prepare handlers, fork serializes callback registration across the process
  snapshot, with callback leases retained inside the registration critical
  section; the child repairs the inherited registry mutex and other known
  private libc mutexes, then runs the existing key, TLS-finalizer and
  rwlock-registry repair paths before child callbacks. The native and
  offline-browser once/fork gates check ordering in both the failed-fork and
  parent/child paths, including child recovery of `stdout`'s stream mutex
  while a vanished peer holds it, plus repair of a condition queue linked to a
  vanished peer's stack. The child fork probe now verifies that an application
  mutex owned by the caller remains locked in the child and parent; the caller
  can unlock its copied ownership after `trylock` reports `EBUSY` (147 browser
  checks). A separate atfork prepare handler locks `stdout` in the surviving
  forking thread; its child handler unlocks and reacquires the stream, proving
  child repair preserves recursive ownership of a libc-private mutex held by
  the caller. A child callback also
  registers a new atfork entry, exercising registry release before callbacks.
  The same child reads an inherited environment value, resolves the root
  account, selects the C locale and allocates/frees heap storage after private
  mutex repair. The same fixture forks while a peer is blocked in `sem_wait`;
  the child reads and destroys its copied semaphore while the parent still
  posts to and joins the original waiter. Native once acceptance and the actual
  offline-browser `make -C src/aux test-java-once-browser` gate pass.
  The rwlock fixture also forks while its caller owns a write lock: the child
  observes `EBUSY`, unlocks its copied ownership, reacquires/releases it, and
  destroys its copy; the parent independently observes and releases its
  original writer ownership. The 271-assertion native and offline-browser
  rwlock gates pass, including the controlled lost-grant negative control.
  The 263-assertion native / 244-check offline-browser cleanup suite also
  registers callbacks from a DSO, confirms `dlclose` is rejected while they
  are leased, and checks those callbacks execute in parent and child. The
  probes preserve application mutex/rwlock ownership in the child. See [the
  shared-v1 atfork contract](guest-atfork.md).
- [x] Prove consistent fork snapshots across every concurrent libc mutation
  and loader transaction. The finite [fork audit](java-fork-audit.md) now closes
  this requirement under the admitted-snapshot contract, with source-matched
  native/sanitizer and worker/offline-browser evidence in
  `build/aux/java/fork-current-acceptance/audit-report.json`. The transition
  inventory includes every compiled libc static/TLS owner and installed host
  import, applicable allocation refusal and child/parent ownership. Blocking
  operations in synchronous caught handlers remain explicitly rejected before
  snapshot; application-owned unsynchronized bytes retain their own contract.
  Earlier implementation evidence follows. The repair covers the enumerated private
  mutexes, condition wait queues, rwlock metadata, semaphore waiter counts,
  pthread-key/TLS callback borrows and registered atfork callbacks. The native
  and offline-browser once/fork gates pass (`make -C src/aux test-java-once`
  and `make -C src/aux test-java-once-browser`); the cleanup gate verifies DSO
  callback leases across fork. The environment gate now takes eight snapshots
  while a peer continuously rotates removal/reinsertion through 24 keys and
  replaces another value. Each child validates the copied vector and exercises
  its allocator; the parent observes peer progress between forks and validates
  its own state after join. The native gate passes 112 assertions, and
  `make -C src/aux test-java-environment-browser` has offline Chromium matching
  all 440 native observation bytes without external requests. These cases do
  not establish consistency when fork overlaps every other mutating libc
  operation or loader transaction. Exit-node allocation, callback retain,
  publication and completed-node retirement/free now serialize with fork using
  a separate recursive guest admission mutex. The fork wrapper releases this
  lock in the parent even on failure, and the child repairs and releases it
  after allocator and exit-registry repair, before application callbacks.
  Callback invocation never holds admission. A controlled provider pauses C
  and C++ registration before publication; the observer requires the fork
  thread to enter the real mutex queue before releasing the registrar. The
  child drains its callback, can occupy all 1,024 code-lease slots, drains them
  and successfully registers again; the parent independently drains once.
  Both modes pass 19 canonical WAST assertions. A staged negative control
  removes admission locking only from registration: C fails five assertions,
  including a missing child callback and one orphaned lease; C++ fails three,
  including its missing callback. Production providers remain uninstrumented.
  `test-java-exit-fork-schedules-browser` adds standalone, Node worker and
  actual offline Chromium parity for both 68-byte streams, with only page/Blob
  requests. Both streams also pass the native ASan/UBSan runner (leak detection
  disabled) without diagnostics. Existing native once/fork acceptance and its
  direct/worker/offline-browser gates pass after the change. Evidence is in
  `build/java-exit-fork-*.log`, `build/aux/java/exit-fork-schedules/report.json`
  and `build/engine/logs/embedding-exit-fork-schedule-browser-results.json`.
  The installed JVM's process-only gate also passes two 16-child launch/reap
  waves, 256 KiB pipe backpressure and graceful/forced termination with reaping
  (`build/java-exit-fork-process-native.log`). After refreshing the compact
  package with the new provider, actual offline Chromium also passes this
  ProcessBuilder stress (19 peak threads, 439 guest pages), cancellation while
  Java waits for a child and a subsequent Java command. Evidence is in
  `build/java-exit-fork-process-browser.log` and
  `build/engine/logs/embedding-java-{processes,process-cancel}-browser-results.json`.
  The follow-up moves admission into `callback-admission.c` and extends it to
  pthread-key creation and all termination registrations, including both code
  interests of paired once cleanup. The child holds the boundary until every
  callback registry has repaired vanished peer state. The seven forced modes
  now pass 140 canonical assertions: process/key callbacks survive, pending
  peer TLS/cleanup work is discarded without invocation, and every child
  recovers all 1,024 lease slots. Removing only registration locking in staged
  code fails 29 assertions and exposes orphaned interests. The mutex initially
  deadlocked a nested once initializer while a peer fork waited for it. The
  read-only `waste_kernel.once_owned_v1` query now distinguishes the caller's
  own existing once protection from a peer's. A stack token records whether
  admission acquired the mutex or used that protection; release consumes the
  same token. The production once/fork probe completes, while an always-mutex
  staged provider must time out under the same deadline. The C engine lifecycle
  gate passes 3,473 checks under ASan/UBSan, Node and actual offline Chromium;
  3,026 allocation-failure checks also pass. Raw-context and scalar-signature
  failures for the query have canonical WAST coverage.
  `test-java-callback-fork-schedules-browser` retains the old exit-fork target
  names and adds seven 72-byte native/standalone/worker/Chromium parity cases.
  The existing key (134 assertions), TLS (150), cleanup (263), once (148) and
  exit gates pass with the shared boundary. Their direct/worker and actual
  offline Chromium cases also pass, including resumed DSO teardown. The old
  TLS fixture incorrectly expected a yielding destructor to remain terminal;
  the same behavior reproduced with the prior provider. It now requires close
  success, markers 654/655 and status zero; trap cases remain terminal.
  The key browser harness now expects all 528 canonical observation bytes,
  including the four existing lookup-visibility results. The refreshed compact
  JVM again passes both automatic native-library unload cycles and Java reuse
  in native and offline Chromium execution. Evidence is in
  `build/java-callback-admission-*.log`, the callback schedule/sanitizer reports
  under `build/aux/java/exit-fork-schedules`, and the lifecycle, callback and
  class-loader browser JSON reports. Scoped C++ callback code/home lifetime
  has the later loader evidence below; other libc mutations and broader loader
  snapshots keep this item open.
  The cancellation-context omission found by that audit is now repaired.
  `native_process_capsule_clone` copies the selected caller's cancellation
  enabled state, pending request, logical cancellation-point scope and committed
  exit/cancellation origin, alongside its existing phase/result. Snapshotting
  happens after application prepare handlers. Kernel wait records remain empty;
  vanished peers do not contribute requests. Pending POSIX signals still clear
  independently. Parent and child own separate copies of the pending request.

  The retained native-libc reference
  `src/aux/libc/test/cancellation-fork-host.c` observes
  `[original enabled, child disabled, inherited request delivered, status 0]`
  on this glibc host, with a single-threaded parent. The compiled guest matrix
  covers a noninitial caller, disabled state, disabled pending cancellation,
  prepare-time changes, independent delivery and exclusion of a pending request
  belonging to the initial peer. Its cleanup scenario forks from a stack-backed
  cancellation cleanup and completes cleanup/TLS/key destruction in both
  processes with the original canceled result and disabled state. All transient
  callback leases return; three permanent atfork leases remain.

  The 624-byte companion adds 158 canonical assertions. The full scoped gate
  passes 453 assertions (454 with the launcher); the same guest artifact fails
  12 observations against the saved pre-fix engine. Native execution and
  ASan/UBSan match all 156 expected words. Standalone, Node worker and actual
  offline Chromium match the same bytes (`forkCancellation`), with only file
  and Blob requests. Private C gates pass 3,547 checks natively, under Node
  and in actual Chromium; allocation-failure coverage remains 3,026 checks.
  The private checks also inspect canceled origin/result, independent bits and
  empty child wait records. Existing v1, cleanup, keys, once and seven forced
  callback/fork gates pass; the staged unlocked provider still fails 31
  assertions and the always-mutex control still detects the once deadlock.
  Their standalone/worker/Chromium parity cases pass. Native Java completes
  32 child launches/reaps, pipe backpressure, graceful/forced termination and
  both automatic library-unload cycles; the refreshed command API also passes
  unload and reuse. Actual offline Chromium also completes both automatic
  class-loader unload cycles and a subsequent Java command. The direct
  process-lifecycle ownership gate passes 204 checks under native sanitizers
  and the browser C object set. Evidence is in `build/java-cancel-fork-*.log`,
  `build/aux/java/cancel-fork-audit/{native,sanitize,before}-matrix.json`, the
  scoped-profile report and the lifecycle/scoped browser reports.
  These are WASTE child-capability checks, not portable POSIX permission to
  call arbitrary libc functions between multithreaded fork and exec. Other
  concurrent mutations and broader loader snapshots keep this item open.

- [x] Test same-process fd close/dup/shared-offset behavior and child waits
  from different threads. Wait records pin the registered OFDs; a close or fd
  reuse wakes the wait, and the resumed old read/select returns `EBADF` rather
  than accepting readiness from the replacement. The ASan/UBSan
  `process-lifecycle` gate covers fd reuse for both read and select, duplicate
  descriptors sharing the file offset after the original closes, and per-thread
  wait ownership. Native Java `--process-only` passes concurrent child
  launch/wait, pipe backpressure, termination and reaping. The actual offline
  browser embedding passes the same Java ProcessBuilder stress and cancellation
  recovery.
- [x] Make library initialization and `dlopen` ownership thread-aware.
  The coordinated stage-4/5 closure is recorded in the current loader audit
  and late-TLS receipt. The dated checkpoints below retain the implementation
  history; their remaining obligations are reconciled by that audit.
  Function imports and captured `GOT.func` handles now retain their providers;
  constructor-time callback admission and terminal failure ownership are
  implemented above. Direct mutable global, imported memory, table and
  exception-tag imports retain their providers; the lifecycle fixture verifies
  shared values, memory writes, provider table calls, tag identity and release
  after importer close. `GOT.mem` relocations now add a provider dependency
  lease when the symbol owner is already loaded; the ASan/UBSan lifecycle gate
  verifies its address remains valid after the provider's user handle closes
  (3,425 lifecycle checks). `test-java-zero-lookup` passes 124 native
  assertions, and the offline browser lookup session passes 125; that session
  covers relocated DSO data but not the cross-DSO provider-close sequence.
  Resumable constructor/destructor transactions and cycle
  rejection are implemented. Native, Node-worker and offline Chromium probes
  now cover cancellation during yielding C constructor and destructor callbacks;
  the production Java `System.load` probe loads and calls a guest DSO through
  the installed Zero launcher and browser command worker. Other cancellation
  paths, broader search/interposition, and resumable/concurrent Java-worker
  loader ownership remain open.
  Default/named lookup and process-namespace handles have compiled coverage.
  Guest `dlopen` now validates `RTLD_NOW`/`RTLD_LAZY`, tracks local/global
  scope, allows a global reopen to promote an existing handle, and filters
  `RTLD_DEFAULT` lookup to process-visible DSOs; the key fixture checks global
  visibility and local-handle lookup. Direct PIC imports recursively load
  providers from the active library path. Importers retain stable dependency
  handles until final unload, then release providers after their own destructor
  and publication removal. Failed loads roll back acquired dependencies, and
  cycles fail with `ELOOP` before publication; pre-publication failures release
  acquired dependency references. Post-publication initializer failures retain
  the terminal failed-image owner. The ASan/UBSan lifecycle gate
  verifies a dependent/provider pair, recursive release, and cycle rollback.
  Broader relocation search scopes and symbol interposition remain open. Mutable
  global, shared-memory and table provider retention are covered by the
  lifecycle fixture. See [dynamic lookup](guest-dynamic-lookup.md).
  Direct guest `dlopen` and nested dependency initialization now resume after
  an explicit constructor yield. Per-path transactions retain completed
  dependency handles across deterministic import re-discovery, and published
  owners retain their provider chain. Same-path callers now park on the active
  transaction and wake when initialization completes. Initialize each library
  once without holding a non-resumable loader lock across a guest wait. Thread
  removal retires matching load records and makes initialization terminal,
  retaining providers through process teardown. The native and browser C
  lifecycle fixtures also verify a yielding direct destructor and a yielding
  provider destructor during reverse dependency unwind. The importer remains
  unpublished but retained with a dependency cursor while its provider resumes.
  A same-path peer waits through that unwind, wakes after the close, and loads a
  fresh graph with a shared handle space.
  Removing the destructor owner makes teardown terminal and does not rerun its
  partial destructor. The compiled native, Node-worker and offline Chromium
  probes now cancel a thread during a yielding destructor. Production Java
  `System.load` of an external guest DSO now starts two Java threads at one
  barrier to load the same path concurrently, joins both callers, and invokes
  the DSO's JNI method once. This passes through the native launcher, Node
  command worker and offline Chromium worker. It covers same-path Java load
  registration. The added `JavaExternalJniProbe yield` now blocks the native
  constructor on an explicit guest atomic wait after publishing readiness. Java
  observes a competing same-path caller parked (`WAITING` with a non-null
  blocker) behind the JDK per-library `ReentrantLock`, then releases the
  constructor through a guest file. Both callers join, the constructor runs
  once and JNI returns 73. Installed native, direct command API and offline
  Chromium gates pass; the browser sees no external requests or host errors.
  Evidence is in `build/java-loader-yield-native.log` and
  `build/engine/logs/embedding-java-loader-yield-{command,browser}-results.json`.
  The peer waits at the Java registration layer; this case does not create two
  simultaneous Java activations in the engine loader. The added
  `dependency-yield` mode loads a parent importing a distinct provider through
  the normal shared-v1 search directory. Its provider constructor waits on the
  same Java release gate; the parent constructor checks provider readiness
  before recording its own execution. Java requires one provider constructor,
  one parent constructor and JNI value 73. Installed native, direct command API
  and actual offline Chromium pass, including the parked registration peer and
  offline/error checks. Evidence is in `build/java-loader-dependency-native.log`
  and the command/browser reports under
  `build/engine/logs/embedding-java-loader-dependency-yield-{command,browser}-results.json`. This verifies the real JVM path through a suspended
  dependency and its resumed parent transaction. Full recovery
  after partial destructor execution and resumable/concurrent load/unload
  transaction coverage through Java remain open.
  The compiled Zero lookup probe now releases two guest callers at one barrier
  before loading the same DSO, checks shared handle and function identity,
  independently closes both references, verifies stale-handle rejection and
  reloads the DSO. Native WAST, standalone/Node-worker parity and the targeted
  offline Chromium embedding pass (124 native / 125 browser assertions; 368
  shared-profile bytes) at that milestone. The dependency-scope follow-up now
  searches retained dynamic library slots breadth-first, visiting each once in
  recorded import order. It includes local dependencies without consulting
  unrelated global modules and reuses the existing typed function/data resolver.
  A bounded stack worklist avoids allocating traversal state. Invalid counts,
  invalid/retired/failed edges and synthetic cycles have private guards;
  ordinary cyclic loads still fail with ELOOP.

  The compiled six-module scope graph for each libc profile checks root and
  equal-depth precedence, breadth-first selection against a deeper duplicate,
  transitive function/data lookup and pointer identity. It excludes an unrelated
  global module, preserves fork pointer identity and private data, retains a
  shared leaf through diamond teardown, rejects stale handles and reloads fresh
  data after every reference closes. Each profile adds 72 observations: the
  focused lookup gate passes 268 canonical assertions (269 with the launcher),
  with 656 shared and 400 legacy bytes. Native ASan/UBSan matches every word;
  the same artifacts fail 45 observations per profile against the saved old
  engine. Standalone, Node worker and actual offline Chromium match the full
  streams. Their setup now stages the existing direct-dependency fixtures as
  well as the complete scope graph. The private C lifecycle gate passes 3,556
  checks natively, under Node and in actual Chromium, with 3,026 allocation
  failure checks also passing. Existing scoped-finalization (453 assertions)
  and cleanup (263 assertions) regressions pass with the new lookup scope.

  `JavaExternalJniProbe dependency-scope` adds a real JVM path: System.load
  opens a parent with no JNI exports, and Java resolves its native value and
  constructor-count methods solely from the imported provider. The fixture
  audit rejects accidental parent JNI exports and checks provider signatures.
  Native execution, the compact command API and actual offline Chromium return
  JNI 73 and one provider constructor; the saved old engine instead raises
  UnsatisfiedLinkError. Chromium records only its file and Blob requests.
  Direct/dependency constructor suspension and blocked-call JNI-root/GC
  regressions also pass in native, command-API and offline Chromium execution.
  Evidence is in
  `build/java-dependency-lookup-*.log`,
  `build/aux/java/dependency-lookup`, the lookup report and browser JSON.
  General relocation interposition and broader loader transactions remain open.
  The global-reopen follow-up now validates the complete retained group before
  changing flags or acquiring the new user reference. It promotes every member
  without adding dependency references, preserves visibility through local
  reopen and reference close, and keeps child-only promotion private. New
  runtime loads hold global intent across yields while their dependencies stay
  local; the parent commits visibility after initialization. A failed unpublished
  parent leaves an already-local provider local. Prepared executable namespaces
  still publish their complete startup group after relocation and before
  constructors. Owned dependency edges are recorded before guest hooks so an
  explicit constructor self-reopen can promote its full group without repeating
  initialization. Explicit completed reopens retain their effects.

  The new shared/legacy `promotion` modes each add 82 canonical assertions and
  320 bytes. They check child-only promotion, pointer identity, sticky visibility,
  diamond lifetimes, fresh local reload, constructor self-reopen, failed global
  load isolation and a fresh global parent with an already-local subtree.
  The focused lookup gate now passes 432 canonical assertions (433 with the
  launcher), including the original 656/400-byte streams. Direct native and
  ASan/UBSan runners match all 80 promotion words per profile. The saved engine
  before promotion fails 21 observations per profile.

  Direct invocation found a second defect that Bash's replaced namespace did
  not reproduce: after a forked child unloads its group, discovery still found
  the retained parent's canonical registration and skipped loading a fresh
  provider. GDB recorded unresolved lookup-scope-left.scope_left_anchor in the
  child. Registered/selected-module discovery now checks the process binding,
  including its null retired slot, without removing or freeing the parent's
  registration. The saved promotion-capable engine fails three observations;
  the corrected engine matches all words. Private guards retain both orphan
  and registered canonical owners and exclude their retired child bindings.
  The current native, Node and actual offline Chromium lifecycle gates pass
  3,566 checks at that milestone, allocation-failure coverage remains 3,026, process ownership
  passes 204 checks, and the executor smoke suite passes. The canonical lookup,
  scoped-finalization, cleanup and pthread-key regressions also pass. Standalone,
  worker and actual offline Chromium match both promotion streams, with only
  file and Blob requests. Evidence is in `build/java-global-promotion-*.log`,
  `build/aux/java/global-promotion/{native,sanitize,before,before-registration}-*.json`,
  the lookup report and the embedding-exit-scope browser JSON. General
  caller-specific lookup/interposition, interrupted recovery and broader loader
  transactions keep this item open.
  With the final visibility and registry fix, real Java direct/dependency
  constructor waits, dependency-only JNI lookup and blocked-call JNI-root/GC
  checks pass in native, compact command-API and actual offline Chromium runs.
  Two automatic class-loader unload cycles and subsequent Java reuse also pass
  in all three consumers. The serial native unload rerun is the stable
  acceptance log; an earlier parallel run emitted a nonfatal perf-data lock
  warning. Both logs remain under `build/java-global-promotion-jvm-unload*.log`.
  The lookup graph does not cover overlapping initialization or a constructor
  blocked on a peer. The native lifecycle
  fixtures below cover same-caller resumption through a yielding direct
  constructor and a yielding dependency constructor, plus a competing thread
  waiting for that dependency transaction. `dlopen_v1` and `dlclose_v1` use
  `EXEC_HOST_CONTROL_STATEFUL_CALL`, keyed by caller, thread, depth and token.
  Load transactions retain dependency handles, the direct-import scan cursor,
  original `RTLD_NOW`/`RTLD_LAZY` flags and global visibility across constructor
  yields. The lifecycle fixture checks retained `RTLD_LAZY` and `RTLD_GLOBAL`,
  rejects mismatched flags without losing the suspended owner, then resumes
  the original activation; Wasm imports still resolve eagerly for either
  binding mode. Unload stages retain the
  dependency unwind cursor across destructor yields. Dependency cycles are
  rejected before publication. Imported
  mutable globals, memories, tables and exception tags have provider-lifetime
  coverage. `GOT.mem` relocation provider retention is covered by the native
  sanitizer lifecycle fixture. Direct thread metadata removal makes an active
  constructor or destructor terminal, retaining published images through
  process teardown; it is not guest pthread cancellation, which completes
  through `native_store_finish_thread`. The engine's cancellation-exit path now
  retires transactions owned by that thread, marks partially initialized or
  unloading images failed, wakes same-path waiters, and leaves the process-wide
  loader error clear. The ASan/UBSan lifecycle suite passes 3,442 checks,
  including a WAST guest-import scenario that requests cancellation during a
  yielding dependency constructor, delivers it through
  `thread_testcancel_v1`/`thread_exit_v1`, wakes a same-path waiter, and confirms
  subsequent guest work can execute. The compiled `test-java-cleanup` suite and
  its actual offline-browser cleanup/cancel/reuse gate also pass. The compiled
  C `pthread_cancel` wrapper now has native and offline-browser constructor
  and destructor coverage: the DSO constructor publishes a readiness marker
  and suspends in `pause()` while `dlopen` is active; the main thread observes
  the marker and cancels the loader owner from another thread. The owner joins
  as `PTHREAD_CANCELED`, and a subsequent load sees the locally failed image. The
  same compiled native, Node worker and offline-browser gates cancel a separate
  `dlclose` owner while a DSO destructor is suspended in `pause()`; they verify
  canceled join and failed-image behavior after partial destructor execution.
  The compiled probe also loads an unrelated cleanup DSO and resolves its
  `java_atfork_child` symbol in the same process, confirming that the failed
  image does not prevent further loader use. It does not prove that dependency
  leases retained by the interrupted unload are reclaimed.
  Production Java `System.load` of a guest DSO, including two Java threads
  racing to load the same path, passes through the installed launcher, Node
  command worker and offline Chromium worker. The direct constructor can now
  suspend while Java controls its release and a registration peer waits, as
  recorded above. A separate imported-provider constructor now also suspends
  and resumes before its parent initializes. The new `JavaLoaderUnloadProbe`
  uses JNI controller methods to call guest `dlopen`/`dlclose` directly. Its
  compiler-registered target destructor suspends on a Java release file while
  a peer starts reopening the same path. After release, close succeeds, the
  peer receives a distinct fresh handle, old-handle lookup fails and the fresh
  constructor state returns 73. Closing both instances yields exactly two
  destructor events. The target links `src/aux/libc/waste-dso-crt.c`, whose
  `__wasm_call_dtors` drains `__cxa_finalize(&__dso_handle)` before code/table
  removal. Without that CRT, the raw compiler destructor registration survived
  a successful close and trapped at exit on its cleared slot. Native
  `test-java-loader-unload`, direct command and offline Chromium gates pass;
  the command/browser probes run Java again successfully in the same runtime,
  with no external requests or host/worker errors in Chromium. Reports live at
  `build/java-loader-unload-native.log` and under
  `build/engine/logs/embedding-java-loader-unload-{command,browser}-results.json`.
  Automatic JDK class-loader unloading now has its own
  `JavaClassLoaderUnloadProbe`: it defines the native-owning class in a
  disposable loader, drops strong references and forces collection. Weak
  references to both class and loader clear; the JDK invokes `JNI_OnUnload`
  before its C++ destructor publishes readiness and waits for Java release.
  A fresh loader reloads the same library with native value 73, and a second
  collection repeats both callbacks and the explicit destructor wait. Exactly
  two `JNI_OnUnload` and two destructor events are observed. The installed
  native, direct command and actual offline Chromium cases pass, with ten peak
  threads and successful Java reuse afterward (nine peak threads). Chromium
  sees only its page and Blob worker requests and no host errors. Run
  `test-java-classloader-unload` or `test-java-classloader-unload-browser`;
  evidence is in `build/java-classloader-unload-native.log` and
  `build/engine/logs/embedding-java-classloader-unload-{command,browser}-results.json`.
  Broader dependency unwind, interrupted teardown recovery and adoption of the
  DSO CRT by other build profiles remain open. The OpenJDK target compiler now
  chooses the DSO CRT automatically for
  `-shared` and linker-forwarded `--shared` links, exports its teardown hook,
  and omits the application/main CRT. Immutable toolchain profiles include the
  DSO object and reviewed shared-link flags. Empty synthetic LLVM TLS metadata
  is omitted after inspecting the linked `__tls_size`; nonempty templates keep
  their metadata and existing engine admission rules. `test-java-dso-profile`
  passes real C and C++ global-object destructor teardown/reopen through the
  installed JVM, preserves a four-byte TLS template and passes an executable
  startup check. The C++ artifact also passes direct command and offline
  Chromium unload/recovery gates with no external requests or browser errors.
  Native evidence is in `build/aux/java/dso-profile/report.json`; command/browser
  logs are `build/java-dso-profile-{command,browser}.log`. The normal
  `java-zero-configure` completed with the refreshed immutable profile. Other
  DSO producers and broader callback lifetime enforcement remain open. The
  loader now rejects standard `env`/`libc` `__cxa_atexit` and private
  `__waste_dso_atexit` imports without a function `__wasm_call_dtors` before guest module region/table allocation.
  All three lifecycle hooks, including teardown, must be function exports with
  type `() -> ()`; invalid types/kinds fail before constructors/publication,
  clear references into a rejected image and leave the process usable. The
  native ASan/UBSan and Node/browser C lifecycle gates pass 3,459 checks, and
  the same artifact passes actual offline Chromium through
  `make -C src/html-rt thread-lifecycle-browser`. The exit-registry worker now
  links the DSO CRT and `test-java-exit` passes. The Java class-loader gate
  rejects a real unadapted C++ DSO, replaces the same guest path with the
  adapted image, then completes both automatic unload cycles and Java reuse
  in native, direct command and offline Chromium runs. Evidence is in
  `build/java-finalizer-admission-*.log` and
  `build/engine/logs/embedding-thread-lifecycle-browser-results.json` plus the
  class-loader command/browser reports. The DSO CRT now binds ordinary
  `atexit` locally and registers the original typed callback with the module's
  `__dso_handle` through libc's private scoped registrar.
  Explicit close and automatic class-loader cleanup require exactly one plain
  callback after each waiting destructor, including the second load. Real C
  and C++ compiler-profile links have no remaining shared `atexit` import;
  a data-free fixture still receives eight bytes of module storage for a
  private DSO identity. The four-byte TLS and application-startup checks pass.
  Installed native, command worker and offline Chromium pass the two automatic
  unload cycles, raw-object rejection and Java reuse; evidence is in
  `build/java-dso-atexit-*.log`, the DSO-profile report and the class-loader
  command/browser reports. Other DSO producers still need CRT adoption.

  The scoped-registration follow-up retains both the actual code owner and
  declared data home for `__cxa_atexit` and CRT-local plain `atexit`. The plain
  path passes the original typed function directly rather than concealing it
  as a wrapper argument. Exit leases begin unpublished, commit with pending
  registry insertion, and become running with callback claiming; both metadata
  transitions share the registry's short mutation scope. All leases remain
  held through callback return. Only published pending work whose home equals
  LLVM's module-data base and exports valid teardown may be drained by final
  close. Provisional/running work, non-base opaque tags and homes without a
  hook remain strict EBUSY interests. A separate callback provider stays live
  while its owning home drains. Stage-zero teardown accepts reentrant work
  from its unloader or the already serialized libc finalizer, including when
  another thread's close waits on that dispatcher. Other registrars and all
  registration after stage zero are refused.

  A successful hook must leave no code/home interest in its closing image.
  An incomplete drain traps, retains the failed image/table/dependencies and
  blocks later loads/forks; it cannot rerun teardown after merely dropping the
  remaining lease. The loader reacquires its library record after guest hooks
  and dependency teardown, which can grow the library vector. The private
  native ASan/UBSan, Node and actual offline Chromium C lifecycle gates pass
  3,506 checks, plus 3,026
  allocation-failure checks. `test-java-dso-profile` passes 125 canonical
  assertions: 53 for manual/automatic home drain and foreign plain/C++ callback
  ownership, 30 for overlapping process/home finalization, and seven raw/import
  type boundaries, plus 35 assertions isolating plain-only and C++-only
  registration so neither can conceal a missing lease in the other path.
  The 204-byte, 112-byte and 132-byte streams match in native,
  standalone, Node worker and actual offline Chromium execution and pass
  ASan/UBSan. Chromium records only its file page and Blob worker requests.
  The forced fork
  gate still passes 140 assertions; with C++ retains included its staged
  unserialized provider now fails 31 assertions as required. The always-mutex
  negative still times out while production's nested once/fork probe finishes.
  The actual JVM passes both automatic loader cycles and Java reuse against
  the refreshed CRT/provider. See `build/java-exit-scope-*.log`,
  `build/aux/java/dso-profile/report.json` and its `exit-scope/sanitize-report.json`.
  The browser gate is `test-java-dso-profile-browser`; its three new parity
  cases record `build/engine/logs/embedding-exit-scope-browser-results.json`.
  Arbitrary callback argument storage, cancellation during dispatch, deferred
  retry after EBUSY and full failed-teardown recovery remain open.
  The full `make -C src/html-rt guest-sdk-check` also ran; it currently fails
  on unprovided OpenSSL declarations/variables, `in6addr_any`, and unreviewed
  unavailable annotations for condition-clock/cancellation/atfork declarations.
  This broader SDK acceptance is not established by the passing Java/loader
  gates; diagnostics are in `build/java-exit-scope-sdk-check.log`.
  The SDK follow-up now inspects the installed libcrypto provider, reviews
  `in6addr_any` as existing relocatable libc data, and accounts for the six
  legacy-only pthread annotations. Both legacy and shared-v1 audits recognize
  their selected libc and distinguish supported threaded declarations from
  compile-time unavailable legacy APIs. The provider application entry point
  `OSSL_provider_init` has an explicit caller-defined hook signature rather
  than an invented runtime implementation. Candidate checks no longer borrow
  missing libraries from the source tree; header staging explicitly selects
  its providers. Optional library imports are checked by namespace and exact
  signature, and self-exports cannot satisfy unresolved env imports. Ten
  compiled-fixture checks pass for provider/profile selection, malformed
  declaration/hook signatures, missing libraries, incompatible dependencies,
  candidate isolation and replacing stale success reports after input failure. Capability notes now reflect the implemented
  shared-v1 cancellation/atfork/clockwait and loader support while retaining
  their documented limits. Full audit errors fall from 6,277 to 598; these
  remaining SSL/EBCDIC declarations lack an installed public provider and are
  still rejected, with a bounded terminal summary and complete JSON diagnostics.
  The full SDK gate remains failing. Evidence is in
  `build/java-sdk-package-*.log`, `build/engine/guest-sdk/package-provider-tests.json`
  and `java-package{,-shared}-providers.json` in that directory.

  Any dependency leases
  from an unpublished parent stay pinned until process teardown,
  avoiding destructor execution while the canceled activation is being
  retired. Full resource recovery after partial destructor execution and
  broader cancellation acceptance remain open. Active library initialization
  rejects fork. No host lock spans guest execution or a wait.
- [x] Keep unsupported real-time scheduling, priority protocols, asynchronous
  cancellation and process-shared/robust synchronization unavailable until
  implemented with their own contract. The selected Zero path does not require
  them; process-shared attributes return `ENOTSUP`, legacy pthread declarations
  stay unavailable, and no successful compatibility stubs are provided.

On 2026-11-11, the compiled lifecycle, condition, semaphore, once and rwlock
gates were rerun with the native guest runner. `test-java-pthread` passed both
provider profiles and the public create/join/DSO/TLS probe; the other four
targets passed their production fixtures and controlled schedule/negative-
control artifacts.

Acceptance: reusable C pthread fixtures pass under deterministic contention,
timeouts, signals, cancellation, fork/exec and teardown in both runtimes.
Selected tests are traced to The Open Group through the pinned assertion XML.
The [upstream gate](../src/aux/java/upstream-tests.md) stages six Open POSIX and
two jtreg standalone-main tests under `build/`, retaining revisions, licenses,
original expectations and separate prototype/harness adaptations. All eight
pass host, native, sanitizer, worker and offline Chromium execution. These gates establish the documented subset, not full POSIX certification.

### 5. Provide a WASTE JNI/FFI call backend

- [x] Implement a guest-call bridge for Zero's dynamic native signatures.
  The preferred design is a generic, versioned, bounded function-table call
  operation in the engine, with a libffi-compatible guest adapter for the
  subset Zero needs. Finalize this against the stage-0 signature probe.
- [x] Resolve only process-owned guest table entries. Check the actual Wasm
  function type against copied argument/result descriptors; support exact
  i32/i64/f32/f64 representations and wasm32 pointer/Java-long distinctions.
  No raw host function addresses or unchecked function-pointer casts cross
  the boundary.
  Accept valid four-byte-aligned i64/f64 argument/result storage from Zero's
  wasm32 interpreter slots without rounding addresses down.
- [x] Treat native calls, callbacks into Java, and callbacks back into guest
  C as ordinary resumable engine calls. A native method may block while
  another Java thread runs. Preserve caller arguments/results exactly across
  repeat yields, errors, signals and nested calls.
  The Java-independent compiled probe verifies the reusable call mechanism;
  actual Java-frame anchors and safepoints remain stage 6 requirements.
- [x] Audit Zero's closure/trampoline needs. The pinned Zero interpreter uses
  scalar `ffi_prep_cif`/`ffi_call` and no libffi closure API. The WASTE adapter
  declares `FFI_CLOSURES=0`; callbacks use checked guest-table bindings with
  retained code ownership, and unsupported scalar/aggregate ABI categories
  fail explicitly. See [scalar-call ABI](guest-scalar-calls.md).
- [x] Pin loaded module ownership while supported scalar calls and registered
  callbacks can refer to it. Private callback leases, fork-aware table
  invalidation and copied call descriptors retain code interests; scalar and
  callback-pin gates cover stale slots, wrong types, invalid buffers, unload
  refusal and teardown.
- [x] Complete concurrent loader registration, dependency ownership and
  resumable initialization/unload transactions. The tested call and callback
  ownership contracts do not establish full ELF loader publication semantics.
  Competing guest callers have stable-handle/refcount/reload coverage; the
  private C lifecycle gate also covers constructor and dependency yields,
  same-path load/unload waiters, reverse dependency destructor resumption and
  reload after close. Cancellation beyond the yielding C constructor/destructor
  cases, cross-module exception propagation, broader failure recovery and
  broader production Java-worker resumable/concurrent loader coverage remain
  open. Direct constructor suspension with a Java registration peer is now
  covered by the external-JNI gate above, along with a yielding imported-provider
  constructor and its resumed parent. The JNI-controller unload gate above
  also covers a compiler-registered yielding destructor, reopen and fresh state.
  The automatic class-loader gate above also covers GC-triggered JNI_OnUnload,
  repeated yielding C++ teardown and reload through distinct collectable
  loaders. Cancellation during nested or cyclic teardown preserves the
  committed cursor. A later guest `dlopen` of the same root can finish pending
  dependency hooks and reload the graph. Reentrant constructors resolve loader
  wait cycles at the nested request that closes the cycle. The phase audit and
  remaining compiled DSO and Java/JNI obligations are tracked above.

Acceptance: a Java-independent compiled probe calls real guest functions with
mixed-width arguments/results through the bridge, survives blocking and
nested callbacks, and fails invalid requests without corrupting the process.
The same backend works natively and in the offline browser.

### 6. Port Zero's OS, memory and safepoint layer

- [x] Add a versioned large-file ABI and real positional I/O, stream positions,
  record-lock ranges and backing allocation without changing installed narrow
  symbol types. Verify both memory profiles, buffers, overflow, errno and
  concurrent access; publish the engine-checked pathname bound.
- [x] Add an explicit WASTE target/build profile and package-owned OS/CPU
  adaptations. Reuse OpenJDK POSIX code where its assumptions hold; do not
  masquerade as Linux to obtain `/proc`, syscalls, ELF or native stack APIs.
  The configure target, compiler/bootstrap gate, atomic and frame glue are
  implemented above. The ordinary signal, checked-read/error adapter and
  complete HotSpot archive build; the real `JNI_CreateJavaVM`/`DestroyJavaVM`
  executable also links with no unresolved symbols (`build/aux/java/zero/link-probe/report.json`).
  The configure command targets `wasm32-unknown-waste` with the Zero
  interpreter profile; target OS and OS/CPU glue are repository-owned under
  `zero/overlay`, including dedicated `hotspot/os/waste` and
  `hotspot/os_cpu/waste_zero` implementations. The matching installed Zero
  launcher executes Java. Full OS API semantics, stack/JNI integration and
  broad safepoint/GC acceptance remain open in the following items.
- [x] Build in interpreter-only mode, initially with Serial GC. Disable JIT,
  architecture-specific assembly and optional tooling such as attach/JVMTI,
  CDS and management services only through a documented feature selection.
  Retain VM/service/reference-handler/GC-support threads that remain needed.
  `src/aux/java/zero/build.py` selects the `zero` variant and explicitly
  enables `serialgc` and `static-build` while disabling compiler1/compiler2,
  G1/parallel/Shenandoah/Z/epsilon GC, JFR, JVMCI, JVMTI, CDS, services,
  management and VM structs. The installed launcher reports `OpenJDK Zero VM`
  in interpreted mode and `-XX:+PrintCommandLineFlags` reports
  `-XX:+UseSerialGC`. The constrained-heap GC probes retain roots on parked,
  runnable and sleeping Java threads, collect an unrelated weak reference, and
  verify its delivery to a `ReferenceQueue`. Native runtime, compact command API and
  offline Chromium `file://`/Blob-worker gates pass, including the 16-thread
  GC/safepoint browser scenario (`make -C src/aux test-java-command-gc` and
  `make -C src/aux test-java-command-gc-browser`). The wasm32 WASTE target
  does not include host-architecture Zero assembly. This closes the initial
  interpreter-only/Serial-GC profile gate. Block-spanning JNI handle tables,
  concurrent native callbacks and native-state collection are verified in the
  safepoint/root audit below.
- [x] Supply real stack bounds, thread identity, clocks, entropy, file/zip
  access, CPU-count reporting and resource-limit information. Distinguish
  one available execution worker from many live guest threads. Return
  unsupported errors for unimplemented capabilities instead of inventing
  success or host information. Zero obtains the attached and secondary guest
  thread IDs, stack bounds and current stack pointer from the engine's thread
  record; `test-java-zero-threads` passes 110 native assertions across the
  shared-v1 and legacy profiles (111 in the browser scenario). The target
  reports the engine's online processor
  count (one execution worker) independently of live guest thread count;
  `test-java-zero-cpu` passes all 16 assertions. The WASTE OS overlay also
  uses guest clocks, entropy, VFS files and JAR readers, and reports the
  enforced memory budget. `RLIMIT_NOFILE`, `RLIMIT_NPROC`, `RLIMIT_STACK`,
  `RLIMIT_FSIZE`, `RLIMIT_DATA`, `RLIMIT_AS`, `RLIMIT_RSS`, and `RLIMIT_CORE`
  (`(0, 0)`, raising returns `EPERM`) have real query and enforcement
  semantics; `RLIMIT_CPU` and `getrusage` honestly return `ENOSYS` without
  inventing host CPU usage. `RLIMIT_STACK` starts
  unlimited and rejects a requested future thread stack above a lowered soft
  limit before allocation, preserving the output thread ID. The
  `test-java-zero-system`
  identity/provider gate passes 80 native assertions across the shared-v1 and
  legacy profiles (81 in the browser scenario).
  `RLIMIT_FSIZE` writes only the allowed prefix, queues `SIGXFSZ`, and rejects
  later growth with `EFBIG`. `test-java-resource-limits` passes 162 compiled
  and 64 legacy `resource-limits.wast` assertions with 640 observation bytes
  and worker/Chromium parity (`163`/`67` browser checks), `posix-kernel` passes
  812 ASan/UBSan checks, and `embedding-resource-check` passes 106 checks. HotSpot's `MaxFDLimit` initialization
  now returns `JNI_ERR` if querying, raising or verifying the descriptor soft
  limit fails, and reports the syscall `errno` for query/set/verification
  failures. The verification now compares both returned limits with the
  originally requested maximum, rejecting a falsely lowered equal soft/hard
  pair. `make -C src/aux test-java-zero-os-init2` links the actual
  `bootstrap2_waste.o` with syscall wrappers and passes 72 canonical assertions.
  Injection covers query (`EPERM`), set (`EACCES`), verification (`EIO`), an
  unchanged soft limit, and a falsely lowered equal pair. It records startup
  ordering, call counts, warning category and diagnostic errno, then checks
  disabled `MaxFDLimit` and successful real-syscall startup after the failures.
  Offline Chromium matches all 264 native observation bytes and checks the
  normal exit cleanup marker without external requests. A generated negative
  control restores the old comparison and fails two assertions for the falsely
  lowered pair (startup status and missing warning).
  `make -C src/aux install-java` rebuilt and published the matching launcher/image with the
  fix, exporting 867 static JDK entry points; the built
  `libjvm.a` contains all four new descriptor-limit diagnostics. Runtime
  startup with the default-on `MaxFDLimit` path passes the existing native
  `--shutdown-only` acceptance using both the isolated package at
  `build/aux/java/runtime-vfs-validation` and the published package in
  `src/vfs`. After this comparison fix, the installed launcher again passes
  System.exit hook/status, Runtime.halt status and uncaught-exception acceptance
  (`build/java-fdlimit-shutdown.log`; artifacts under
  `build/aux/java/fdlimit-shutdown-tests`). Resource classes that still return
  `ENOSYS` and broader host
  capability semantics keep this checklist item open.
- [x] Implement reserve/commit/uncommit/protect/release and alignment against
  the engine VM model. Adapt fixed-address and contiguous reservation
  assumptions explicitly. Preserve zero-fill, file lifetime and mapping
  transactionality; do not weaken global mmap semantics for HotSpot.
  The anonymous memory bridge/backend and compiled native/browser gate now
  exist above. The installed Zero heap uses its reserve/commit backend during
  the constrained-heap GC and multithreaded root probes recorded below.
  The inode now owns stable generic backing views for shared file pages.
  Ordinary/positional reads, descriptor writes, append, private-map inputs and
  loader snapshots are coherent with live shared bytes before `msync`.
  Shrink/open-truncate clear discarded backing, and growth zeroes newly exposed
  bytes. Independent callers retain the same inode page, and detached shared-memory
  snapshots copy current bytes into independent storage. Native ASan/UBSan and
  the browser C ownership gate verify reference identity, original-store teardown,
  snapshot independence, allocation refusal and final resource-charge return.
  Three backing allocation-failure points pass retry and teardown checks. The expanded
  compiled Zero memory probe passes 236 canonical native assertions and compares
  832 shared plus 96 legacy bytes in standalone, Node worker and actual offline
  Chromium execution. Its new observations cover two live mappings, descriptor
  coherence, a private copy, fork visibility, truncation/regrowth and use after
  unlink/close. A read-only alias now synchronizes/unmaps backing dirtied by a
  writable alias, while `mprotect` continues refusing write access on the
  read-only shared mapping. Its two new assertions reproduced the old refusal
  before the fix. See [the VM profile](guest-virtual-memory.md),
  `build/aux/java/file-view-audit-report.json` and the
  `build/java-file-views-*.log` verification logs.
  File-map admission now permits empty files and ranges extending beyond EOF.
  File records cover whole rounded mapping pages. Shared/private accesses retain
  the valid prefix and the final partial page, with structured `SIGBUS` only
  when an access touches a whole page beyond current EOF. Private cross-page
  checks preserve read output and the writable prefix on failure, including
  exact signal/address/length/access metadata. Shared writeback clamps to the
  existing file bytes and skips absent pages; it cannot extend the inode from
  tail writes and can unmap/synchronize a file truncated to zero. The compiled
  observer verifies ten fork-child SIGBUS terminations with parent reaping/reuse,
  offset aliases, shrink/regrowth, zero tails and empty-file admission. Native
  ASan/UBSan, standalone/Node and actual offline Chromium pass; the private
  thread gate now has 3,602 passing checks, and the canonical mmap worker fixture
  has 24. Reports are `build/aux/java/file-eof-audit-report.json` and
  `build/java-file-eof-*.log`.
  `waste_vm_map_file_at` now maps read/write shared file backing at the requested
  address through the engine's common transactional path, as detailed below.
  Per-store file/page caches have been removed. The inode owns its view,
  and backing acquisition returns an owned temporary reference. A generic idle
  callback flushes valid bytes and retires the view/page when the final external
  interest disappears. The inode release hook clears its borrowed context before
  inode destruction, allowing bare C page interests to survive safely. Public
  unmap now returns page and deleted-file payload charges before store teardown;
  a fork peer retains them until reaping, while linked-file bytes remain readable
  after resident backing retires. Fresh shared aliases reset non-file tails only
  after successful ownership registration; private aliases and failed admissions
  preserve the shared tail. Existing dirty file bytes survive alias admission.
  Five allocation-failure points verify unchanged bytes, dirty state, inode
  interests and topology, followed by retry. The private thread gate passes
  3,629 checks, the ownership gate 226 and allocation injection 3,086. Native
  ASan/UBSan, standalone/Node and offline Chromium pass. Evidence is in
  `build/aux/java/file-cache-audit-report.json` and `build/java-file-cache-*.log`.
  The common mapping path now stages private/shared file and shared anonymous
  backing, region/file fragments, mapping permissions and enlarged virtual
  page/protection tables before publication. This also removes allocating
  cleanup after a failed ordinary file-map admission. An owned incoming inode
  and prepared page entries transfer only on success. A non-yielding writeback
  hook runs after fallible preparation and before old bytes retire; failed
  allocation preserves old mapped bytes and dirty flags. New shared-page
  preparation no longer flushes unrelated views of the same inode; coherent
  private-copy input reads can publish their current file bytes. Fixed mapping
  rejects engine-owned ranges before acquiring backing. The compiled probe
  checks offsets/outside fragments, fork isolation, readonly shared and writable
  private file rules, PROT_NONE, same-inode tail reset and untouched shared
  anonymous identity across fork. The native failure sweep covers 6 private-file,
  7 shared-file, 4 same-page inode, 7 absent-page same-inode, 8 shared-anonymous
  and 8 table-growth allocation
  points, including exact metadata/table pointer and extent preservation. An
  ordinary backing-quota refusal retries after increasing its allowance.
  Alias admission now has 6 failure points, and the allocation gate passes 3,426
  checks. Native ASan/UBSan, standalone/Node and actual offline Chromium pass.
  The installed target Java still boots and reports OpenJDK Zero 21. At this
  kernel checkpoint the HotSpot hook remained open. Kernel evidence
  is in `build/aux/java/file-fixed-audit-report.json` and
  `build/java-file-fixed-*.log`.
  The HotSpot hook is now connected and the matching image rebuilt/installed.
  The compiled probe adds 14 checks for aligned two-page replacement, errno,
  immediate descriptor coherence, closed/unlinked backing and zeroed address
  reuse, plus unchanged bytes on readonly-file, invalid-fd and alignment
  refusal. The current gate passes 236 canonical native assertions and compares
  832 shared/96 legacy bytes in standalone, Node worker and offline Chromium.
  `test-java-file-heap` runs the actual JVM with `-Xms4m -Xmx16m
  -XX:AllocateHeapAt=/tmp`: 80 MiB allocation, weak-reference clearing/enqueue
  and 16 live roots pass. This 32-bit Zero file-heap reservation uses the common
  POSIX path; the compiled observer separately executes the requested-address
  backend. `test-java-command-file-heap-browser` supplies the same probe in the
  self-contained Java page. Current evidence is
  `build/aux/java/file-hook-audit-report.json` and `build/java-file-hook-*.log`.
  The real Java NIO matrix now passes host JDK 21 reference, native guest,
  ASan/UBSan and offline Chromium. It covers unaligned offsets and final bytes,
  immediate shared alias/descriptor coherence, private-copy isolation,
  whole/subrange force, load/residency, readonly buffer/channel errors,
  negative ranges, readonly extension refusal, invalid force ranges, empty and
  zero-length mappings, writable extension with a zero-filled gap, cross-thread
  writes, and closed/unlinked lifetime. The native sanitizer run needs the
  five-minute gate allowance; the initial two-minute attempt reached its
  deadline without a sanitizer diagnostic. Run `test-java-mapped-buffers` and
  `test-java-command-mapped-buffers-browser`. The native full Java suite includes
  both this matrix and the file-heap probe. Evidence is
  `build/aux/java/mapped-buffer-audit-report.json`,
  `build/java-mapped-buffer-*.log` and [the VM profile](guest-virtual-memory.md).
  This closes reserve/commit/protect/release, alignment, zero-fill and file-map
  transaction/lifetime acceptance for the selected Zero profile. Large pages
  remain explicitly unavailable. Resource classes and broader fatal-fault
  delivery/recovery retain their separate open checklist items.
- [x] Use explicit safepoint/handshake polling and Java null/stack checks
  appropriate to Zero. Audit any signal-based polling, suspension, guard
  pages and fault recovery; engine faults are not host signals. The GC must
  stop/acknowledge all required Java threads and see valid roots, including
  parked threads and threads entering/leaving JNI. The canonical Java runtime
  suite now passes `JavaGcPressureProbe` with `-Xmx16m`: it allocates 80 MiB,
  issues repeated `System.gc()`, observes a weak reference clear and checks 16
  live arrays after collection. This verifies constrained-heap collection and
  single-thread roots. `JavaGcThreadProbe` also passes with four workers parked
  in `Object.wait`, one worker spinning in Java with a live 1 MiB local array,
  and a sixth worker retaining another 1 MiB local while repeatedly entering
  `Thread.sleep`. The main thread waits until HotSpot reports `TIMED_WAITING`,
  allocates 80 MiB and forces repeated collection. All six roots survive and
  every worker resumes and joins. A weak reference clears. The same fixture
  passes through the compact command API and
  actual offline Chromium `file://` page/Blob worker. This covers parked Java
  roots, Zero backward-branch safepoint polling, the `ThreadBlockInVM` sleep
  transition and peer resumption in native and browser runners. An external JNI DSO calls back into Java after entry;
  that callback waits on a Java monitor while the main thread forces collection.
  The probe drops Java strong references and verifies an unrelated weak
  referent is reclaimed while JNI local and global references survive. It then
  releases the callback, lets the DSO park on the engine wait queue, and
  verifies the native call can still read both arrays. The Zero native-entry
  adapter places object arguments in a scoped JNI handle block; the DSO
  promotes one argument to a JNI global reference and deletes its incoming
  local reference. Java verifies both arrays become collectible after the
  native frame returns and the DSO deletes its global reference. Native,
  command API and offline Chromium gates pass. That initial probe did not cover
  block-spanning handle tables or concurrent nested JNI callbacks.
  The external JNI gate now adds `JavaJniBlockedGcProbe handles` under a
  16 MiB heap. Three native callers each create 192 arrays, retaining one third
  through local handles, one third through globals and one third through weak
  globals. Local handles span several JNIHandleBlocks, and a nested local-frame
  promotion exercises PushLocalFrame/PopLocalFrame. The pinned JNIHandleBlock
  capacity is 32, and wasm32 OopStorage blocks have BitsPerWord = 32 slots.
  Each caller keeps 192 local handles plus 64 global and 64 weak-global handles,
  crossing these boundaries before collection. Java records weak observers
  and clears its publication array. The callers then enter a nested
  Java/native/Java callback and park there while their peer forces collection.
  Java requires all 192 weak-only referents to clear while all 384 local/global
  referents survive. Returning native callers read both endpoints of every
  strong referent and verify that weak globals have cleared. All remaining
  observers must clear after JNI frame/global release. The full native external
  JNI suite passes with this mode and exact three-i32 JNI export signatures.
  Its focused build is under `build/aux/java/jni-handles`; the native suite log
  is `build/java-jni-handles-nested-runtime.log`.
  The native ASan/UBSan runner also completes this nested mode without
  diagnostics (`build/java-jni-handles-nested-sanitize.log`). The compact
  command API passes with 13 peak guest threads, recording the exact success
  marker in `embedding-java-jni-handles-command-results.json` under
  `build/engine/logs/`; its complete external JNI suite log is
  `build/java-jni-handles-nested-command.log`.
  Actual offline Chromium also passes the nested mode with 13 peak guest
  threads, only file/Blob requests and no browser/worker errors. Its report is
  `build/engine/logs/embedding-java-jni-handles-browser-results.json`, with the
  complete suite in `build/java-jni-handles-nested-browser.log`. The standard
  external-JNI fixture directory has been refreshed from the same sources.
  The follow-up fixture adds normal, JNI-cleared and JNI-rethrown exceptions
  from the deepest callbacks, checking throwable identity and cleanup. Nine
  bytecode cases recover as NullPointerException: field read/write,
  virtual/interface invocation, array length/read/write, monitor entry and
  throwing null. After the callbacks return, native callers publish a readiness
  bit and park in atomic waits without entering JNI/Java. Their peer forces
  four more collections and rechecks every weak observation before notifying
  the native waiters. Content checks and handle release follow both phases.
  The source audit is in [Zero safepoints](guest-java-safepoints.md): the
  interpreter polls its thread word, Java suspension uses handshakes/monitor
  waits, and protected polling pages remain metadata/diagnostics rather than
  executed Zero fault-based polling. Native sampler/crash-context paths are
  excluded by the selected feature/build profile.
  Completion acceptance passes against the matching installed and compact
  launchers. Native `--gc-only` and `--thread-semantics-only` pass; the final
  two-phase JNI fixture passes the full native external-JNI suite, ASan/UBSan
  and `-Xcheck:jni` without diagnostics. Command API and actual offline Chromium
  pass GC (16 peak guest threads), stack/thread semantics (13) and the final
  Java/native JNI-root and exception probe (13), with only file/Blob requests
  and no browser/worker errors. Freshly compiled GC/thread classes match those
  exercised, the installed launcher matches the built and compact copies,
  and the staged patch/overlay fingerprint matches repository inputs.
  Consolidated evidence is `build/aux/java/safepoint-audit-report.json`;
  complete logs are `build/java-safepoint-audit-{command,browser}.log`,
  `build/java-jni-native-state-{runtime,checked,sanitize,command,browser}.log`
  and the per-probe JSON records under `build/engine/logs/`. This closes the
  selected Zero/Serial-GC safepoint/root profile. Resource classes, file-map
  semantics, loader/fork concurrency and broad fatal-fault containment retain
  their separate open checklist items.
  A Java `StackOverflowError` probe is included in focused thread-semantics
  acceptance. Zero's `overflow_check` queries remaining WASTE evaluator depth
  through `waste_kernel.call_depth_remaining_v1` and reserves 160 evaluator
  frames for exception handling. `EXEC_MAX_CALL_DEPTH` is now 512 so the Java
  interpreter reaches its recoverable Zero stack check before the evaluator
  ceiling. The focused native and offline Chromium `JavaThreadSemanticsProbe`
  gates both catch recursive `StackOverflowError` and complete. The browser
  test must use a freshly staged command VFS containing the Java image with
  this import; an older launcher in the command VFS obscured the initial
  failure. The 512-frame capacity raises measured `engineMemoryBytes` for the
  same compact Java command session (9 guest threads, 254 guest pages) from
  205,127,680 to 235,995,136 bytes, an increase of 30,867,456 bytes. The
  thread-semantics browser run uses 285,540,352 engine bytes with 13 threads
  and 329 guest pages. `call-depth-limit.wast` now returns with 512 active
  frames and traps on the next activation in the native and browser runners.
  The native ASan/UBSan executor regression suite passes all 34 fixtures,
  including this boundary case. Native process-group (71 checks) and
  terminal-descriptor (120 checks) sanitizer gates also pass with the larger
  continuation arrays; broader evaluator stress remains open.
- [x] Keep native-stack anchor/register assumptions out of the host ABI.
  The WASTE OS/CPU adapter reports no host native frame PC, register context or
  signal context; `JavaThread::pd_last_frame` reads Zero's `JavaFrameAnchor`
  and `ZeroFrame` instead. `JavaThreadSemanticsProbe` verifies ordered nested
  `Throwable` frames with source lines and stack walks of peer Java threads
  parked in both `Object.wait` and `LockSupport.park`. The native
  `test-java-thread-semantics`, compact `test-java-command-threads`, and actual
  offline Chromium `test-java-command-threads-browser` gates pass. Existing
  JNI GC probes retain local/global handles through a blocked callback and
  reclaim them after native return; `make -C src/aux test-java-zero-yield`
  passes directed `siglongjmp` recovery and continued execution. Java
  exceptions stay within HotSpot, and guest non-local-control snapshots remain
  evaluator/thread scoped. Block-spanning handles, native-state collection and
  concurrent nested JNI callback/exception paths are covered by the safepoint
  audit above.
- [x] Implement Java-requested shutdown and uncaught-exception reporting.
  `JavaShutdownProbe` verifies that `System.exit(23)` runs one hook
  and preserves status 23, `Runtime.halt(29)` skips hooks and preserves status
  29, and an uncaught Java exception reports its diagnostic with status 1.
  The focused native gate is `make -C src/aux test-java-shutdown`. The same
  three shutdown cases pass in the actual Chromium embedding page through
  `make -C src/aux test-java-shutdown-browser`; the recorded browser result
  records the expected outcomes and exact output for all three modes.
- [x] Contain fatal VM faults and host resource failures without taking down
  the embedding engine, and prove the runtime can recover for another Java
  command where recovery is supported. The current audited profile passes 20
  direct-command and 20 actual offline Chromium cases, each followed by Java
  reuse. Eleven JNI cases cover unreachable, protected/unmapped memory,
  truncated file SIGBUS, C-stack guard/bounds SIGSEGV, integer division,
  invalid indirect calls, abort and JNI FatalError. Six resource policies cover
  file backing, instruction count, process/thread slots, resident pages and
  output. Java heap OOM recovery, file-heap initialization refusal and a
  blocked deadline complete the matrix. Fatal cases retain a parked Java peer
  and omit their post-call/shutdown-hook markers. Annotated traps preserve
  their guest signal in the public session result.

  The native CLI verifies all eleven guest fault statuses and next Java
  launches. A separate public native embedding consumer runs mapped-file
  SIGBUS and JNI FatalError followed by fresh Java sessions in one host
  process under ASan/UBSan. Host allocation injection now pairs all 90 refused
  allocations with 90 successful fresh sessions and complete tracked release.
  The audit exposed destructor execution while reaping killed/exited children
  or discarding a stopped capsule. Reclamation now skips those callbacks;
  spawn abort stops its candidate before releasing libraries. All three new
  cases fail on the old path and pass in the 3,644-check native/browser
  lifecycle gate. The 3,426 allocation, 226 ownership and 32 checkpoint checks
  pass. Native and Chromium ProcessBuilder stress, cancellation/reuse and the
  453-assertion C/C++ DSO profile confirm normal registered finalization and
  child ownership remain correct. Freshly compiled classes/JNI bytes and
  packaged/native runtime identities are checked by the aggregate audit.

  Reproduce with `test-java-fault-containment-native`,
  `test-java-fault-containment-native-embedding`, `test-java-fault-containment`,
  `test-java-fault-containment-browser` and `java-fault-containment-audit` under
  `make -C src/aux`. Evidence is
  `build/aux/java/fault-containment-audit-report.json` and
  `build/java-fault-*.log`; the source/result boundaries are in
  [Java failure containment](guest-java-failures.md). This closes guest fatal
  faults and handled host allocation/resource failure containment. Arbitrary
  native engine crashes or OS kills require an external supervisor; no
  in-process recovery from those events or restart of a corrupted JVM heap is
  claimed. The separate loader/fork/resource-capability requirements remain.

  Earlier focused gates, retained for traceability: one fatal fault case loads a guest
  `.so.wasm` JNI library that traps during the native call: the browser command
  reports `trapped`, omits the post-call marker, and then runs another Java
  command successfully in the same embedding page. Run it with
  `make -C src/aux test-java-fault-jni-browser`; broader fatal-fault paths
  remain unverified. `JavaTimeoutProbe` confirms the browser command reports
  `timed_out` after entering `Thread.sleep` and that a subsequent Java command
  succeeds; run it with `make -C src/aux test-java-timeout-browser`. The
  ProcessBuilder browser gate already cancels Java while it waits for a child,
  checks `cancelled`, and runs Java again successfully; see
  `make -C src/aux test-java-processes-browser`. A separate probe writes 1 MiB
  with a 64 KiB host output cap; the command reports `limit` with the output
  quota diagnostic, stops before its post-write marker, and allows a subsequent
  Java run. Run it with `make -C src/aux test-java-host-limit-browser`.
  `JavaMemoryLimitProbe` retains 1 MiB arrays under a 512-page command cap; the
  browser run reports `limit` with `guest resident memory page limit exceeded`
  after `before-memory-limit`, then successfully runs `java -version` in the
  same embedding page. Run this with
  `make -C src/aux test-java-memory-limit-browser`; the result is recorded in
  `build/engine/logs/embedding-java-memory-limit-browser-results.json`. Other
  host resource failures and broader fatal-fault paths still need acceptance.
  `JavaThreadLimitProbe` adds a host thread-slot quota case: it retains parked
  workers until the command reaches its 16-thread cap. The direct command API
  gate `make -C src/aux test-java-thread-limit` reports `limit` with
  `guest thread slot limit exceeded`, exactly 16 peak records and only the
  pre-limit marker. A subsequent `java -version` succeeds in the same runtime
  with the same 16-thread cap (nine peak records). Evidence is recorded in
  `build/engine/logs/embedding-java-thread-limit-command-results.json`. The
  actual offline Chromium Blob worker also reports the same limit, peak count
  and recovery under that cap through `test-java-thread-limit-browser`, with
  no external requests or browser/worker errors over the whole sequence. Its
  result is `build/engine/logs/embedding-java-thread-limit-browser-results.json`.
  These focused cases are subsumed by the audited failure/reuse profile above;
  their original targets remain available.

Acceptance: the target JVM initializes real service threads, executes an
initial Java main, repeatedly collects a constrained heap, and terminates
cleanly. Force safepoints with runnable, parked, native and blocked threads;
prove roots survive and peers resume. No skipped thread creation or ignored
native initialization failures count as success.

### 7. Build the launcher and matching Java runtime image

The static launcher and matching module image build through
`make -C src/aux java-zero-image`. WASTE `libjli` binds directly to the
statically linked JNI entry points, and the launcher links the Java base
archives, JDWP archives and staged `libffi`. The installed launcher is
6,850,909 bytes in the current VFS tree. `build/aux/java/runtime-package`
stages that launcher and its matching runtime image as 261 files. The published
image passes `audit_runtime.py` with 283 imports resolved and 867 static JDK
exports; the native shutdown probe passes against it. `install-java` publishes
the build result at `/usr/bin/java` alongside its
matching target `images/jdk` runtime tree. The launcher's default Java-home
discovery locates `/usr/lib/jvm/waste-openjdk-21`. The current published image
passes full native acceptance for `-version`, a classpath main, a compressed
resource JAR, Java `Files.writeString`/`readString`/`delete`, four Java worker
threads using synchronized monitor entry and `join`, and a lambda/stream
pipeline. The 2026-11-10 startup failure was traced to JNI exports being lost
in the final `jdk-image` launcher relink; the fix passes those exports through
that make invocation. The
earlier `getcwd` blocker was a stale provider ABI mismatch
and is resolved by rebuilding/installing libc. Earlier images also hit the
guarded `waste_kernel.call_scalar_v1` path during libc heap mutation, with a
trace through HotSpot `ReservedSpace::page_align_size_down`; the current smoke
sequence does not reproduce that trap. Keep the mutation guard intact. The
selected JNI callback/root and GC profile is verified in the safepoint audit
above. Concurrent loader/fork ownership, absent cancellation APIs, file-map
coherence and resource/fault acceptance retain their open checklist items.

- [x] Build a WASTE Java launcher over the standard OpenJDK launch APIs, linked
  with the shared guest CRT/libc. The installed package passes `-version`,
  classpath-main, manifest-main JAR, resource and file-I/O probes. Main
  argument forwarding, a broader audited VM-flag set and constructor/TLS
  ordering remain in the separate compatibility checklist below.
- [x] Build target `java.base` native support, including JAR/ZIP and module
  image loading. The pinned OpenJDK build uses its bundled zlib with the guest
  ABI and statically links the launcher. The current full `test-java` run boots
  the installed matching module image, runs a manifest-main JAR with a deflated
  `greeting.txt` resource and verifies its exact contents. This closes the
  exercised runtime profile; broader JAR/ZIP compatibility remains under the
  stream and encoding acceptance below.
- [x] Generate matching classes/modules from the pinned source and target
  configuration using host build tools. If using host `jlink`, feed audited
  target module inputs: copying an unrelated host JDK image can retain host
  native libraries, release properties or mismatched implementation classes.
  `images/jdk` is built from the staged pinned target JDK modules.
- [x] Use built-in native-library registration for statically linked JDK
  libraries while preserving Java `System.loadLibrary` behavior. OpenJDK's
  `NativeLibraries` patch recognizes the selected built-ins; Zero's
  `os::dll_load` resolves their names against the launcher's guest export table.
  The native Java/PlantUML runs exercise these libraries without host `.so`
  files.
- [x] Implement and test real guest `.so.wasm` loading for the declared
  external JNI profile; ELF/native host libraries remain incompatible. The
  `Java_JavaExternalJniProbe_value` DSO is staged beside a class whose two
  Java threads concurrently call `System.load` for the same path before the
  main thread invokes the method and asserts the returned JNI value. `make -C src/aux
  test-java-external-jni` passes in the native guest runner;
  `test-java-external-jni-browser` passes through the Java command API and the
  actual offline Chromium `file://` page/Blob worker, including a blocked JNI
  call across concurrent GC. Complete DSO search/interposition semantics,
  additional cancellation paths and resumable/concurrent loader transactions
  through Java remain separate requirements above.
- [x] Support the tested VFS file, resource and class-loading paths. The
  large-file providers and explicit Zero profile are implemented above;
  `test-java` passes class execution, `java.nio.file` read/write/delete,
  compressed manifest/resource JAR loading, UTF-8 data and classloader-race
  probes. Do not silently change installed narrow `off_t` layouts; versioned
  wide providers cover positional I/O and stream offsets.
- [x] Expand Java stream, encoding and JAR compatibility beyond the tested
  UTF-8/resource profile. The expanded profile exercises all 173 installed
  charset providers natively and archive reads/writes in native and offline
  browser runs, preserving the pinned JDK's format support. The probe checks byte-stream
  mark/reset and bounded reads, data stream integer/long/modified-UTF round
  trips, UTF-8 decoding across two-byte source reads, UTF-16LE and ISO-8859-1
  conversion, Windows-1252 and Shift_JIS mappings, decoder malformed-input
  actions, writer flush/close and mixed line endings. The installed-image probe
  now also checks US-ASCII, UTF-16 byte-order marks, ISO-8859-15, GB18030,
  EUC-JP and Big5 against known byte vectors. All pass in the full installed
  image, the compact Java command API and its actual offline Chromium Blob
  worker. The expanded vector probe now also verifies Central European
  ISO-8859-2, Cyrillic Windows-1251 and KOI8-R, and Korean EUC-KR mappings.
  These additional encodings pass `test-java-streams`,
  `test-java-command-streams`, and the actual offline Chromium
  `test-java-command-streams-browser` gate. The compact PlantUML image now
  includes the `jdk.charsets` provider
  module after the EUC-JP probe exposed its absence; the reviewed module closure
  is nine modules. The full installed image enumerates all 173 available
  charset providers and checks canonical lookup plus aliases. New vectors
  verify GBK, ISO-2022-JP and IBM037 byte mappings in the installed image,
  compact command API and offline browser. The full provider enumeration stays
  in the native installed-image gate: running it in the compact browser worker
  exceeded the Chromium evaluation timeout, while the browser mapping vectors
  pass. `JavaArchiveProbe` also passes
  `JarFile` main and per-entry manifest-attribute checks, stored and deflated
  entry reads with CRC verification, directory enumeration, UTF-8 entry names,
  a deflated data-descriptor entry, and Java 21 multi-release selection while
  `JarInputStream` enumerates the base and versioned physical entries. The
  `ZipInputStream` rejects a deliberately damaged stored-entry CRC and a
  corrupt CRC in a signature-marked ZIP data descriptor. A temporary RSA-signed
  archive verifies entry digests and exposes its signer through
  `JarEntry.getCodeSigners()`. A separate legacy ZIP fixture
  verifies `ZipFile` decodes CP437 names when explicitly given IBM437 and
  rejects the same malformed name through its strict default UTF-8 constructor.
  The focused `test-java-jars` gate also exercises ZIP64 end-of-directory
  records and a central-directory entry whose sizes and local-header offset use
  ZIP64 extra fields. The installed `JarFile` reads its stored and deflated
  entries successfully. `JavaArchiveProbe` now verifies signatures through
  both `JarFile` and `JarInputStream`, plus archive and per-entry ZIP comments;
  focused `--jar-only` and full native Java runtime acceptance pass against the
  published VFS image.
  The pinned OpenJDK 21 `java.util.zip` source validates central-directory
  extra-field framing and ZIP64 values, but does not interpret the Info-ZIP
  Unicode path/comment extra-field identifiers (`0x7075`/`0x6375`); names and
  comments are decoded from their ZIP header bytes using the flag-selected or
  explicitly supplied charset. WASTE should preserve that JDK behavior rather
  than add a non-upstream name override. `test-java-jars` now verifies this
  behavior for both a valid Unicode path/comment extra and a path extra with
  an invalid filename CRC: `ZipFile.getEntry` continues to use the header name,
  `ZipEntry.getComment()` remains unset, and `ZipEntry.getExtra()` exposes the
  raw fields. The focused native acceptance passes. Broader charset/ZIP-feature
  combinations now have additional cases: Java writes stored/deflated archives
  with UTF-8, Shift_JIS and Windows-1251 names/comments and UTF-16LE payloads,
  then reads them through random and sequential APIs. CRC/content, UTF-8 entry
  flag precedence and a modified signed-entry digest are checked. Host JDK 21
  and native combined-corpus acceptance pass. Stateful stream tests split
  ISO-2022-JP, Shift_JIS, UTF-8 and UTF-16 at single-byte/single-character
  boundaries with flushes between writes, and require incomplete input errors
  at EOF/close. Native and command stream gates pass.
  The full native provider inventory now validates every canonical name and
  alias, every encoder and decode-only providers; its behavior fingerprint
  matches host JDK 21 across all 173 providers. The reference is
  `4ae1ddcfda080a353a00d03230af120ba8e2283d805149a1b01105f63775341b`.
  `test-java-jars-browser` and shared `java-archive-probe.mjs` run all archive
  cases through four bounded sections. Native combined-corpus acceptance
  matches host JDK 21. Command API and actual offline Chromium pass all four
  archive sections and the final stateful-stream probe, with only file/Blob
  requests and no browser/worker exceptions. The measured browser archive
  sections take 161/225/225/226 seconds; each now has a 360-second guest limit
  and a separate browser evaluation. Earlier combined runs exceeded their
  two/four-minute limits; these diagnostics remain in the build logs. Every
  corpus assertion remains enabled in the sectioned workflow.
  Freshly compiled classes match the exercised fixtures; the native and
  compact Java launchers match. Aggregate evidence is
  `build/aux/java/java-io-audit-report.json`, with
  `build/aux/java/archive-sections-tests/{host,native}-reference.json`,
  `build/java-charset-{host-inventory,inventory-native}.log`,
  `build/java-archive-sections-browser.log`,
  `build/java-stream-profile-{command,browser}.log` and per-probe JSON under
  `build/engine/logs/`. The profile and test boundaries are documented in
  [Java I/O acceptance](guest-java-io.md). This closes the stream/charset/JAR
  expansion item; file-map coherence, resource classes and fatal-fault handling
  retain their separate open requirements.
- [x] Exercise Java thread start/join, monitors, wait/notify, sleep,
  interruption, volatile/atomic publication, park/unpark, exceptions,
  reflection, invokedynamic/lambdas, class-loader races and GC pressure.
  Java thread interruption must remain distinct from pthread cancellation.
  Establish platform-thread support first; do not promise virtual threads or
  other continuation-dependent JDK features without verifying the selected
  Zero implementation and adding explicit acceptance coverage. The current
  native package gate covers four `Thread.start`/`join` workers
  sharing a synchronized counter and a separate invokedynamic lambda/stream
  path. `JavaGcThreadProbe` adds a constrained-heap safepoint case: four
  workers retain 1 MiB arrays in live frames while parked in `Object.wait`, a
  fifth spins in Java with a live local array, and a sixth retains a local
  array while repeatedly sleeping in HotSpot's `ThreadBlockInVM` path. The
  main thread waits for the sleep worker's `TIMED_WAITING` state, allocates 80
  MiB, forces collection, then releases and joins all workers. The gate
  confirms a weak reference clears, all six stack roots retain their contents
  and all peers resume. The JNI blocked-call probe separately covers local and
  global handle roots during a Java callback wait and native return.
  Block-spanning handle tables, nested callback/exception paths and
  native-state collection pass the separate safepoint audit above.
  The separate `JavaThreadSemanticsProbe` now passes through the native
  package, compact Java command API and offline Chromium page/Blob worker. It
  verifies monitor wait/notify, volatile and `AtomicInteger` publication,
  `LockSupport` park/unpark, interrupting `Thread.sleep` and observing its
  cleared interrupt status, nested interpreted stack-frame order and source
  locations, stack walks of peer threads parked in `Object.wait` and
  `LockSupport.park`, exception handling and reflective invocation.
  The new `JavaClassLoaderRaceProbe` makes 12 threads concurrently load one
  class through the system loader and verifies one class identity and one
  initializer execution using a barrier that holds initialization until every
  worker reaches its first lookup. It passes in the native runtime, compact
  command API and actual offline Chromium Blob worker, reaching 22 peak guest
  threads and 509/510 peak guest pages in Node/Chromium.
  Native callback reentrancy, broader exception/concurrency stress and Java
  session cancellation remain open. The same compiled class bytes
  pass the compact Java command API and the offline Chromium `file://` page's
  Blob worker. The GC browser gate checks status zero, exact output, 16 peak
  guest threads, worker enrollment and absence of worker exceptions. The
  thread semantics fixture also passes both command API modes and offline
  Chromium, reaching 13 peak guest threads. Reproduce with
  `make -C src/aux test-java-command-gc`,
  `make -C src/aux test-java-command-gc-browser`,
  `make -C src/aux test-java-command-threads`,
  `make -C src/aux test-java-command-threads-browser`,
  `make -C src/aux test-java-classloader`,
  `make -C src/aux test-java-command-classloader` and
  `make -C src/aux test-java-command-classloader-browser`.

Acceptance: installed `java` runs a main class and a manifest-main JAR with
resources and compressed entries, performs I/O and multithreaded work, and
returns expected output/status. CPU-bound and blocked runs cancel within
bounded pump progress. Repeated fresh sessions remain isolated.

### 8. Package the Java command and integrate existing consumers

- [x] Add `src/aux/java/java.mk`, source staging/profile files, README and
  package test harnesses. Expose `java`, `java-runtime-package`,
  `install-java` and `test-java` targets through `src/aux/Makefile`. Build
  outputs stay under `build/aux/java/`; installation is a separate operation.
- [x] Add `java-source-package` and verify corresponding-source reproducibility
  for the selected OpenJDK and native dependencies. The target builds two
  independent deterministic archives from the pinned OpenJDK/libffi commits
  and byte-compares them. `build/aux/java/waste-java-corresponding-source.tar.gz`
  passed at 114,950,461 bytes with SHA-256
  `513584ef477dfe75e8e09b45e12888da5037ba14dbcd312f82021949c2bbe129` after
  adding the HarfBuzz destroy-callback ABI patch.
- [x] Install `/usr/bin/java` and the selected runtime image, configuration,
  security data and notices with the shared-v1 libc profile through the VFS
  publication workflow. Installation succeeds, `java-audit` sees the
  matching image, and the refreshed native `test-java` acceptance passes.
  Java component publication now removes the old owned runtime-image subtree
  atomically before installing a new profile, so full-to-compact switches do
  not leave stale modules or data files behind.
- [x] Complete static import/provider-closure auditing and verify all selected
  native resources are installed. `make -C src/aux java-runtime-audit` checks
  all 274 launcher imports against exact provider signatures: 238 imports from
  installed shared-v1 libc exports and 36 engine imports from the compiler's
  audited runtime map. It also checks all 867 static JDK exports derived from
  the linked native archives, byte-compares the installed 261-file Java
  component with its package, and verifies the module image, security/time
  resources, ten referenced fonts and OFL notice. The current report is
  `build/aux/java/runtime-audit.json` (150,931,023 package bytes).
- [x] Register the Java package component in `vfs.py` and provide explicit
  `java-audit`, `java`, `install-java` and `test-java` targets without
  implicit network downloads. `start.sh` now exposes `--java-audit`,
  `--java-install` and `--java-test`, with wizard actions and boot-JDK
  prerequisite guidance.
- [x] Add a selected Java resource profile to `src/html-rt/command/` and run
  it through the existing command-session API. `make -C src/aux java-command-package`
  stages a build-only VFS with the compact PlantUML Java
  image, then packages 80 selected guest resources. The canonical full Java
  image remains installed in `src/vfs`. The package page is 106,561,473 bytes;
  the 79,378,081-byte resource set plus runtime page occupies 186,639,204
  bytes. `embedding-package.mjs` verifies every resource and artifact digest.
  The offline Chromium gate opens this exact artifact from `file://` and
  completes Java `-version` without external requests. The package profile
  allows 128 MiB of filesystem backing, 2048 guest pages and 64 thread records.
  `node src/html-rt/test/embedding-package.mjs build/html-rt/embedding-java`
  validates every digest and runs the packaged JVM. In the compact profile,
  OpenJDK 21 `-version` exits zero through both the JavaScript command API and
  the browser's Blob worker. It reports 9 peak threads, 254 peak guest pages,
  and 79,443,617 peak filesystem bytes; the engine Wasm memory grew to
  202,047,488 bytes. ABI 1.1 thread quotas and resource reports are negotiated
  as documented. Profile limits are explicit and the general command API
  defaults and earlier ABI callers remain unchanged. The separate GC probe
  reports 16 peak threads, 630 guest pages, 82,396,534 peak filesystem bytes,
  1,682,239,868 guest instructions and 308,543,488 engine Wasm bytes in the
  Node command API run. Chromium confirms 16 threads, 630 guest pages and
  308,543,488 engine Wasm bytes. These are separate runs; page and instruction
  totals vary slightly between executions and are recorded as samples.
  The thread-semantics Node run reports 13 peak guest threads, 329 peak pages,
  79,450,658 peak filesystem bytes, 890,118,422 instructions and 236,847,104
  engine Wasm bytes. Chromium reports the same thread/page/filesystem peaks,
  890,307,641 instructions and 236,126,208 engine Wasm bytes.
- [x] Measure raw/compressed executable and runtime-image sizes, startup,
  peak resident guest pages and command-engine Wasm memory. Check the VFS
  entry/byte, executable byte, type/function/import and segment bounds in
  `src/config.h`.
  The full runtime package is 150,931,023 bytes and the compact nine-module
  package is 81,904,838 bytes. The installed Wasm launcher is 6,842,281 bytes;
  the compact module image is 67,127,088 bytes. `-version`
  takes 10.4 seconds in the native runner and compact-profile PlantUML sequence
  SVG takes about 270 seconds. The compact command-session Java version probe
  records 254 peak guest pages, 79,443,617 peak filesystem bytes and
  202,047,488 bytes of engine Wasm memory in both Node and offline Chromium.
  `java -version` also takes 10.29 seconds and peaks at 657,952 KiB native
  runner RSS (`build/aux/java/native-startup-rss.json`). The current static startup code inventory records two guest code files and
  14,430 defined functions in `build/aux/java/completion-code-inventory.json`;
  per-thread evaluators reuse that code. This is not a peak DSO/instance count. Rendering RSS, outer browser memory and
  sampled Java stack use are now measured. The outer-browser PSS includes
  Chromium and helper processes and must not be compared directly with the
  2 GiB per-Wasm-memory limit. Adjust bounds only from evidence and test
  rejection above the new limits.
- [x] Establish a separate Java distribution budget. Set review ceilings for
  the full profile at 165 MB per runtime package and 170 MB raw/130 MB gzip
  for the standalone page. Set the compact PlantUML profile at 90 MB per
  runtime package and 140 MB raw/105 MB gzip for its standalone page. Here MB
  means 1,000,000 bytes. Measured full artifacts are 150.9 MB, 153.3 MB and
  115.0 MB (runtime package, page raw, page gzip); the current compact
  nine-module PlantUML artifacts are 81.9 MB, 123.3 MB and 92.9 MB in the
  same order. The compact budget was regenerated from the current package and
  page at `build/aux/java/budget-plantuml.json` after adding `jdk.charsets`.
  These limits apply only to the Java profile; Java resources do not consume
  AWK/M4/DOT package budgets.
- [x] Produce notices, pinned revision/patch metadata and a reproducible
  corresponding-source package for the selected OpenJDK/native dependencies.
  The archive retains upstream license files and includes `sources.json`, a
  manifest of upstream revisions plus SHA-256 hashes for every WASTE-owned
  patch, overlay and libffi adaptation file, and a detached archive checksum.
  Keep generated metadata informational for local edits; HTML packaging
  consumes current installed bytes without building or reinstalling them.

Acceptance: a fresh build, unchanged repeat build, explicit install, native
invocation, browser Bash invocation and standalone offline Java consumer all
use the same checked guest bytes and runtime image. A separate source-package
build reproduces the documented profile without changing any submodule.

### 9. Add headless rendering and PlantUML acceptance

- [x] Pin a PlantUML release/JAR and run dependency analysis plus runtime
  probes to select its headless SVG module closure. Host `jdeps` reports roots
  `java.base,java.desktop,java.logging,java.prefs,java.scripting,jdk.unsupported`;
  target `jlink` resolves those roots to eight modules with transitive
  `java.datatransfer` and `java.xml`. The EUC-JP acceptance probe then exposed
  the need for `jdk.charsets`; the reviewed current profile resolves to nine
  modules. The reduced image boots and renders the
  sequence fixture with the bundled fonts. `jdeps` reports unrelated optional
  JAR dependencies as missing, so this closure is scoped to the exercised
  headless SVG CLI profile.
- [x] Port and package the OpenJDK headless/font dependencies needed by the
  tested SVG profile, including the statically linked FreeType/text stack.
  The VFS carries the Noto Sans, Serif and Mono faces, OFL notice, Java font
  configuration and Linux-specific map selected by the WASTE Java personality;
  browser and native sequence SVG acceptance do not depend on host fonts or
  canvas measurement. Broader Unicode/font fallback remains part of diagram
  acceptance below.
- [x] Render a simple sequence diagram to SVG in native and offline-browser
  sessions. `make -C src/aux test-java-plantuml WASM_RUNNER=../../build/cli-rt/wasm`
  now passes after replacing the installed full image with the exact compact
  nine-module image: the complete Java runtime suite passes, the PlantUML Java
  API produces the reviewed 3,035-byte SVG, and the installed `-pipe -tsvg`
  command returns sequence SVG through Graphviz. The offline Bash page and
  compact command-session browser artifact also render sequence SVG from
  `file://`, with no external requests.
- [x] Render a minimal Unicode class diagram with Smetana in native and
  offline-browser sessions. The `Café Book` fixture emits valid SVG with its
  class/member labels after the HarfBuzz callback ABI correction described
  below. Native execution passed in 373 seconds and saved
  `build/aux/plantuml/class-smetana.svg` (1,778 bytes, viewBox 121×95). Host
  JDK 21 produces a valid 1,834-byte SVG with viewBox 119×92. The offline
  Chromium `file://` run also passed status zero, verified both labels and
  issued no external runtime requests; its screenshot is
  `build/html-rt/offline-browser-check/bash-plantuml-class.png`. The patched
  full 261-file Java package was then installed in the canonical VFS, and
  `make -C src/aux test-java WASM_RUNNER=../../build/cli-rt/wasm` passed the
  version, class/resource JAR, file I/O, thread/monitor, lambda, process and
  Graphviz-pipe acceptance cases. `test-plantuml-runtime` then passed the Java
  API sequence render and installed `-pipe` CLI against that full profile.
- [x] Visually compare the minimal Smetana class SVG with host JDK 21 output.
  Both render the same class/member arrangement and readable Unicode label;
  the host image is 2 pixels narrower and 3 pixels shorter. This fixture's
  geometry and escaping are accepted, with the measured difference retained
  as a font-metric note.
- [x] Add activity-diagram acceptance with normalized geometry and escaping
  checks across the pinned host JDK/JAR, native runner and offline browser.
  `PlantUmlActivityProbe.puml` checks six text labels including
  `Café Ω Журнал 💣`, `&` and `<input>`, verifies XML escaping and compares
  12 control-flow shapes.
  Host and WASTE SVG viewBoxes are 224×268 and 231×273, a 3.1% width and 1.8%
  height difference. The browser `file://` run passes the same labels, shape
  count and geometry comparison against the native SVG, with no external
  requests. Reproduce with `make -C src/aux test-plantuml-activity-render` and
  `make -C src/aux test-plantuml-activity-browser`; the offline browser artifact
  is `build/html-rt/offline-browser-check/plantuml-activity.svg`.
- [x] Expand Unicode/font-fallback acceptance beyond the current Latin, Greek
  and Cyrillic glyphs. The WASTE font map registers Noto Sans Symbols 2 as
  its Java fallback, and the activity fixture includes U+1F4A3 (💣), which the
  primary Noto Sans face cannot display. The host JDK confirms the missing
  base glyph, and the native WASTE runner passes the direct
  `Font.canDisplay`/glyph-selection probe; PlantUML host/WASTE
  output retains all 12 control-flow shapes with viewBoxes 265×268 and 272×273.
  The focused native gate and actual offline Chromium `file://` gate pass with
  the same six labels, 12 shapes, 272×273 WASTE geometry and XML escaping; the
  browser makes no external requests. The browser rerun exposed a stale-metrics
  comparison and an intermittent status 127. Refreshing the canonical native
  metrics and capturing the guest stderr produced a clean browser pass. The
  final SVG is `build/html-rt/offline-browser-check/plantuml-activity.svg`.
  PNG/PDF, interactive AWT and Swing remain follow-on features unless the
  dependency audit makes a subset necessary.
- [x] Exercise Java `ProcessBuilder` with installed `/usr/bin/echo` and
  `/usr/bin/cat`; native `test-java` verifies concurrent children, captured
  output, separate stderr, stdin-to-stdout pipes, nonzero exit status, timed
  wait, termination and reaping through WASTE's direct `posix_spawn` launch
  path.
- [x] Stress concurrent launch and reaping through Java `ProcessBuilder`. The
  focused `make -C src/aux test-java-processes` gate passes on the installed
  full Java image: four Java threads concurrently start and reap children, then
  two waves each start 16 children before collecting output (32 additional
  launches total). It streams 256 KiB through a `cat` child's stdin/stdout
  pipes, compares every byte, and verifies both graceful `destroy()` and
  `destroyForcibly()` termination followed by reaping. The latest offline
  browser run recorded 18 peak threads, 434 guest pages and 343,343,104 engine
  Wasm bytes. The
  engine's fresh-image spawn path retains its separate
  native/browser/standalone acceptance. On 2026-11-13 the native probe exposed
  that the original 64-descriptor per-process ceiling was too small for the
  JVM plus its retained child pipes: the fork/exec error handshake failed
  during the 16-child wave. Raising `POSIX_KERNEL_FD_MAX` to 256 made the same
  installed-image probe pass. Resource-limit checks now assert the 256-slot
  initial ceiling and still exercise reductions to 64 and below. On
  2026-11-14, rerunning against a rebuilt image showed that the installed
  `lib/modules` still contained an older `ProcessImpl` class whose default was
  `FORK`, while the staged class selected `POSIX_SPAWN`. Reflection confirmed
  the stale runtime value (`FORK` with no launch property). After regenerating
  the JMOD set and installing the refreshed image, the unforced native
  ProcessBuilder probe passed all 32 burst launches, the concurrent-launch
  wave, pipe backpressure, and child termination/reaping. The focused
  offline-browser gate still needs a rerun against this refreshed default-mode
  image.
- [x] Verify Java `ProcessBuilder` in the actual offline embedding page. The
  `test-java-processes-browser` gate runs the same canonical probe from
  `file://`, injecting its class and executable utility inputs. It passes with
  18 peak guest threads, 434 guest pages and 343,343,104 engine Wasm bytes;
  `build/engine/logs/embedding-java-processes-browser-results.json` records
  status zero. The native and browser
  probes therefore cover concurrent launch, repeated reaping, pipe
  backpressure and graceful/forced termination. The refreshed image also
  passes browser cancellation while waiting for a child, followed by a new
  Java run in the same offline page.
- [x] Cancel a WASTE Java run while it is blocked in `Process.waitFor()` and
  verify child cleanup and embedding recovery. The offline browser probe starts
  `/usr/bin/sleep` for 120 seconds, flushes a Java marker immediately before
  `waitFor()`, then cancels the run after the marker appears. Chromium reports
  `cancelled` with two peak guest processes, and a fresh Java `-version` run
  exits zero. The browser command wrapper destroys its handle in
  `src/html-rt/command/waste.mjs` on every completion path; this releases the
  engine session, whose `native_store_free()` destroys each remaining process
  capsule and kernel (`src/engine/store.c`). The child and its kernel resources
  therefore cannot outlive the cancelled session. See
  `build/engine/logs/embedding-java-process-cancel-browser-results.json`.
- [x] Extend the `dot` package with Expat-backed HTML-like labels. The
  corresponding-source package now stages pinned Expat source and records its
  revision alongside Graphviz; WASTE's Expat configuration enables namespaces
  and uses the kernel-backed `getrandom` provider for hash randomization while
  disabling DTD/general-entity expansion. The installed `dot` WAST passes an
  HTML `<TABLE>` label with a named `&amp;` entity, alongside the existing SVG,
  plain, DOT, JSON and xdot cases (`make -C src/aux test-dot`, 55 assertions).
  Expat's security check remains enabled; the first compile caught the missing
  entropy configuration, which was corrected by compiling its `random_getrandom.c`
  adapter against WASTE libc's cryptographic `getrandom` capability.
- [x] Complete larger Graphviz child-process stress demanded by PlantUML.
  `plantuml -testdot` now exits
  successfully and reports the installed Graphviz 16.1.1 WASTE build plus
  successful file generation. A Java subprocess probe feeds DOT through stdin
  and validates Graphviz's SVG stdout and exit status; the `dot` package's own
  WAST covers SVG, plain, DOT, JSON and xdot output. The native and offline
  browser Graphviz-backed class renders pass. The isolated
  `test-java-graphviz` gate lays out a 512-node graph, concurrently drains
  151,778 SVG bytes and 88,391 verbose stderr bytes, checks both streams and
  enforces a 15-second child deadline. The separate ProcessBuilder probe covers
  graceful/forced timeout termination and reaping.
- [x] Render the Unicode class fixture through PlantUML's Graphviz layout in
  the native WASTE runner and offline Chromium. The dedicated canonical input
  `ClassGraphvizProbe.puml` omits the Smetana pragma; PlantUML returns a complete
  SVG with `Café Book` and `render SVG`. The native render passed in 349.37
  seconds with the compact Java image. The standalone browser `file://` run also
  passed with status zero and no external requests, saving
  `build/html-rt/offline-browser-check/bash-plantuml-graphviz-class.png`.
  The native RSS sample for the same canonical fixture is recorded in Stage 0.
  The same native report records 12 sampled Java thread stacks; the deepest
  observed pointer was 465,600 bytes below the top of a 1 MiB stack.
  The successful Chromium process-tree RSS/PSS sample is also recorded in
  Stage 0; its terminal transcript is
  `build/html-rt/offline-browser-check/plantuml-graphviz-browser-transcript.txt`.
  Reproduce with `make -C src/aux test-plantuml-graphviz-class-render` and
  `make -C src/aux test-plantuml-graphviz-class-browser`.
- [x] Package `/usr/share/plantuml/plantuml.jar` and an optional guest wrapper
  through a separate `src/aux/plantuml/` package with its own build/install/
  test targets. Keep Java useful independently of this application. The
  package now installs the pinned JAR, `/usr/bin/plantuml` wrapper and GPL
  notice into the canonical VFS; native Bash ran the wrapper and rendered a
  sequence SVG from the mounted `.puml` fixture.

Acceptance: the same installed Java/PlantUML/fonts produce reviewed SVG for
sequence and class diagrams in native and actual offline browser sessions.
Check labels, geometry, escaping and Unicode/font fallback, and compare
normalized SVG where metadata or identifiers are intentionally variable.
Also compare representative results with the pinned JVM/JAR on a host JDK;
host rendering is a reference, not a substitute for WASTE execution.

#### Current PlantUML integration checkpoint

The PlantUML source is pinned at `a6420f610eb8362d758becd66607c7f8d40e3edc`
and staged read-only under `build/aux/plantuml/repository`. Its Gradle `jar`
target builds a self-contained 30,059,816-byte JAR. `install-plantuml` places
that JAR at `/usr/share/plantuml/plantuml.jar`, installs an executable
`/usr/bin/plantuml` wrapper and copies the GPL notice. Native acceptance has
rendered the sequence probe through the Java API and through the installed CLI
from a VFS `.puml` file; the Java API SVG is 3,035 bytes. The installed CLI
also renders through stdin with `-pipe -tsvg`. The offline Bash page now boots
Java 21 and renders the sequence fixture with the packaged PlantUML CLI from
its `file://` VFS; Chromium verified the SVG labels, status zero, no external
requests and saved `build/html-rt/offline-browser-check/bash-java.png`.

The full Java self-contained page is 153,346,119 bytes raw and 115,032,949
bytes gzip by `budget.py`. The current compact nine-module profile produces an
81,904,838-byte runtime package and a 123,337,110-byte page (92,946,692 bytes
gzip). Both are below the Java distribution ceilings in stage 8. The launcher
is 6,842,281 bytes, the PlantUML JAR is 30,059,816 bytes, and bundled fonts
occupy 6,752,585 bytes. The compact image does not yet replace the default
Java image; broad charset/JAR and runtime compatibility remain open.

Chromium has now booted the compact page from `file://`, run Java's `-version`
command, rendered a PlantUML sequence SVG through the installed CLI, and
verified status zero with no external requests. The screenshot is
`build/html-rt/offline-browser-check/bash-java.png`. The broader native Java
acceptance suite passes against the compact VFS, covering JAR resources,
filesystem I/O, threads, lambdas, stderr, child termination/reaping and
Graphviz pipes. The reproducible `java-zero-plantuml-image` target now uses
the reviewed profile in `src/aux/java/plantuml/modules.json`, verifies the
resolved nine-module closure, and leaves the full default image in place.

Host `jdeps --ignore-missing-deps --multi-release 21 --print-module-deps`
reports six PlantUML CLI module roots. The WASTE `jlink.py` wrapper previously
forced every request to `ALL-MODULE-PATH`; it now accepts explicit reviewed
module roots. Linking the six roots initially produced an eight-module runtime
image of 90,802,585 bytes on disk, compared with 253,305,084 bytes for the full
image. Adding `jdk.charsets` for the expanded charset probes produced the
current nine-module image, whose module file is 67,127,088 bytes (the package
also contains the launcher, native archives, Java metadata and support files).
The minimized image boots and renders sequence and minimal class SVG in the
native runner (about 270 and 375 seconds respectively). It is an explicit
image-building capability; the canonical Java package retains the full image.
The corrected HarfBuzz callback is now included in that full installed package;
the refreshed `test-java` and full-profile `test-plantuml-runtime` suites pass.
Focused PlantUML class browser acceptance uses a compact build-only VFS; broader
full-image browser coverage remains open. Before the class render passed,
verbose tracing exposed a Wasm indirect-call type mismatch in
OpenJDK's HarfBuzz font manager: its no-op destroy callback was declared
`void(void)` but installed as a `void(void *)` callback. The WASTE patch
`0081-waste-harfbuzz-destroy-callback-abi.patch` corrects the signature. The
refreshed compact runtime emitted a complete `Café Book` SVG and exited zero.
The native and host SVGs parse as XML and include the same class/member labels;
their viewBoxes differ by two pixels in width and three in height. Visual
inspection shows the same single-class arrangement with that small font-metric
difference. The standalone offline `file://` browser class gate now also passes
with status zero, both labels present and no external runtime requests. The new
activity gate passes host/native/browser checks for label escaping and geometry;
broader font-fallback acceptance remains open.

The 2026-11-11 integrated compact-profile run verified that the Java VFS
installer removes files owned by the previous full image. That earlier
eight-module PlantUML runtime was 77 files and 78,984,813 package bytes. The
profile has since added `jdk.charsets` for EUC-JP and other charset providers;
the current nine-module package and standalone page pass the refreshed size
budget. The full Java suite passes against the compact tree, then both the Java
API and installed `plantuml -pipe -tsvg` path render the sequence fixture. The
canonical VFS is restored to its full Java profile after that acceptance run.

The initial `-pipe` attempt exposed that OpenJDK's Unix `handleAvailable()`
fell through to `lseek()` when `FIONREAD` was unavailable on a guest
non-seekable stream. Patch `0077-waste-nonseekable-available.patch` now reports
zero available bytes for that case, as allowed for this estimate, while
preserving regular-file sizing. Native `test-plantuml-runtime` and the actual
offline browser both pass sequence rendering through `-pipe`. The earlier
Smetana class probe did not pass; subsequent FORK support enables the
`ProcessBuilder` baseline below. Class and activity browser rendering pass;
broader Unicode font fallback and full subprocess support remain open. Before the
HarfBuzz callback patch, Graphviz-backed class rendering and an ASCII-only
Smetana class probe both failed to complete in five-minute native attempts.
The verbose trace identified the class-specific callback type mismatch; the
patched compact runtime now renders the Unicode class fixture natively. The
separate
`JavaProcessBuilderProbe.java`
now runs in installed `test-java`: it launches `/usr/bin/echo`, captures the
children's output through Java pipes, launches children concurrently, sends
input through `/usr/bin/cat`, waits for each process and checks exit status
zero. The focused `test-java-processes` target starts two 16-child echo waves
before collecting output and verifies every status and result; four Java
threads also launch children concurrently. It transfers and
compares 256 KiB through a `cat` child while a separate Java thread writes
stdin and the main thread drains stdout, passing beyond the pipe capacity
without deadlock. The same fixture separately verifies captured stderr and
nonzero exit status, then checks both graceful and forced termination of
sleeping children followed by reaping. The same complete probe passes in the
offline embedding browser from `file://`. Cancellation while Java blocks in
child wait also passes and the embedding recovers for a fresh Java run. Engine
teardown calls the process-kernel destructor, which terminates and reaps guest
children; an external host PID observer is not exposed by this runtime.
PlantUML `-testdot` now also succeeds through the installed Java and Graphviz
commands. `JavaGraphvizProcessProbe.java` sends a 512-node DOT graph over the
Java process stdin pipe, concurrently drains and validates SVG stdout and
verbose stderr, and checks child status zero under timed `waitFor`. The focused
`test-java-graphviz` gate passes with 151,778 SVG bytes and 88,391 stderr bytes.
The full PlantUML
class fixture now passes with Graphviz layout in the native runner and offline
browser; the native render takes 352.4 seconds, compared with under a second on
the host JDK. Reproducible targets and results are recorded in the Stage 9
acceptance list above.

The probe exposed two bootstrap problems. First, the configured OS string is
`WASTE`, so Java's `OperatingSystem` enum needs a case-insensitive mapping to
the POSIX/Linux Java personality; `0076-waste-linux-java-personality.patch`
now provides it. The incremental OpenJDK `jdk-image` target did not refresh
the existing JMOD/image after recompiling `java.base`. The normal image build
now refreshes `java.base-jmod` and `java.desktop-jmod`, then ages OpenJDK's
jlink execution marker before invoking `jdk-image`. A build after touching the
generated `OperatingSystem.class` produced a fresh `java.base.jmod` and JDK
image.

The startup abort was resolved by carrying the generated JNI exports through
the later `jdk-image` invocation. Before that change, the explicit launcher
build briefly produced the complete export set, but the image step relinked it with only
ten and omitted JNI functions. The missing `System.registerNatives` entry
triggered `ClassLoader.findNative` reentrantly during `BootLoader.<clinit>`;
diagnostic runs then exposed an unlinked `Class.desiredAssertionStatus()`
field read and the secondary null-Symbol underflow. The early-link experiment
was removed. The current rebuilt launcher retains all 877 exports, including
601 `Java_*` JNI entry points, and native acceptance verifies version,
classpath, manifest/resource JAR, file
I/O, threads/monitors and lambdas. GC/safepoints and broader Java compatibility
remain open. `make -C src/aux test-java-zero-bootstrap` also passes 92
assertions for HotSpot atomics, constructors/TLS and cross-thread publication;
that focused probe does not establish complete JVM or GC behavior.

PlantUML also needs an AWT font map because WASTE has no native Fontconfig
service. `zero/overlay/src/java.desktop/waste/data/fontconfig/fontconfig.properties`
now defines the logical font families; `package.py` installs its compiled
map as `fontconfig.Linux.properties` because Java reports `os.name=Linux` and
otherwise selects the native Fontconfig provider when only the generic map is
present. The VFS currently bundles the required Noto Sans, Serif and Mono
faces with their OFL license. The image build generated and packaged both
fontconfig files. Sequence, minimal class and activity SVG acceptance now
passes in both the native runner and the actual offline browser. Broader AWT
font fallback and Unicode coverage remain to be verified.

The offline Bash page has been rebuilt with the installed Java image. The
focused `--java-runtime` mode in `src/html-rt/test/offline-browser.cjs` runs
`/usr/bin/java -version` from the page's Bash session and checks the OpenJDK 21
Zero VM banner and exit status. It passed in Chromium against the actual
`file://` page, with no external runtime requests; the check also saved
`build/html-rt/offline-browser-check/bash-java.png`. Chromium must run outside
the sandbox here because Crashpad's `setsockopt` call is denied inside it.
Following the resource-limit, SDK/corpus packaging, and WAST runtime fixes,
`./start.sh --html-browser-full` now passes all 302 supported mounted tests
(`pass: 302, fail: 0, xfail: 0, xpass: 0, skip: 286`).

## Delivery order and reviewable changes

The table below records the original implementation dependency order. Use the
completion board and remaining checkpoints at the start of this document for
the current queue; do not restart these completed foundations.

| Change group | Depends on | Reviewable result |
| --- | --- | --- |
| Source/ABI/capability audit | Existing repository | Pinned inputs, real compiler probes, ownership and supported-capability contracts. |
| Thread-state refactor | Audit | Existing single-thread commands pass over the new initial-thread record. |
| Atomics and wait queues | Thread-state contract | Portable language checks and deterministic lost-wake tests pass. |
| Lifecycle, TLS and libc safety | Thread state and wait primitives | Real compiled pthread create/join with independent stacks/TLS/errno. |
| Synchronization and POSIX interactions | Lifecycle and libc safety | Mutex/condvar/once, cancellation, signals and fork/exec gates pass. |
| JNI/FFI bridge | ABI audit; thread-safe continuations | General guest call/callback probes pass, including blocking calls. |
| Zero OS port and minimal image | Thread runtime, FFI and required system capabilities | `java -version`, HelloWorld, real service threads and repeated GC pass. |
| Java compatibility and distribution | Minimal image | Installed class/JAR execution and standalone offline consumer pass. |
| Fonts, subprocesses and PlantUML | Java acceptance | Reviewed SVG output and layout integration pass offline. |

The first implementation milestone was the thread-state refactor with **no
single-thread behavior regression**. The next was two compiled pthreads sharing
a heap while retaining separate stacks/TLS/errno and surviving a blocking
call. Those foundations and the initial FFI, TLS and JVM memory/safepoint probes
are implemented; their current acceptance still depends on the applicable
regression gates.

Each group may require several scoped commits. Estimate remaining effort
from the remaining checkpoints, measured build/test times and resolved
dependencies, rather than from the 85/90 checklist ratio.
Implementation can continue autonomously within these
stages; the audit gates are technical prerequisites, not additional user
approval requirements.

## Verification and test ownership

| Boundary | Canonical fixtures and required evidence |
| --- | --- |
| Atomic Wasm semantics | Portable inputs in `src/vfs/root/test/engine-regressions/`; bounded malformed/invalid/unsupported cases and equivalent text/binary execution. |
| Compiler/pthread/kernel integration | C/C++ observers and authored WAST in `src/vfs/root/test/system/pthreads/`; host compilation/probes under `src/engine/test/` or `src/aux/libc/test/`. Assertions remain in WAST. |
| JNI/FFI and VM primitives | System observers/WAST under `src/vfs/root/test/system/java-runtime/`; private type/ownership/continuation probes under the owning engine/runtime test directories. |
| Java package | Java sources and WAST in `src/vfs/root/test/aux/java/`; package build/run helpers in `src/aux/java/test/`. Stage `.class`/JAR products under `build/`, then install test snapshots explicitly. |
| PlantUML package | Diagram inputs and WAST in `src/vfs/root/test/aux/plantuml/`; font/layout or process interactions use system fixtures when they cross package boundaries. |
| Host adapters and packaging | Focused worker tests under `src/html-rt/test/`, plus actual `file://` browser boot, cancellation, output retrieval and no external runtime requests. |
| Upstream conformance | Stage selected jtreg/Open POSIX tests and runners under `build/`; record revisions, licenses, original expectations, adaptations and explicit skips. Do not modify dependency checkouts. |

Required adversarial scheduling cases include unlock-before-wait races,
notify-before-wait, timeout/notify at one deadline, competing joins,
thread/key/lock address reuse, destruction with waiters, simultaneous readers
on one pipe, CPU-bound peers, constructor/TLS initialization races, and GC while
threads cross JNI. Inject clocks and scheduling points for reproducibility;
timing sleeps alone do not establish absence of a lost wake.

Test native C with warnings-as-errors, ASan and UBSan, then run the same guest
artifacts through the browser C runtime. Host ThreadSanitizer is not evidence
of guest race freedom when guest threads execute on one host thread. Retain
private identity, stale-handle, invalid-range, quota and allocation-failure
checks alongside observable WAST results.

At each relevant stage run existing continuation, process-group, descriptor,
mapping, non-local-control, direct-start and embedding acceptance gates.
Before Java release, also run native corpus, SDK/provider checks, installed
corpus audit, frontend packaging, `./start.sh --html-check` and actual offline
Bash/standalone-browser acceptance. Refresh tests with `vfs-tests-install`
explicitly. Keep result JSON/logs under `build/engine/logs/`, `build/aux/java/`
and the owning runtime's generated directories.

For shell/Python changes run `bash -n start.sh`, bytecode checks for changed
Python tools, and `git diff --check`. Check unchanged submodule contents,
incremental builds, install modes/imports and resource closure. This plan-only
change requires documentation checks, not execution of future test targets.

## Principal risks and resolving gates

| Risk | Resolution required before advancing |
| --- | --- |
| Shared image state leaks or duplicates across threads | Stage 1 identity/continuation probes; stage 3 linked-library/TLS tests. |
| Mutexes work in a toy example but libc corrupts under opcode preemption | Stage 3 allocator/stdio/initializer stress with forced interleavings and rollback. |
| Emscripten libffi conceals JS or dynamic-code dependencies | Stage 0 audit and stage 5 WASTE guest-only blocking/callback probe. |
| JVM relies on fault-driven safepoints or native stack assumptions | Stage 6 explicit polling, root visibility, stack and JNI safepoint tests. |
| Java bootstrap exceeds WASTE's real memory limits | Stage 0 footprint estimate; stage 8 measurements separating guest pages, stacks, decoded state, package copies and outer memory. |
| Full JDK modules/native dependencies make packaging too large | Target-built minimal images, measured module closure and separate Java package budgets. |
| PlantUML boots but text layout or dot integration is incomplete | Stage 9 real font/Unicode SVG and ProcessBuilder/Graphviz fixtures. |
| JVM startup succeeds only by ignoring missing capabilities | Import/provider audits plus service-thread, GC, synchronization and shutdown gates. |

## Research references

These are porting inputs, not claims that upstream binaries already work in
WASTE. Pin source revisions during stage 0 and keep implementation evidence
separate from upstream descriptions.

- [OpenJDK 21u build instructions](https://github.com/openjdk/jdk21u/blob/master/doc/building.md)
  describe Zero's libffi dependency and the build/boot-JDK requirements.
- [OpenJDK POSIX implementation](https://github.com/openjdk/jdk21u/blob/master/src/hotspot/os/posix/os_posix.cpp)
  is an audit input for synchronization, clocks and OS assumptions.
- [JavaBox](https://github.com/bmarti44/javabox) demonstrates an OpenJDK 21
  Zero/Emscripten port. Its pthread/SharedArrayBuffer hosting and static JNI
  integration are references; they do not meet WASTE's offline host contract.
- [libffi's Wasm implementation](https://github.com/libffi/libffi/blob/master/src/wasm/ffi.c)
  uses Emscripten JS/table/stack helpers. A Wasm support label does not make
  that backend suitable for WASTE's guest ABI without adaptation.
- [The Open Group pthread_create contract](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_create.html)
  and [condition-wait contract](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_cond_wait.html)
  provide requirements to trace against the chosen supported pthread profile.
- [PlantUML headless guidance](https://plantuml.com/faq),
  [Smetana](https://plantuml.com/smetana02) and
  [Graphviz integration](https://plantuml.com/graphviz-dot) guide application
  acceptance. The installed WASTE dot profile remains documented separately
  in [its package README](../src/aux/dot/README.md).
