# Java stdio/pipe handoff

The overall goal remains `docs/active-java.md`. Current work is **K2: coherent
fork snapshots during guest libc I/O**, for Java/pthread support in WASTE's
WebAssembly runtime. The tests exercise modeled guest processes, pipes, FILE
buffers, cancellation and descriptor errors.

## Problem and proposed repair

A guest read can advance its descriptor and fill a FILE buffer before libc
publishes the returned length. If another guest thread forks in that interval,
the child loses the prefetched bytes. The original forced reproducer confirmed
this: the child got EOF instead of `a` and `b`, while the parent read correctly.

The unfinished repair adds `waste_kernel.io_result_v1`: a checked completion
receipt published in the same engine call as the descriptor effect. Each FILE
owns a journal. Child repair commits completed vanished-peer operations and
discards unfinished ones; it preserves the surviving caller's continuation.
Blocking I/O must not hold fork admission or a mutation scope.

## Current state and completion status

- Main changes: `src/engine/guest_posix.c`,
  `src/aux/libc/stdio-streams.c`,
  `src/vfs/usr/include/waste/abi/io.h`,
  `src/cli-rt/test/thread-failures.c`,
  `src/engine/test/thread-lifecycle.c`,
  `src/engine/test/io-result-fixture.h`,
  `src/engine/test/java-runtime/fork-import-policy.json`, and
  `src/aux/java/java.mk`.
- Compiled probes: `src/vfs/root/test/system/java-runtime/stdio-io-fork.c`
  and `.wast`; runner:
  `src/engine/test/java-runtime/stdio-io-fork-schedules.py` (paused modes 7 and 9
  fixed to yield after `state_leave()` rather than inside the libc mutation
  scope).
- **Completed**:
  - `test-java-stdio-io-fork` passes all 10 schedules (220 assertions) natively
    and under ASan/UBSan (`build/aux/java/stdio-io-fork-sanitize/report.json`),
    and passes 221 checks (with launcher) in the Node worker and offline
    Chromium against `build/html-rt/bash.html`; the unrepaired control fails all
    six completed peer-fork schedules.
  - `make -C src/cli-rt thread-lifecycle` passes `thread-lifecycle-sanitize`
    (4,465 checks, including `io_result_v1` negative-FD `EBADF`) and
    `thread-failures-sanitize` (8,867 checks, including single- and cross-page
    `io_result_v1` COW and buffer allocation-refusal sweeps for read, write,
    and seek).
  - `thread-lifecycle-probe` / `thread-lifecycle-browser` pass 4,465 checks in
    browser Wasm and offline Chromium (`embedding.html`).
  - `test-java-stdio-fork`, `test-java-stdio-publication-fork` (native,
    ASan/UBSan, worker, and offline Chromium), `stdio-probes`, `libc` and
    `system-libc` under `wasm-sanitize`, and `java-fork-inventory-audit` (61 C
    sources, 99 variables, 102 host imports) all pass.
- Remaining K2 work (`docs/java-fork-audit.md`) stays open for counter/temp-file
  schedules and the remaining registry-transition review.
