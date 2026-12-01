# Guest message queues

System V queues are engine-owned sandbox objects, available through `sys/ipc.h`
and `sys/msg.h` in both guest libc profiles. POSIX named queue operations are
described below. [Asynchronous I/O](guest-aio.md) has its own engine-owned
request, result and cancellation contract.

`msgget` creates private queues or opens keys with `IPC_CREAT`/`IPC_EXCL`.
`msgctl` implements `IPC_STAT`, `IPC_SET` and `IPC_RMID`. Effective credentials
and supplementary groups control read/write access; the owner, creator or root
can change/remove a queue. Status includes creator/owner IDs, permissions,
message/byte counts, capacity, sender/receiver PIDs and real-time timestamps.
`ftok` derives its key from guest inode/device identity and the project byte.

`msgsnd` copies a positive wasm32 `long` type and the requested payload;
`msgrcv` selects FIFO, an exact type, or the lowest type at most the absolute
value of a negative selector. Equal types retain FIFO order. `MSG_NOERROR`
permits truncation; otherwise a short destination returns `E2BIG` and leaves
the message queued. Zero-length messages are real queue entries. Nonblocking
send returns `EAGAIN` when full; nonblocking receive returns `ENOMSG` when no
type matches. Unknown flags and unsupported control commands return `EINVAL`.

The explicit `waste_kernel.message_v1` ABI encodes the 88-byte status layout
in little endian and checks reserved arguments. The Wasm and host layouts are
independent; C11 and C++11 callers compile against the same guest records.
The import prepares every receive/status output page before consumption,
including copy-on-write allocation. Invalid/read-only output returns `EFAULT`;
allocation refusal returns `ENOMEM`. Neither consumes a message or publishes
partial output. All payload sizes and namespace allocation are bounded.

Blocking send owns a copied payload and queue reference; blocking receive owns
the queue reference and copied selector. Neither retains a guest pointer.
Space, matching messages, permission changes, removal and pending signals wake
the scheduler through its existing select-wait contract. A caught signal
returns `EINTR` even with `SA_RESTART`. Removal wakes existing waits with
`EIDRM`; later calls using that ID return `EINVAL`. Queue IDs never recycle,
so recreating a key cannot satisfy a wait on its removed predecessor.

Both operations check deferred cancellation at entry and after returning from
the import. An enabled cancellation racing an enrolled wait wins before any
send/receive effect; retiring the wait releases its queue and copied payload.
Disabled cancellation permits the operation to finish and remains pending for
subsequent delivery. Cleanup runs through the ordinary stack-preserving pthread
finalizer, followed by TLS/key destructors and canceled join publication.

Fork shares the sandbox IPC namespace, including names created after fork;
exec preserves it. A child receives no copied wait or send-buffer ownership.
Independent sandboxes have independent namespaces. Queues survive their
creating process and disappear on explicit removal or final sandbox release.
Each namespace admits 64 queues. A queue admits at most 256 messages and 8,192
bytes per message, with a default byte capacity of 16,384 and a maximum of
65,536. Non-root owners cannot increase byte capacity beyond the default.
Zero-length admission is also bounded by the configured byte capacity, so it
cannot bypass queue exhaustion. Exhausted queue/ID admission returns `ENOSPC`.

## POSIX named queues

`mqueue.h` provides `mq_open`, `mq_close`, `mq_unlink`, `mq_getattr`,
`mq_setattr`, `mq_send`, `mq_receive`, `mq_timedsend` and `mq_timedreceive` in
both libc profiles. `mq_notify` has an explicit compile-time unavailable
declaration: asynchronous queue notification remains unimplemented. It is not
a cancellation point and is not silently emulated by a successful stub.

Queue names start with `/` and contain no additional slash, with at most 255
bytes including the leading slash. Creation honors the guest umask; open
checks effective owner/group permissions. Root or the creator can unlink a
name. An unlinked object stays live through its existing descriptions and
waits; a new queue with the same name has an independent identity and data.
Names and open descriptions are scoped to the sandbox and shared by fork.
Fork copies each process's descriptor table while sharing the corresponding
description's `O_NONBLOCK` flag. Every queue descriptor closes on successful
exec or process exit. Ordinary `close`/`fcntl` and descriptor readiness APIs
do not operate on this separate integer-handle namespace.

Messages are delivered highest priority first, FIFO within a priority. The
priority range is 0–32,767; `sysconf(_SC_MQ_PRIO_MAX)` reports 32,768. A receiver
must offer at least the queue's configured message size even when the next
message is shorter; failure is `EMSGSIZE`, with no consumption. Senders cannot
exceed that size. An empty/full nonblocking queue returns `EAGAIN`. Zero-byte
messages consume a real message slot. A namespace bounds live named and
unlinked objects to 64; each process admits 64 descriptors. Queues admit 1–256
messages of 1–8,192 bytes each, defaulting to 10 messages of 8,192 bytes.
Attributes are fixed on creation except for the per-description `O_NONBLOCK`
flag. Opening an existing name ignores creation attributes.

Timed operations take an absolute realtime deadline, copied and converted to
the scheduler's monotonic clock at admission. Retries preserve that original
deadline. The runtime does not expose guest wall-clock adjustment. An expired
deadline returns `ETIMEDOUT` when the operation cannot proceed immediately;
available data/space may still complete immediately. Malformed timespecs
return `EINVAL`. A caught signal returns `EINTR`, including `SA_RESTART`
handlers. All four send/receive operations are deferred cancellation points;
disabled pending cancellation permits the transfer, while enabled cancellation
of an enrolled wait retires its interests before cleanup.

`waste_kernel.mqueue_v1` encodes a 32-byte `mq_attr` record, zeroing reserved
output. A parked operation pins its open description, so close/reuse of the
integer descriptor returns `EBADF` instead of touching the replacement. A
parked send also owns its copied bytes and priority. Receives prepare both
payload and optional priority output before consumption; refusing either span
leaves both outputs and the queued message unchanged. Child wait records own
no borrowed queue/payload interests. The ownership model follows the
[Linux man-pages description of POSIX queue descriptions and priorities](https://www.kernel.org/pub/linux/docs/man-pages/book/man-pages-6.10.pdf).

## System V acceptance

Canonical observations and WAST assertions live under
`src/vfs/root/test/system/java-runtime/system-v-message*`; host compilation is
owned by `src/engine/test/java-runtime/system-v-message.py`. Run:

```
make -C src/aux test-java-system-v-message
make -C src/aux test-java-system-v-message-browser
make -C src/cli-rt thread-lifecycle
make -C src/html-rt thread-lifecycle-browser
python3 src/engine/test/java-runtime/system-v-message.py \
  --build-dir build/aux/java/system-v-message-sanitize \
  --runner build/cli-rt/wasm-sanitize --run
```

The compiled public fixture has 49 legacy and 218 shared-v1 assertions (50/219
with the browser launcher). It covers queue selection, truncation, invalid
spans/flags, status, limits, fork/exec, blocked/entry cancellation, disabled
pending cancellation, wake/cancel races, caught signals and removal by a peer
process. Private lifecycle checks force actual enrollment, buffer mutation,
space/message wake followed by cancellation, permission-change wake, removed-ID
recreation and child wait exclusion. Allocation checks exhaust queue/payload
admission and single-/cross-page receive copy-on-write failures, requiring
successful retry and complete ownership recovery.

The 2026-11-28 unit passes native and ASan/UBSan public fixtures, 4,498 private
lifecycle checks in native sanitizers, Node Wasm and offline Chromium, and
8,953 allocation-failure checks. Current public compilation/results and source
and artifact fingerprints are in `build/aux/java/system-v-message/report.json`
and `build/aux/java/system-v-message-sanitize/report.json`. Browser acceptance
logs use `build/java-system-v-message-{legacy,shared}-{worker,chromium}.log`.
This establishes the System V subset above, not full IPC/POSIX conformance.

## POSIX wait acceptance

The canonical `posix-message.c/.wast` and `posix-message-legacy.wast` fixtures
use the same compiler/runner with `--posix`. Build and run with
`make -C src/aux test-java-posix-message` and
`test-java-posix-message-browser`. For sanitizer acceptance, pass
`--posix --build-dir build/aux/java/posix-message-sanitize --runner
build/cli-rt/wasm-sanitize --run` to the host compiler script.

The compiled fixture passes 49 legacy and 218 shared-v1 WAST assertions in
native and ASan/UBSan runners, and 50/219 with the production-worker/offline
Chromium launcher. It covers priority FIFO, size/access-mode errors, ignored
creation attributes on existing names, output refusal, nonblocking flags,
unlink/recreation isolation, shared fork flags, exec closure, descriptor limits,
absolute timeout, malformed timespecs, entry/blocked/raced cancellation,
disabled pending cancellation, cleanup and caught signals. Private native
ASan/UBSan, Node Wasm and offline Chromium gates pass 4,514 lifecycle checks;
the allocation gate passes 9,068 checks. It separately refuses each of two
open allocations, immediate/pending-send payloads and all four/six
single-/cross-page payload-and-priority preparation allocations, then requires
unchanged output/queue state, successful retry and complete allocation release.

Reports with current source/artifact fingerprints are under
`build/aux/java/{posix-message,posix-message-sanitize}/report.json`. The browser
Make targets preserve each profile's actual Chromium result beside its report
as `{legacy,shared}-chromium.json`, so running the other queue family does not
overwrite that evidence. `build/java-queues-browser-final.log` records the
composed current-provider queue browser run, and
`build/java-posix-message-native-acceptance-build.log` records private native
sanitizer and allocation gates. The installed corpus audit passes after
explicit refresh, and Java `-version` succeeds with the current provider.
The composed `build/aux/java/queue-acceptance-report.json` checks both queue
families' current source/artifact fingerprints, eight native/sanitizer cases,
four worker cases, four preserved Chromium cases and the matching private
runtime results. It records this bounded queue acceptance only; AIO, queue
notification, the complete cancellation inventory and resource acceptance are
outside that report.
