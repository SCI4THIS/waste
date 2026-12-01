# Checked guest-memory reads and Zero error support

`waste_probe_read32(source, output)` inspects one four-byte word in the calling
module's guest memory. Readable address zero, unaligned addresses and unsigned
wasm32 pointers above 2 GiB are accepted. It returns zero and preserves errno on
success, or -1 with EFAULT/ENOMEM and unchanged destination bytes on failure.
The API is available in both libc profiles through `<waste/memory.h>`.

The typed `waste_kernel.probe_read32_v1(i32, i32) -> i32` import returns zero or
negative errno. It reads into engine-owned temporary bytes, prepares the whole
destination, then copies. Overlap is valid. An invalid source never prepares
or changes the output; allocation failure while preparing a page-crossing
destination cannot publish half a word. COW preparation may retain new backing
metadata after failure, but the destination bytes and fork peers are preserved.
Permissions, stack guards and retained file-mapping access checks apply.

This is a bounded, nonblocking import, usable during synchronous callbacks and
libc mutation scopes. It exposes no host or foreign-process memory and has no
global probe state. A failed inspection does not deliver a signal, rewind an
instruction or resume an evaluator fault. The existing file-mapping extent and
truncation policy still applies; this API does not broaden mmap conformance.

## OpenJDK integration

The WASTE SafeFetch implementation uses this checked-read boundary instead of
Zero's POSIX sigsetjmp/SIGSEGV recovery implementation. It preserves the calling
thread's errno on both success and fallback. SafeFetch32 and SafeFetchN use
the actual four-byte int/pointer representation and retain all bits. No TLS key,
native register context or temporary signal disposition is needed.

The private `WasteErrorSignals` core installs ordinary one-argument handlers
for SEGV, BUS, ILL, FPE and TRAP. It preserves the caller's mask and errno,
temporarily masks those signals during installation, and rolls back earlier
dispositions on installation failure. Installation is serialized by VM startup
or the VM's existing first-error reporting selection; it is not a public
concurrent handler-registration API. A 64-bit guest pthread identity selects
the reporter for a directed SIGILL notification; a missing/dead target returns
ESRCH. It never addresses a host thread.

`vmError_waste.cpp` supplies the actual VM error-reporting entrypoints. Its
signal callback supplies the real signal number and absent native PC/context
to VMError. Initial and secondary error handlers share that entry. Native CDS
fault diagnostics are excluded by the selected feature profile. The adapter
compiles with configured HotSpot flags and is included in the full archive;
running VMError itself still requires the linked JVM and target image.

Evaluator faults remain separate from ordinary signals. An explicitly raised
signal can enter a callback and exit with a guest status. A raw invalid memory
access retains its evaluator trap; installing an ordinary signal handler does
not convert it into POSIX fault recovery. Automatic evaluator-fault-to-VM
diagnostics and real Java crash-report acceptance remain open.

The native CLI result JSON now adds `outcome` and `diagnostic`, keeping the
existing shell-compatible numeric status and legacy `exited` field. In
particular, both an evaluator trap and an explicit exit may have status 127;
the new outcome distinguishes them. Public session/standalone APIs retain
their existing trapped, exited, signaled, failed, timeout and cancellation
categories. Host timeout/cancellation do not become guest fatal signals.

## Verification

`make -C src/aux test-java-zero-errors` compiles the VM-facing error and signal
objects and links the actual SafeFetch/error-signal core into a C++ observer.
Native ASan/UBSan Bash passes 100 shared and 18 legacy assertions. The production
worker and actual offline Chromium pass 119 with the launcher. Checks include
zero/unaligned/overlapping reads, upper-half and page-crossing addresses,
protected/unmapped/truncated-file reads, failed destinations, concurrent errno,
handler masks, SafeFetch fallback inside actual signal callbacks and acknowledged
notification of a blocked reporter.

Select `--java-zero-errors=build/aux/java/zero/errors-probes` in
`embedding.mjs`, `embedding-browser.cjs` and `offline-browser.cjs`. Native,
standalone direct, Node worker and offline Blob worker compare 392 shared and
64 legacy observation bytes. Separate real executions retain an unmapped-memory
trap versus an explicit exit 127, a signal-callback exit of 70, parked timeout, cancellation and
subsequent session reuse. The native report records compatible trap status 127
with outcome `trapped` and its original diagnostic.

The private lifecycle suite passes 3,285 checks in both C runtimes. Native
allocation injection passes 2,866 checks, including both single-page and all
four cross-page COW preparation failure points with unchanged bytes and retry.
Fifteen canonical checked-read assertions also exercise the raw import and
reject wrong parameter/result types. Evidence is under
`build/engine/logs/java-errors-*` and `errors-probes/report.json`.

The complete HotSpot archive now builds (533 objects after the
[thread adapter](guest-thread-metadata.md) and Zero copy/pause primitives). The real
JNI_CreateJavaVM/DestroyJavaVM link probe remains a separate gate: archive
creation does not prove that platform definitions, the C++ runtime, native
libraries or a matching Java image exist. The full objective remains in
[the Java plan](active-java.md).
