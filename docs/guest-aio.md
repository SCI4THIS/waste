# Guest asynchronous I/O

Both libc profiles provide `aio_read`, `aio_write`, `aio_fsync`, `aio_error`,
`aio_return`, `aio_cancel`, `aio_suspend` and `lio_listio`. Requests live in the
engine kernel, independently of the submitting thread and any suspended
evaluator. Submission returns after admission; the process scheduler services
ready requests on later turns. Polling and waiting also service requests.
There is no host thread pool, browser-specific I/O implementation or Asyncify.

Regular files use the copied explicit offset and leave the descriptor cursor
unchanged. Append-mode writes append when serviced. Pipes use their real
buffer/readiness state and ignore the offset; empty reads and full writes can
remain pending while other processes/threads execute. `/dev/null` is supported.
Terminal, external-stream and other unavailable device operations return
`EOPNOTSUPP` at admission. `aio_fsync` accepts `O_SYNC`/`O_DSYNC`, waits for earlier
queued writes to the same regular file, then completes against the in-memory
mount's synchronous commit semantics. It does not claim external persistence.

Each process admits 64 requests, including completed results awaiting collection,
with at most 1 MiB per transfer. Exhausted request/storage admission returns
`EAGAIN`; an oversized transfer returns `EINVAL`. Priority adjustment is
unsupported: `aio_reqprio` must be zero and `_SC_AIO_PRIO_DELTA_MAX` reports zero.
`_SC_AIO_MAX` and `_SC_AIO_LISTIO_MAX` both report 64. These limits do not claim
the complete POSIX asynchronous-I/O option.

The caller zero-initializes `struct aiocb` and sets `SIGEV_NONE`. Standalone
request and list completion notifications using `SIGEV_SIGNAL`/`SIGEV_THREAD`
return `EOPNOTSUPP` before admission. List entries' individual notification
fields are ignored, as required for `lio_listio`; a null list event means no
notification. These notification capabilities remain explicit API-audit work.
`LIO_NOP` and null entries are ignored. `LIO_NOWAIT` submits without a pthread
cancellation point; `LIO_WAIT` waits for every accepted request. Partial
submission failure returns `EIO` and leaves already admitted requests owned by
the process for ordinary polling/cancellation/collection.

## Ownership and result publication

Each request retains its actual file description and a pipe endpoint interest
where applicable. Closing/reusing the fd cannot redirect an outstanding request
to the replacement. Metadata and write payloads are copied before publication.
Read requests retain integer output addresses in the submitting process's
primary C memory. They retain no borrowed guest pointer, evaluator frame,
callback code or peer stack. The application keeps its control block and read
buffer alive until completion and collection.

The pump prepares every read-output page before consuming pipe bytes or
copying file data. Invalid/read-only output completes with `EFAULT`; output
allocation refusal completes with `ENOMEM`. Both preserve the original pipe
bytes and output contents. The completed result is collected once; a new
request may then reuse the control block and retry the transfer.

Completion publishes output before its error/result status and releases
transfer storage and description/endpoint pins. `aio_error` reports
`EINPROGRESS`, zero, or the asynchronous error number. `aio_return` collects the
byte count/zero, or `-1` with the operation's errno; a second collection returns
`EINVAL`. A pending result cannot be collected. Queued requests are cancelable:
`aio_cancel` reports `AIO_CANCELED` or `AIO_ALLDONE`; canceled results report
`ECANCELED`. The single-worker engine does not expose an interruptible transfer
in progress within a host call, so it has no observable `AIO_NOTCANCELED` window.

`aio_suspend` copies and deduplicates selection into retained request interests.
It waits for any completion; null entries are ignored and an empty selection
returns immediately. `LIO_WAIT` retains all selected requests. A concurrent
`aio_return` followed by reuse of the same control-block address cannot change
an enrolled wait's original identity. A timeout is relative to the monotonic
clock and is copied once, with saturating arithmetic. Retries do not reread the
list or restart its deadline. Timeout returns `EAGAIN`; a caught signal returns
`EINTR`, including `SA_RESTART` handlers.

Both `aio_suspend` and `lio_listio(LIO_WAIT)` check deferred cancellation before
submission/wait and on return. Enabled pending cancellation wins a raced wait
completion; disabled requests remain pending. Cancellation retires only the
thread's copied wait interests. It does not cancel or collect the underlying
I/O; cleanup may do that explicitly, or another thread may await its result.
The usual stack-preserving cleanup, TLS/key destruction and canceled join
publication follow through the existing pthread finalizer.

Fork inherits neither request registry entries nor wait references. The parent
continues its original I/O against its private output memory; the child sees
`EINVAL` for a parent's control-block key. Failed exec preserves requests.
Successful exec, process exit and kernel destruction discard every outstanding
request and release pins/storage without later output into a replacement image.
This includes pending I/O whose ordinary descriptor has already closed.

## ABI and verification

`waste_kernel.aio_v1` has five i32 parameters and an i32 result. Its 64-byte
control block and 32-byte sigevent are explicitly decoded, independently of
host structures. The public offset union preserves one record layout for both
`off_t` widths. With `_FILE_OFFSET_BITS=64`, read/write/list declarations select
the `aio_read64`, `aio_write64` and `lio_listio64` provider entries; the operation
flag selects a full signed i64 offset. The default entries sign-extend the low
i32 offset and ignore its padding word. Query, cancellation, fsync and return
use the common layout. C11 and C++11 compile against both offset profiles.

Canonical observations/assertions are under
`src/vfs/root/test/system/java-runtime/aio*`. Run:

```
make -C src/aux test-java-aio
make -C src/aux test-java-aio-browser
make -C src/cli-rt thread-lifecycle applications-sanitize
make -C src/html-rt thread-lifecycle-browser
python3 src/engine/test/java-runtime/system-v-message.py --aio \
  --build-dir build/aux/java/aio-sanitize \
  --runner build/cli-rt/wasm-sanitize --run
```

Add `--offset32` and select `build/aux/java/aio-offset32-sanitize` for the other
offset profile. The common host compiler retains commands, canonical results,
and source/provider/executable/runner fingerprints in each `report.json`.
Browser gates preserve separate `{legacy,shared}-chromium.json` results under
both `aio/` and `aio-offset32/`.

The compiled fixture covers positional reads/writes, fsync ordering, large and
negative offsets, duplicate/collected keys, unsupported notification/priority,
invalid spans, limits, timeout, signals, cancellation, descriptor reuse,
fork exclusion and rejected/successful exec. Private tests force enrollment,
timeout retention, completion/cancel races, pinned-result reuse, copied writes,
and discard of a closed pending endpoint. Allocation sweeps refuse both read
admission points, all three write admission points, fsync admission and every
single-/cross-page read-output preparation allocation; each requires ownership
recovery and an unchanged-source successful retry.

The 2026-11-28 acceptance report is
`build/aux/java/aio-acceptance-report.json`: eight native/sanitizer, four
production-worker and four offline Chromium cases, including both libc and
offset profiles. Each profile passes 51 legacy and 178 shared-v1 canonical
assertions (52/179 with the browser launcher). Private native ASan/UBSan, Node
Wasm and offline Chromium match 4,531 lifecycle checks; allocation sweeps pass
9,182 checks. The report verifies current source/artifact identity and records
successful installed Java startup, the refreshed corpus audit and the
64-source/99-variable/105-import fork inventory. It does not establish complete
cancellation, notification or resource-limit acceptance.

The wait/result model is traced to the
[Linux man-pages AIO interface](https://man7.org/linux/man-pages/man3/aio_suspend.3.html),
[submission semantics](https://man7.org/linux/man-pages/man3/aio_read.3.html) and
[cancellation contract](https://man7.org/linux/man-pages/man3/aio_cancel.3.html).
The bounded guest subset above remains distinct from full POSIX certification.
