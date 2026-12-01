# Guest thread stack metadata

Shared-v1 guests can call `waste_get_thread_info(tid, &info)` from
`<waste/thread.h>`. Zero selects the calling thread; other IDs select a live
thread in the same process. Identities retain all 64 bits, including
`UINT64_MAX`. This API exposes the engine-owned guest C stack, guard and sampled
compiler stack pointer. It exposes no native host stack or register context.

The returned `struct waste_thread_info` has this wasm32 layout:

| Byte offset | Field | Meaning |
| --- | --- | --- |
| 0 | `version` | 1 |
| 4 | `flags` | CURRENT=1 for the caller, INITIAL=2 for this executable image's initial thread |
| 8 | `tid` | Full 64-bit process-local thread identity |
| 16 | `stack_low` | Inclusive bottom of the usable C stack |
| 20 | `stack_high` | Exclusive top of the usable C stack |
| 24 | `guard_low` | Bottom of the adjacent lower guard range |
| 28 | `guard_bytes` | Page-rounded guard size; may be zero |
| 32 | `stack_pointer` | Live compiler-global sample, or a dormant peer's saved pointer |
| 36 | `reserved` | Zero |

The stack excludes guard and TLS storage. Bounds describe the actual rounded
arena, so they can exceed the requested pthread stack size. A pointer sample
can equal `stack_high` before a thread enters its C routine. Peers can execute
after a query returns; the result is a snapshot, not a stack lifetime lease.
Callers must synchronize peer use and lifetime separately. Metadata remains
available during finalization and disappears when the thread becomes terminal,
even if join has not consumed its return value. Joining the last sibling drops
scheduler graph enrollment but preserves the initial thread's owned arena and
live root stack export. Fork retains only its calling thread and arena.

Success returns zero and preserves errno. Failure returns -1 with errno and
unchanged output bytes. Errors include ESRCH for dead/unknown IDs, ENOSYS for
an untracked arena, EFAULT for invalid or protected output, and ENOMEM for
output backing preparation failure. The engine prepares the complete 40-byte
destination before writing, including across page/COW boundaries. The wire
service permits unaligned destinations. Legacy public declarations are
unavailable; bypassing that declaration and invoking the raw service in a
legacy context returns ENOSYS.

The raw ABI is `waste_kernel.thread_info_v1(i64, i32, i32) -> i32`, with an
exact output size of 40 and zero/negative errno results. It writes ten explicit
little-endian words, including low/high TID halves. It allocates no query
metadata, never yields and is usable during synchronous callbacks and libc
mutation scopes. It validates the actual application memory/control context.

## HotSpot integration

`threads_waste.cpp` uses this query for the actual `os::current_stack_base`,
`current_stack_size` and `current_stack_pointer` methods. These preserve errno
and return absent/zero information if an arena cannot be queried. The pointer
sample includes the query's own guest call frame. Guest PID and pthread ID
methods use the process kernel and the full pthread identity.

The adapter also implements main/attached-thread records, detached pthread
creation, the existing HotSpot monitor handshake from ALLOCATED through
INITIALIZED to RUNNABLE, and restoring the caller's signal mask on detach.
An initialization failure publishes ZOMBIE under the monitor before the parent
cleans up; the child stops using the record before publication permits deletion.
The adapter never accesses a Thread after `call_run`, which can delete it.
Guard/TLS pages are additional to the requested C stack. The initial stack
policy follows 32-bit Zero's 64 KiB base minima and 512 KiB default (2 MiB for
compiler threads); shared HotSpot initialization must still add/alignment-check
its guard/shadow zones and configured flags. Actual JVM bootstrap and measured
Java heap/thread defaults remain required.

The target identity patch retains 64-bit IDs through common HotSpot logging,
tty ownership, error-report selection, compiler log records and memory-map
diagnostics. WASTE uses zero as its absent-ID sentinel; `UINT64_MAX` remains a
valid kernel identity. Native pointer-sized arithmetic keeps its original
width. Other platforms retain their existing identity type and sentinel.

## Verification and remaining work

`make -C src/aux test-java-zero-threads` compiles the real HotSpot adapter and
links its stack/PID/TID methods into the observer. Native ASan/UBSan Bash passes
106 shared and four legacy assertions. Production worker and actual offline
Chromium pass 111 including the launcher. Direct standalone, Node worker and
offline Blob worker compare 416 shared and eight legacy observation bytes.
Select `--java-zero-threads=build/aux/java/zero/threads-probes` in the embedding
and offline browser consumers.

The observer covers distinct requested/rounded stacks, zero/nonzero guards,
TLS exclusion, blocked peers, caller errno, stale IDs, failed/unaligned output,
post-join metadata and fork. Private native/browser lifecycle suites pass
3,332 checks, including high-bit and final `UINT64_MAX` identities, live/saved
pointers, finalization and post-enrollment queries. Native allocation injection
passes 2,966 checks, including all two single-page and four cross-page metadata
output COW allocation failures with unchanged bytes, peer preservation and
retry. Five canonical raw ABI assertions reject wrong types and an unsupported
context. Logs use `build/engine/logs/java-thread-info-*`.

The complete archive contains 531 Wasm objects; the actual JNI executable link
still has 64 unresolved definitions. The HotSpot thread creation/attach/detach
methods compile and participate in that call graph, but their execution remains
unverified until a linked VM and target image exist. This does not complete
pthread conformance, late DSO TLS enrollment, Java safepoint/root/GC integration,
VM error reporting or offline PlantUML acceptance. See [the Java plan](active-java.md).
