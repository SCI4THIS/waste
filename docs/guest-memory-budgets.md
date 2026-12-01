# Guest resident-memory budget snapshots

`waste_get_memory_budget` in `<waste/memory.h>` reports the current session's
engine-accounted resident-memory budget in 64 KiB pages. The version-1 record
contains a version, flags, and unsigned 64-bit limit, current usage and peak.
The `WASTE_MEMORY_BUDGET_ACCOUNTED` flag means all three counts are available.
When it is clear, the runtime has no attached resident budget and returns zero
for all three counts; those zeroes mean unknown, not unused or unlimited
physical RAM. This describes aggregate retained resident guest pages for the
session, including other processes and COW pages. It is not a host RAM query,
a per-process address-space limit, a guarantee that future allocations will
succeed, or an accounting of decoded engine data and host storage.

The versioned `waste_kernel.memory_budget_v1` import checks its output size,
prepares the complete destination and then takes a nonblocking snapshot. A
fresh or copy-on-write destination page is therefore included in the reported
usage. Invalid or unwritable output fails without changing destination bytes;
allocation failure returns ENOMEM. The wrapper preserves errno on success.
Threads and forked processes in one session see the same aggregate accounting;
the peak and limit belong to the session. No host pointer or host memory
statistics cross the interface.

Both guest libc profiles export the function. Native CLI and normal offline
Bash sessions now enforce a default limit of 32,768 resident pages (2 GiB),
which can be overridden for native commands with `--max-memory-pages N` and
for browser worker messages with `executionLimits.maxMemoryPages`. The browser
setter and native parser accept 1 through 32,768 pages; zero in the worker
message restores the default. This quota caps accounted resident guest pages,
not total host/browser memory or sparse guest address-space reservations, and
does not guarantee backing storage will be available. Standalone sessions can
still choose their own limit. Internal sessions without an attached budget
continue to report unknown accounting. HotSpot's WASTE memory adapter reports
the enforced session limit and remaining quota to its memory-sizing code and
fails initialization if accounting is absent or inconsistent. This gives the
JVM a bounded effective memory view, not a host physical-memory measurement.
Remaining address-space/stack accounting and full JVM/GC integration are open.

`test-java-zero-budget` compiles and runs the public API against native Bash.
The canonical `engine-regressions/memory-budget.wast` checks the import type
and range errors. Native ASan/UBSan and browser C lifecycle tests exercise
accounted and unaccounted snapshots, output allocation, ENOMEM and full-width
counts. `node src/html-rt/test/memory-budget-probe.mjs` checks real 128- and
256-page limited sessions through direct and Node-worker hosts after building
`embedding-package`. The offline Bash and standalone Blob-worker probes use
the same compiled guest executable.
