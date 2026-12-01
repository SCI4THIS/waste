# Shared libc scratch and process state

Shared-v1 uses the compiler TLS template for `strtok`'s cursor, the shared
`gmtime`/`localtime` result, numeric error/signal messages, `tgoto` output and
the pending `dlerror` flag. Legacy retains one scratch object per image.
Reentrant time functions write directly to caller storage and do not borrow
the non-reentrant result. Calls in one thread can still replace its scratch;
these functions are not async-signal-safe.

`dlerror` consumes only the calling thread's pending error. Successful loader
calls do not discard an earlier error; invalid NULL close records an error.
Messages remain generic. Per-thread error state does not establish safe
concurrent DSO initialization, automatic finalization/unload or module lifetime.
See [the loader error contract](https://man7.org/linux/man-pages/man3/dlerror.3.html).

## Fixed locale and domain ownership

Locale names, month names and the public `lconv` record are static read-only
data, with no first-use allocation or partial publication. CODESET returns
`UTF-8`. The supported locale remains fixed `C.UTF-8`; `C`, `POSIX`, `C.utf8`
and empty requests are compatibility aliases. Unknown names fail, invalid
categories fail with EINVAL, and queries never change the locale. `uselocale`
and locale-object/timezone facilities remain compatibility facades.
Public locale/langinfo declarations have C linkage for C++ consumers.

The gettext facade still returns source messages rather than loading catalogs.
`textdomain` maintains a process-wide selection, defaulting to `messages`.
Names are copied and interned, so returned pointers survive later selections.
Empty selection resets the default. Candidate allocation/free happens outside
a normal mutex plus short engine mutation scope; known names need no allocation.
Failure leaves the selection unchanged. Private heap bootstrap drops old
ownership. Unique historical selections retain guest heap until image teardown.

## Calendar conversion

The existing UTC-only profile now uses a bounded Gregorian conversion. Split
the date into 400-year eras, then take at most 399 year steps. All representable
`time_t` inputs either produce a complete `tm` or fail with EOVERFLOW when the
year cannot fit the public signed-int field. Overflow leaves caller storage
unchanged. Negative epochs, Gregorian century/leap rules and normalized
month/day/hour/minute/second inputs work in both profiles. `mktime` publishes
normalization only after checking the result; valid epoch -1 preserves errno.
NULL required pointers fail with EFAULT as a guest extension.
Caller-owned results and overflow follow the
[reentrant conversion contract](https://man7.org/linux/man-pages/man3/localtime.3p.html).
Timezone databases, DST and the remaining strftime/locale repertoire are not
implemented by this state audit.

`ctime`/`asctime` now share a date-string scratch buffer per thread in shared-v1,
with one buffer per image in legacy. The `_r` variants format through a local
candidate and publish only on success, preserving caller storage on error.
They retain the conventional newline and accept years 0 through 9999;
unrepresentable text fails with EOVERFLOW, invalid date fields with EINVAL,
and NULL required pointers with EFAULT. Integer year arithmetic cannot overflow
before validation. See the [date-string interfaces](https://man.openbsd.org/ctime.3)
for the conventional interfaces and buffer layout; WASTE's bounded year/error
policy is explicit rather than a claim about every platform's extensions.

`strftime` and `wcsftime` share the fixed-locale subset `%Y`, `%m`, `%d`, `%e`,
`%H`, `%M`, `%S`, `%a`, `%b`/`%h`, `%%`, `%Z` and `%z`. Zone output is `UTC` and
`+0000`. The `-` padding modifier is supported; alternate-locale `E`/`O`
conversions and the rest of the repertoire remain unavailable. Wide literal
characters retain their full value. Capacity counts bytes for narrow output
and wchar elements for wide output, including room for the terminator.
Insufficient capacity or unsupported syntax returns zero, with no writes past
capacity; zero capacity writes nothing. Invalid indexed date fields fail with
EINVAL instead of indexing before a month/weekday table. `%Y` handles the full
signed-int `tm_year` range without overflowing its addition to 1900.

`wcstombs`/`wcsrtombs` use the fixed UTF-8 execution encoding. They copy only
complete encoded characters and report invalid scalar values with EILSEQ.
Restartable partial conversion advances to the first unconverted wide element;
completion sets the source pointer to NULL only when its terminator fits.
Length queries ignore capacity and leave the source pointer unchanged. Zero
destination capacity does not read a wide element. Successful conversion
preserves errno and uses no shared conversion state. `MB_CUR_MAX` and the
authored `limits.h` wrapper's `MB_LEN_MAX` both report four; the compiler support
snapshot remains untouched. Stateful encodings remain unavailable.

`sys/times.h` exposes the guest `tms` layout, but CPU accounting remains
unavailable: `times` and `sysconf(_SC_CLK_TCK)` return -1/ENOSYS and do not alter
output. Wall/deadline clocks are not substituted for process execution time.
This lets optional VM statistics detect the missing capability explicitly.

## Randomness and temporary files

`rand`/`srand` retain a deterministic non-cryptographic stream, initially seeded
as with `srand(1)`. Shared-v1 uses atomic compare/exchange for complete stream
transitions, keeping one serializable process stream across all threads.
Seed zero retains the compatibility alias to seed one. These semantics do not
claim a complete POSIX random-number profile; see
[rand requirements](https://man7.org/linux/man-pages/man3/rand.3p.html).

`arc4random` now obtains all four bytes through `getentropy`, independently of
the rand seed. It preserves errno on success and terminates the guest with
SIGABRT if secure entropy fails; no result value is reserved for failure in
[the arc4random interface](https://man.openbsd.org/arc4random.3).
`getentropy` retries EINTR and rejects a zero-byte read as EIO.
The public session callback returns zero or negative guest errno, while the
internal POSIX adapter returns a byte count. The adapter translates between
those contracts and rejects invalid positive service statuses as EIO.

Temporary-name allocation uses an atomic process counter in shared-v1.
`mkstemp` still relies on engine-owned O_EXCL creation and collision retries;
names are predictable, and `mktemp` remains a compatibility helper.

## Verification and remaining work

`make -C src/aux test-java-libc-state` installs both provider profiles and
runs 130 compiled C/C++ assertions with four workers. The gate observes TLS
pointer separation, state across sleeps, pending error isolation, `_r` storage,
calendar reference cases/overflow, domain copy/reuse/exhaustion rollback,
128 serialized random draws and distinct temporary files with intact data.
Legacy adds 26 calendar/state, three locale and two entropy/message assertions.
Canonical expectations live in WAST; compiled fixtures capture observations.

`make -C src/aux test-java-zero-calendar` adds 117 compiled C++ assertions and
18 direct legacy-provider assertions. They cover complete date strings,
thread-local pointer separation, `_r` scratch independence, overflow/canaries,
narrow/wide zone output, Unicode literals, extended years, UTF-8 byte boundaries,
restart/length-query ownership and explicit CPU-accounting errors. The browser
scenario runs the same inputs and adds the launcher check (136 total).
Use `--java-zero-calendar=build/aux/java/zero/calendar-probes` in the standalone
direct/worker/offline consumers for 460-byte native output parity.

The native `java-entropy-probe` gate uses the public C API under ASan/UBSan.
The raw Wasm ABI helper runs in Node and an actual Chromium Blob worker.
They inject absent, failed and invalid entropy, retry an interruption and run
successful sessions after guest aborts. Use
`--java-libc-state=build/aux/java/libc-state-probes` with offline browser gates,
or the space-separated form with `embedding.mjs`, for 512-byte native parity.

Identity/account records, loader initialization/lifetime, atfork repair,
deferred cancellation and the rest of pthread/C++ runtime remain open. This
does not establish full C/POSIX libc conformance or JVM/PlantUML execution.
