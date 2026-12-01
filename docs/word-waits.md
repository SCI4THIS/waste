# Engine word wait ABI v1

`waste_wait_word` and `waste_wake_word` in
[`waste/wait.h`](../src/vfs/usr/include/waste/wait.h) expose a synchronization
primitive for guest libc. They share the interpreter's bounded per-thread
wait queue and scheduler with Wasm wait/notify. They do not enable pthread
creation, supply mutex ownership or establish POSIX cancellation.

The shared libc wrappers call these exact scalar Wasm imports:

| Import in `waste_kernel` | Parameters | Result |
| --- | --- | --- |
| `wait_word_v1` | i32 word address, i32 expected bits, i32 clock selector, i64 absolute deadline bits | i32 result/error |
| `wake_word_v1` | i32 word address, i32 unsigned maximum count | i32 selected count/error |

Both runtimes reject incompatible import signatures during loading. Addresses
are wasm32 guest offsets, never host pointers. Deadline bits are unsigned
nanoseconds. Selectors in `waste/abi/wait.h` are independent of host and POSIX
clock IDs: 0 means no deadline and requires a zero deadline argument, 1 means
absolute monotonic time and 2 means absolute realtime. Other selectors fail.

The four-byte-aligned word must be readable in the caller's memory. Both
shared and unshared Wasm memory types are supported; strict Wasm memory import
matching remains unchanged. Comparison and waiter publication form one
non-interleaved engine action. A waiter retains copied memory/address, expected
bits, clock and deadline, without borrowing a pointer to guest bytes or
retaining a page reference that would change copy-on-write behavior.

| Return | Meaning |
| --- | --- |
| 0 from wait | A notification selected this wait. Recheck the caller's predicate. |
| Nonnegative from wake | Number selected, bounded by the unsigned requested count. No lock ownership is transferred. |
| `-EAGAIN` | Word differs from the expected bits before registration. |
| `-ETIMEDOUT` | The selected clock reached the absolute deadline. |
| `-EINTR` | An eligible signal interrupted the wait; its handler runs before the import returns. |
| `-EFAULT` | Missing/inaccessible memory, or the registered mapping was invalidated. |
| `-EINVAL` | Misalignment, invalid clock selector or nonzero deadline with selector 0. |
| `-ENOSYS` | Missing clock/scheduler capability, or a blocking call from a synchronous callback. |
| `-EBUSY` | An internal retry conflicts with the thread's existing wait identity or operation. |

These are negative error numbers, with no `errno` update. Resource failure,
process termination and host session cancellation retain distinct execution
statuses instead of becoming an ordinary wait return.

A fresh call validates its selector/alignment and memory, compares the word,
then checks its deadline before considering signals. A committed notification,
timeout or mapping invalidation is consumed once on retry, without comparing
the changed word again. Notification expires overdue waiters before counting
them. Signal readiness does not consume a process signal while another
evaluator is selected: the resumed import claims interruption before handler
delivery and releases its queue record. `SA_RESTART` does not restart this
primitive. A mutex/condition implementation owns its predicate loop and must
retain the original absolute deadline across retries.

Each deadline retains its clock domain. The scheduler derives relative host
timer delays from the currently sampled clock, including realtime movement
on later service; it does not permanently translate realtime to monotonic
time. No clock-setting interface is provided. Removing a required callback
completes a pending libc wait with `-ENOSYS`. Synchronous callbacks may observe
immediate mismatch/expiry, but cannot block or consume an outer completion.

Notifications match memory/offset or explicit shared-page backing/offset and
can wake libc or Wasm waiters. Selection order is not a FIFO guarantee.
Wasm notify on an unshared memory still returns zero as its language contract
requires. Unmap, backing replacement, lost read access, exec and teardown
invalidate/release old interests before reuse. Recreating bytes at the same
address cannot revive an old wait. With no runnable context or external wait
source, all-indefinite waits produce the scheduler deadlock diagnostic.
Active-wait checkpoints remain explicitly unsupported.

Deferred pthread cancellation is a higher-level contract: this primitive is
not a POSIX cancellation point and does not run cleanup handlers/destructors.
The later pthread layer must arrange wakeup, pending-request checks and any
required lock reacquisition before cancellation.

Portable assertions live in `src/vfs/root/test/system/word-waits/word-waits.wast`.
Its browser contract uses an injected clock and explicit timer resume; the
actual offline Chromium gate runs the same contract. Private C lifecycle
checks cover peers, signals, realtime adjustments and mapping reuse in both
runtimes. `make -C src/aux test-java-abi` adds the compiled public-wrapper probe
and canonical `word-wait-runtime.wast`; its `word-wait-browser.json` runs the
same guest bytes through the production worker.
