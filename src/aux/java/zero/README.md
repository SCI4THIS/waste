# WASTE OpenJDK Zero target

This is an unfinished port of the pinned JDK 21u source. Configure, the
compiler/bootstrap gate and the complete 545-object HotSpot archive build pass.
`java-zero-image` builds a statically linked Java launcher and the matching
target JDK module image. `java-runtime-package` stages its runtime-only files;
`install-java` publishes `/usr/bin/java` and `/usr/lib/jvm/waste-openjdk-21`
through the VFS installer with shared-v1 libc. The native WASTE runner passes
`java -version`, a classpath main, a manifest-main JAR, compressed-JAR resource
loading, `java.nio.file` read/write/delete, a four-thread start/join plus
synchronized-monitor probe, and an invokedynamic lambda/stream probe. The entry-point fix routes method-handle
intrinsics through their generated Zero interpreter entries.
Broader Java compatibility, browser execution and PlantUML acceptance remain
open.

```sh
make -C src/aux java-zero-source
make -C src/aux java-zero-configure
make -C src/aux test-java-zero-bootstrap WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-signals WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-calendar WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-system WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-file WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-lookup WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-tasks WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-memory WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-spawn WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-errors WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-threads WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-primitives WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-frame WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-os-files WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-os-library WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-cxx-abi WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-cxx-guard WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-environ WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-temp WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-cpu WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-budget WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-os-init WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-os-init2 WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-jvm-path WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-zero-java-home WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux java-zero-hotspot
make -C src/aux java-zero-link-probe
make -C src/aux java-zero-image
make -C src/aux java-runtime-package
make -C src/aux install-java
make -C src/aux test-java WASM_RUNNER=../../build/cli-rt/wasm
```

`java-zero-hotspot` now succeeds with 545 target Wasm objects.
`java-zero-link-probe` audits every archive member against the actual upstream
archive command and links a real JNI_CreateJavaVM/DestroyJavaVM call graph.
Its current report lists 21 unresolved target OS, Zero-primitive and C++ runtime
symbols under `zero/link-probe`; it returns nonzero while linking is incomplete.
The production launcher has a separate static link: it directly references
the three JNI invocation entry points, includes Java base and JDWP static
archives plus `libffi`, and builds to about 3.1 MiB. `java-zero-image` also
produces the matching JDK 21 module image. Neither build demonstrates that the
guest can start the VM or execute Java code.
The selected [Java image discovery contract](../../../../docs/guest-java-image.md)
is implemented and used by the installed runtime package.
The [local-static guard implementation](../../../../docs/guest-cxx-guards.md)
is included in this archive and has a compiled guest regression.
Default/named symbol lookup has a separate
[compiled acceptance gate](../../../../docs/guest-dynamic-lookup.md);
two guest callers released from one barrier also verify stable shared `dlopen`
handles, reference-counted close, stale-handle rejection and reload. Loader
initialization and teardown now have resumable transactions, with direct and
dependency constructor waits covered by the real Java JNI gates. The lookup
gate additionally covers breadth-first named dependency scopes, diamond
lifetime, data relocation, fork isolation and reload in both libc profiles:
726 canonical assertions, with base 656 shared and 400 legacy observation bytes,
two 320-byte global-promotion companions, two 256-byte global-order companions
and two 316-byte relocation companions.
These cover transitive promotion,
deferred visibility during fresh initialization, constructor self-reopen, failed
loads, retained providers and direct forked-child reload.
Global group order is checked against native ELF built from the same provider
sources, including conflicting exports and previously global/local providers.
Data/function GOT bindings now exclude unrelated local modules, search ordered
globals before the consumer's retained dependency graph and retain actual data
and code owners. Native reference cases cover root/default-visible self binding,
provider-close lifetime, promotion, fork and breadth-first diamond selection.
Whole-group staging and parent/later-sibling bindings remain open.
Broader concurrent transactions, relocation interposition and failure recovery
remain open.
The [live-task-limit gate](../../../../docs/guest-resource-limits.md#live-task-limits)
checks actual fork/pthread admission, real-UID accounting and exec inheritance;
it does not complete the remaining address-space or stack resource classes.
It is a porting entry, not a passing JVM gate. Native
fault/error reporting, remaining OS hooks and JVM safepoint acceptance remain open.

The input checkout remains read-only. `build.py` archives its pinned tracked
tree into `build/aux/java/zero/source`, restores package-managed inputs before
applying exact patches, and copies authored overlays there. Removed managed
inputs are restored or removed on refresh. Patches compose in a temporary
tree before publication; unchanged files retain their modification times.
Configure outputs go under
`zero/config`; compiler wrappers and CRT objects go under `zero/toolchain`.
Configured compiler commands use content-addressed profile directories there.
Their identities include the driver, flags, tools, CRTs, provider and all
explicit SDK/C++ headers. OpenJDK's compiler-command dependency checks therefore
rebuild objects when a wrapper's implicit ABI changes, including headers passed
with `-isystem`. CRT caching also tracks compiler-generated header dependencies.
This staging is separate from the existing pristine `build/aux/java/source`
export. These build steps download nothing.

Prerequisites are the audited boot JDK, Clang/LLVM tools, installed shared-v1
libc, private `java-ffi`, and guest C++ runtime from `clang-cxx`. The launcher
links the staged `libc++.a` and `libc++abi.a`; build them with `clang-cxx`
before requesting the Java image. The image step reports a clear error if
either archive is missing.
`WASTE_JAVA_BOOT_JDK` selects a JDK home; `JAVA_ZERO_CXX` and
`JAVA_ZERO_JOBS` select compiler and parallelism.

| Selection | Current profile |
| --- | --- |
| Target | `wasm32-unknown-waste`, 32-bit little endian; HotSpot CPU `zero` |
| Guest ABI | Shared-v1 memory, native Wasm TLS, atomics, shared CRT/libc, `_FILE_OFFSET_BITS=64`; explicit guest headers and no default host libraries |
| JVM features | `jni-check serialgc static-build zero` |
| Disabled optional features | C1/C2, other collectors, JVMCI/JVMTI/JFR, CDS, management and serviceability |
| Foreign-function API | `--disable-fallback-linker`; JNI retains private scalar libffi |
| Native formats | `.so.wasm`; native ELF address/symbol decoding unavailable |
| Platform libraries | Bundled JDK libraries; X11, CUPS, ALSA and fontconfig unavailable |

The source date comes from the pinned commit; the version option is `waste`.
Configure caching observes profile, compiler, provider and guest-header inputs.
An unchanged repeat preserves configuration and CRT objects. Required
VM/service/reference-handler startup still needs actual JVM acceptance.

The Clang driver checks linked function imports against actual provider types
and the SDK's reviewed runtime signatures. Its undefined-symbol allowlist
comes from those capabilities. Absent capabilities, incompatible libc types
and incompatible runtime types fail the link/probe.
C++ uses Clang's hosted entry-name convention with explicit guest headers and
no default libraries. `cxx-main.c` connects its two-argument entry to the shared
CRT; the no-argument main's strong compiler wrapper takes precedence.

`probe.mk` consumes upstream HotSpot's configured flag/feature Makefiles. It
builds real `Atomic` calls with constructors, TLS, narrow/word/pointer/64-bit
operations, signed wrap boundaries and pthread publication. Both C++ main forms
run canonical `system/java-runtime/zero-bootstrap.wast`: 46 assertions each.
The generated `zero/probes/zero-bootstrap-browser.json` stages those same bytes
for 93 checks including the launcher:

```sh
node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html build/aux/java/zero/probes/zero-bootstrap-browser.json
node src/html-rt/test/offline-browser.cjs --java-zero-bootstrap=build/aux/java/zero/probes
```

The ordinary signal adapter uses one-argument guest handlers, bounded atomic
pending counters and an unnamed process-private semaphore. Every occurrence
owns a wake token. Initialization precedes handler installation and preserves
early notifications. `-Xrs` preserves caller dispositions/masks; normal startup
installs SIGQUIT and ignores only a default SIGPIPE. Thread masks retain all
128 bits and save the caller mask for detach. An idle dispatcher blocks,
retries unrelated caught interruptions and receives a separate exit event.
The VM wrapper enters `ThreadBlockInVM`/`OSThreadWaitState` while waiting;
compilation alone does not establish its safepoint/root behavior.

`test-java-zero-signals` compiles the real VM wrapper and links the same queue
implementation into an observer executable. Its 102 canonical WAST assertions
cover configuration, masks, errno, repeated/counting notifications, four
concurrent producers, `sigwait` ownership and real directed-signal wakeups.
Native idle-timeout evidence and artifact hashes are under
`zero/signal-probes`. Browser Bash adds the launcher check. Standalone direct,
worker and actual offline Blob-worker consumers check timeout, cancellation,
then successful reuse with native output parity:

```sh
node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html build/aux/java/zero/signal-probes/zero-signals-browser.json
node src/html-rt/test/offline-browser.cjs --java-zero-signals=build/aux/java/zero/signal-probes
node src/html-rt/test/embedding.mjs --java-zero-signals=build/aux/java/zero/signal-probes
node src/html-rt/test/embedding-browser.cjs --java-zero-signals=build/aux/java/zero/signal-probes
```

Native register-context handlers and asynchronous JFR sampler suspension are
excluded. JFR remains disabled; its crash-protection construction API is not
exposed. General lock/allocation assertions can query that no sampler crash
scope exists. This does not disable ordinary Java safepoints or handshakes.
The startup pause-file delay uses guest `nanosleep`, without a fake poll API.

Calendar printing uses the guest libc's declared fixed-UTC profile, retaining
the existing 36-byte `tm` ABI. The diagnostic path uses `ctime_r` and handles a
missing realtime clock or unrepresentable date without reading an uninitialized
timestamp. Public libc now supplies bounded date strings, narrow/wide zone
formatting and UTF-8 conversion. CPU accounting remains an explicit
`times`/`_SC_CLK_TCK` ENOSYS capability, which HotSpot's optional time-statistics
path can detect. This is not a CPU-time implementation.

`test-java-zero-calendar` checks 117 compiled C++ assertions over actual public
headers/shared-v1 libc and 18 direct legacy-provider assertions. Browser C,
production Bash and actual offline Chromium run the same 136-check scenario;
standalone direct/worker/offline consumers compare all 460 native output bytes:

```sh
node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html build/aux/java/zero/calendar-probes/zero-calendar-browser.json
node src/html-rt/test/offline-browser.cjs --java-zero-calendar=build/aux/java/zero/calendar-probes
node src/html-rt/test/embedding.mjs --java-zero-calendar=build/aux/java/zero/calendar-probes
node src/html-rt/test/embedding-browser.cjs --java-zero-calendar=build/aux/java/zero/calendar-probes
```

The gate checks date-string errno/ownership, concurrent TLS separation,
overflow/invalid fields, capacity boundaries, full-width wide literals,
UTF-8 restart/length-query state, matching encoding bounds and unavailable CPU
statistics. Evidence is under `zero/calendar-probes` and
`build/engine/logs/java-zero-calendar-*`.

`uname` now exposes the guest OS identity and a protected copy of the configured
image-local hostname through a public 1280-byte record. No host kernel release
or CPU name is copied. HotSpot checks a failed identity query before reading
its result; its boot-history diagnostic explicitly reports unavailable instead
of using host `utmpx` or treating VM elapsed time as OS uptime. These diagnostic
paths still require actual JVM acceptance.

`test-java-zero-system` checks 69 compiled C++ and 11 direct legacy assertions
over ABI offsets, initialized fields, hostname ownership, boundary/error
behavior and concurrent snapshots. Browser C/worker/offline Bash pass the same
scenario with the launcher (81 checks). Standalone direct/worker/offline
consumers match all 268 native observation bytes:

```sh
node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html build/aux/java/zero/system-probes/zero-system-browser.json
node src/html-rt/test/offline-browser.cjs --java-zero-system=build/aux/java/zero/system-probes
node src/html-rt/test/embedding.mjs --java-zero-system=build/aux/java/zero/system-probes
node src/html-rt/test/embedding-browser.cjs --java-zero-system=build/aux/java/zero/system-probes
```

The calendar/system/yield/file/lookup/tasks/memory/spawn probes share a host runner but retain separate canonical
WAST expectations and reports. `system-probes/report.json` records the current
artifact/profile fingerprints. The full HotSpot compile now accepts public
`PATH_MAX`, its required 64-bit `off_t`, `pread` and `posix_fallocate`.
It also accepts `MAP_NORESERVE`, `RLIMIT_NPROC` and `RTLD_DEFAULT` after their
respective capability gates. Fresh-image `posix_spawn`/`posix_spawnp` now pass
compiled acceptance in both libc profiles; see [guest spawn](../../../../docs/guest-spawn.md).
The WASTE error adapter and checked-read SafeFetch backend now compile in the
complete archive. The remaining executable-link definitions are recorded by
`java-zero-link-probe`; archive creation does not establish a JVM or image.

`test-java-zero-memory` compiles the HotSpot memory bridge and runs the same
authored POSIX backend with VM flags, plus a legacy public-ABI observer. Its
236 canonical assertions cover sparse upper-half addresses, a 2.5-GiB
reservation without linear growth, alignment, zero-fill after uncommit, fork
isolation, coherent file views, EOF boundaries, backing retirement, transactional
private/shared file/anonymous replacement, protected engine stacks and errors.
Browser C, the production worker and actual offline Chromium add the launcher
(237). Standalone consumers match 832 shared and 96 legacy observation bytes;
use `--java-zero-memory=build/aux/java/zero/memory-probes`. Reports include the
compiled VM bridge object. See [guest virtual memory](../../../../docs/guest-virtual-memory.md)
for demand-backing limits, the requested-address shared-file hook and
`test-java-file-heap` / `test-java-command-file-heap-browser` acceptance.
`test-java-mapped-buffers` and `test-java-command-mapped-buffers-browser`
exercise real Java NIO offsets, shared/private/readonly coherence, force/load,
file extension, errors and closed/unlinked lifetime. Resource classes remain open. The selected [fatal-failure/reuse
profile](../../../../docs/guest-java-failures.md) has separate native/browser
acceptance.

The [large-file profile](../../../../docs/guest-file-offsets.md) retains narrow
installed exports and selects separate wide interfaces. `test-java-zero-file`
passes 130 C++ and 26 legacy C WAST assertions, including wide cursors, checked
overflow, positional transfers, full 8-KiB I/O with bounded scratch, stream
buffer positions, record locks, real backing allocation and concurrent access.
Browser Bash adds the launcher assertion (157). Standalone consumers compare
512 shared-profile and 96 legacy observation bytes with native output.
`test-libc-largefile-abi` checks eight offset/memory/include-order combinations.
The portable `positional-io.wast` regression separately checks 35 buffer,
arithmetic and import-signature boundaries. `PATH_MAX` is the public 256-byte
guest pathname bound, with an engine compile-time agreement check.

```sh
make -C src/aux test-libc-largefile-abi test-java-zero-file
node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html build/aux/java/zero/file-probes/zero-file-browser.json
node src/html-rt/test/offline-browser.cjs --java-zero-file=build/aux/java/zero/file-probes
node src/html-rt/test/embedding.mjs --java-zero-file=build/aux/java/zero/file-probes
node src/html-rt/test/embedding-browser.cjs --java-zero-file=build/aux/java/zero/file-probes
```

Public `sched_yield` now uses the engine-owned cooperative scheduler in both
libc profiles. It keeps the caller runnable and returns through an ordinary
pump boundary without a clock or kernel wait. Synchronous signal handlers
receive `-1/ENOSYS`; successful calls preserve errno. The compiled C++ probe
exchanges data among three threads, checks a directed signal/`siglongjmp`
across the linked libc, and yields again after recovery. Its actual legacy
C companion verifies the same public wrapper and handler boundary. Canonical
WAST owns all 49 expectations; the browser scenario adds its launcher (50).
Standalone consumers compare 144 shared-profile and 36 legacy observation
bytes, then verify timeout/cancellation and reuse after an endless yield loop.
See [the scheduling contract](../../../../docs/guest-threads.md#cooperative-yielding).

```sh
make -C src/aux test-java-zero-yield
node src/html-rt/test/guest-session/browser.cjs build/html-rt/waste-wast.wasm src/vfs build/aux/java/zero/yield-probes/zero-yield-browser.json
node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html build/aux/java/zero/yield-probes/zero-yield-browser.json
node src/html-rt/test/offline-browser.cjs --java-zero-yield=build/aux/java/zero/yield-probes
node src/html-rt/test/embedding.mjs --java-zero-yield=build/aux/java/zero/yield-probes
node src/html-rt/test/embedding-browser.cjs --java-zero-yield=build/aux/java/zero/yield-probes
```

`test-java-zero-errors` compiles the VM error/signal bridge and executes the
actual SafeFetch and ordinary error-signal core. It passes 118 native
assertions and 119 in production browser Bash, with 392 shared and 64 legacy
bytes matching the standalone consumers. Separate executions preserve evaluator
traps, signal-callback exit 70, timeout, cancellation and session reuse.
See [checked memory reads and error support](../../../../docs/guest-memory-probes.md)
for the API and remaining evaluator-fault/JVM reporting boundary. Select
`--java-zero-errors=build/aux/java/zero/errors-probes` in the offline and
standalone consumers. The report also hashes both VM-facing objects.

The overlays derive from the pinned OpenJDK BSD/Zero files with their original
Oracle/Red Hat copyright and GPLv2 notices retained: OS globals, OS-thread
metadata, OS inline policy, Zero globals, Java-thread frame anchors, atomics,
ordering, prefetch hints and the empty OS/CPU inline header. Patched upstream
files retain their notices. No Emscripten port code is included. `sources.json`
pins the complete corresponding upstream tree.

WASTE atomics/fences use SC Wasm instructions. Zero frame glue retains explicit
frames without native PC/register contexts. Guest address zero is readable, so
Java null checks must be explicit. Engine C-stack guards remain active; they
cannot serve as recoverable JVM yellow/red pages. Stack arenas are already
committed; native allocator/RSS trimming is unavailable.

Remaining work includes actual JVM acceptance of thread launch/attach/detach
through the remaining interfaces, VM signal/handshake and fork lifecycle
integration and VM fault/resource integration,
Zero stack-overflow/safepoint/root acceptance, the threaded C++
runtime, matching native libraries/classes and launcher. The bootstrap does
not establish those boundaries.

[Guest thread metadata](../../../../docs/guest-thread-metadata.md) documents the new shared-v1 query, actual
HotSpot stack/identity acceptance, full-width common IDs and remaining VM
thread lifecycle verification.

The [Zero primitive gate](../../../../docs/active-java.md#atomic-zero-copy-and-cooperative-pause)
checks element-atomic overlap and cooperative pause; JVM execution remains open.

The second-phase startup probe (`test-java-zero-os-init2`) passes 72 WAST
assertions against the actual `bootstrap2_waste.o`. Link-time resource syscall
wrappers inject query/set/verification errors and false-success limit values;
normal calls still reach guest libc. The disabled-limit and recovery cases
verify that optional bypass and subsequent initialization remain usable.
Standalone and browser consumers accept `--java-zero-os-init2` with
`build/aux/java/zero` and compare 264 observation bytes plus the normal exit
cleanup marker. See [resource limits](../../../../docs/guest-resource-limits.md).
