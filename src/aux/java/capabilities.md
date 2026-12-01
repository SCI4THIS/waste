# Java stage-0 source and capability audit

Updated 2026-12-01 for the revisions in `sources.json` and the implemented
shared-v1 ABI. All implementation stages have closure evidence in the
[implementation plan](../../../docs/active-java.md); whole-artifact final
acceptance is recorded in that plan. `java-audit` rechecks pins, host tools and VFS
footprint without downloading sources. Current ABI/resource checks also run
through `guest-sdk-check` and the compiled C/C++ acceptance matrix.

The matrix records each capability's owning contract. Historical compiler and
footprint observations below are measurements at their stated milestones.
The plan's completion board owns the remaining final acceptance work.

## Source and build inputs

| Input | Pinned revision | Use |
| --- | --- | --- |
| OpenJDK 21u | `ccb06ed8ec75927d88ff859a9198a7ea72f698b6` | Zero, launcher, target class libraries and native Java support. |
| libffi | `d02afc25e8ea3aac9e78e227748e1fd7c9f14c82` | Public/common FFI machinery; existing Wasm backend is Emscripten-specific. |
| PlantUML | `a6420f610eb8362d758becd66607c7f8d40e3edc` | Later rendering workload, independently of the core Java package. |
| Expat | `38efb4fcaa0215a03b506f0e1e66055a27b7a35e` | Statically linked into `dot` for HTML-like labels; entropy comes from WASTE libc `getrandom`, with DTD/general-entity expansion disabled. |

The pinned JDK's `make/conf/version-numbers.conf` explicitly accepts boot JDK
majors 20 and 21. Use host JDK 21 for both bootstrap tools and image-generation
work; target classes/native module contents must still match the pinned source.
The first local audit found Clang 23.1.3 and repository fallback LLD 23.1.4,
with no host Java, javac or jlink. Host JDK 21 was subsequently installed and
passes the corrected tool audit, including `jlink --version`. Distribution
PATH symlinks are resolved to one JDK home before inspecting its tools.
`java-audit` checks the current host again instead of assuming these
observations remain true.

OpenJDK already contains zlib, FreeType, HarfBuzz, PNG, JPEG and LCMS sources.
Start with the pinned bundled copies when their modules are required, retaining
their notices and patches. The presence of their sources does not establish
that they compile or execute against the guest SDK. Fonts themselves remain
separate packaged resources.

## Capability matrix

| Capability and upstream evidence | Current WASTE boundary | Owner and resolving gate |
| --- | --- | --- |
| `ffi_prep_cif` and scalar `ffi_type_*` in `src/hotspot/cpu/zero/interpreterRT_zero.cpp` | Private pinned scalar libffi profile builds through `java-ffi`. Unsupported ABI/type categories fail preparation explicitly. | Stage 5, compiled `test-java-scalar` checks real Wasm signatures and mixed/unaligned storage. Installed closure is checked by `java-runtime-audit` (283 imports and 867 required static JDK exports). |
| `ffi_call` in `src/hotspot/cpu/zero/zeroInterpreter_zero.cpp` | Versioned `call_scalar_v1` copies scalar arguments, retains code and resumes real guest calls across blocking callbacks. | Stage 5, compiled concurrent/fork/exit/mapping probes; Java anchors and GC are verified by the selected Zero/Serial-GC profile; see [safepoints](../../../docs/guest-java-safepoints.md). See [scalar calls](../../../docs/guest-scalar-calls.md). |
| FFI closures | No direct use found in the audited Zero interpreter/signature-handler directories. | Stage 5, audit all selected native archives before requiring closures. JNI callbacks still need correct typed calls, thread state and lifetimes. |
| Emscripten Wasm FFI backend in `libffi/src/wasm/ffi.c` | Depends on `EM_JS`, heap views, JS table lookup and stack helpers. | Stage 5 uses the repository-owned guest-only scalar adapter; the Emscripten file is excluded. |
| `pthread_create`, join/detach and stack attributes in HotSpot POSIX/Linux code | Shared-v1 public lifecycle, stack/guard/detach attributes, guarded arenas, typed CRT entry and per-module TLS pass compiled C/C++ probes. Java `Thread.start`/join and service-thread startup also pass. Opt-in `WASTE_STACK_METRICS=1` captures sampled Java stack depths during startup and PlantUML rendering. | Stage 3, externally supplied stacks remain unavailable. Engine-owned stack metadata has the [thread metadata gate](../../../docs/guest-thread-metadata.md). |
| `pthread_mutex_*`, `pthread_cond_*`, clock attributes in `src/hotspot/os/posix/os_posix.cpp` | Shared-v1 mutexes and process-private conditions use versioned word waits, atomic queue/unlock publication and realtime/monotonic deadlines. Compiled C/C++ and forced-schedule probes pass. | Stages 3–4: [cancellation audit](../../../docs/java-cancellation-audit.md) and [fork inventory](../../../docs/java-fork-audit.md). Unselected APIs retain their documented capability errors. |
| POSIX semaphores in `src/hotspot/os/posix/semaphore_posix.cpp` | Shared-v1 unnamed process-private semaphores provide token publication, deadlines, signal-handler posting and real idle parking; compiled and forced schedules pass. | Stage 4 cancellation and committed-token handoff are audited; named/process-shared semaphores remain unavailable. |
| Shared libc allocation during JVM execution | Shared malloc/free/realloc/aligned allocation use a bootstrapped static mutex and per-thread engine mutation scopes. Compiled C/C++ heap stress and private forced-pump/signal/interrupt/process probes pass. | Stage 3 allocator/fork ownership is covered by the [fork inventory](../../../docs/java-fork-audit.md); the loader has its [requirement audit](../../../docs/java-loader-audit.md). This is the selected ABI, not full POSIX conformance. |
| `os::flockfile`/`funlockfile` in HotSpot POSIX and `LogFileStreamOutput` | Shared-v1 recursive stream locks span complete calls and blocking I/O; pure updates use mutation scopes and global flush pins registry snapshots. Compiled C/C++ records, shared lines, flush/close and pipe-backpressure probes pass. | Stages 3–4 formatter cleanup, stream publication and fork repair are covered by the cancellation/fork audits. Eager output remains the supported profile. |
| TLS keys and compiler `THREAD_LOCAL` (`__thread`) in HotSpot runtime/global definitions | Native templates, per-module contexts and automatic main/secondary-thread initialization pass probes. Shared-v1 errno and key values use compiler TLS; 128 live keys and four resumable destructor passes retain captured callbacks through concurrent deletion. Compiler C++ TLS destructors have retained code/home DSO ownership and normal-exit ordering. Cleanup macros share a bounded process registry and precede TLS/keys through stack-preserving v2 finalization. | Stages 3–4 cancellation and transactional late-loaded TLS are covered by the cancellation and loader audits, including rollback and allocation failure. |
| C11 atomics and HotSpot `Atomic` platform implementations | The WASTE Zero target uses SC Wasm builtins at 1/2/4/8 bytes. Its compiled upstream-API probe checks narrow operations, signed wrap, pointers and cross-thread publication in both runtimes; Java probes also verify volatile and `AtomicInteger` publication. | The selected Zero GC/handshake and JNI-root profile is verified; see docs/guest-java-safepoints.md. See [the target profile](zero/README.md). |
| Native C stack and `ZeroStack` in `src/hotspot/cpu/zero/stack_zero.hpp` | Checked C stack aliases and per-module TLS bases switch with evaluator contexts; actual C/C++ frames run on an engine-owned candidate arena with guards and bounds checks. | Stages 1/3/6, public compiled-thread startup, stack attributes and separate Zero Java stack/root accounting. |
| Native-call state transitions and last-Java-frame anchor in `zeroInterpreter_zero.cpp` | The Zero target uses its JavaFrameAnchor/ZeroFrame and scoped JNI argument handles. A constrained-heap probe now retains 576 native-created arrays across three concurrent Java/native/Java/native/Java call chains and collection: block-spanning local/global roots survive, weak globals clear, and strong referents clear after release. Native, ASan/UBSan, command API and offline Chromium pass. | The selected Zero/Serial-GC safepoint profile now passes source audit, nine explicit null checks, recoverable stack overflow, native-state collection and nested JNI exception paths in native, sanitizers, checked JNI, command API and offline Chromium. See docs/guest-java-safepoints.md. |
| Safepoint checks in `src/hotspot/share/interpreter/zero/bytecodeInterpreter.cpp` | Explicit Zero safepoint/handshake polls, Java null checks and recoverable stack checks replace host fault-driven assumptions. | Stage 6: [safepoint/root audit](../../../docs/guest-java-safepoints.md), constrained-heap GC and concurrent nested JNI handle tests. |
| mmap reserve/protect/commit assumptions in `src/hotspot/os/posix/os_posix.cpp` | Sparse unsigned-wasm32 reservations, no-reserve demand backing and transactional private/shared anonymous and file fixed replacement have native/browser coverage. Incoming backing, region/file fragments and virtual-table growth are prepared before one commit; allocation refusal preserves old bytes, permissions, pointers, extents and interests. Inode-owned shared backing keeps descriptor I/O, snapshots and mappings coherent across fork, truncate/regrowth and unlink/close. Empty/beyond-EOF mappings retain their valid prefix/partial page, with structured SIGBUS on whole absent pages; writeback excludes non-file tails, and child faults are reapable by a continuing parent. Allocation refusal and lifetime charges are checked separately. The actual aligned Zero reserve/commit/uncommit/protect/release and shared file-map backend runs compiled probes, including failed replacement preserving old bytes. The matching JVM runs AllocateHeapAt with GC pressure and retained roots, and Java NIO offset/shared/private/readonly mappings, force/load, file extension, errors and close/unlink lifetime. | Stage 6 resource classes follow [guest resource limits](../../../docs/guest-resource-limits.md); large pages are explicitly unavailable. The selected [fatal-failure/reuse profile](../../../docs/guest-java-failures.md) passes its native/browser audit. See [guest virtual memory](../../../docs/guest-virtual-memory.md). |
| SafeFetch and VM error support | Typed four-byte engine-checked reads and actual Zero SafeFetch pass both memory profiles. A one-argument ordinary error-signal core and VM adapter replace native siginfo/ucontext assumptions. Functional, COW-failure and terminal-outcome probes pass native/browser/standalone gates. | Stage 6 actual JNI fatal errors, evaluator faults, stack/null handling and subsequent Java reuse have [containment acceptance](../../../docs/guest-java-failures.md). See [memory probes](../../../docs/guest-memory-probes.md). |
| Java signals, stack checks and thread suspension | Shared-v1 pthread_sigmask/pthread_kill/sigwait use separate directed/process pending sets and per-thread masks/waits. Compiled handler identity, CPU-bound delivery, fork/fatal/exec state have a dedicated gate. Dispositions and alarm remain process-owned. | Stages 4/6: cancellation, resumable handler waits and explicit JVM polling/anchors have their cancellation, signal and safepoint gates. See [thread signals](../../../docs/guest-thread-signals.md). |
| HotSpot Signal Dispatcher and `PosixSignals` | WASTE's private Zero adapter queues ordinary one-argument handlers with bounded atomic counters and semaphore wakes. Compiled native/browser probes cover masks, repeated notifications, directed wakeups and `-Xrs`; standalone consumers cover timeout/cancellation/reuse. The safepoint-aware VM wrapper compiles. | Stage 6 JVM service-thread startup, safepoint/root integration, fork ownership and VM failure reporting have native/browser acceptance. No native register context or asynchronous JFR sampler is exposed. See [Zero signal probes](zero/README.md). |
| Native library resolution and JNI registration | Guest dlopen/dlsym use exact table types; default published-process lookup and reference-counted dlopen(NULL) have compiled coverage. Data addresses relocate; metadata excludes hidden and unsupported TLS addresses. Callbacks, function imports and captured GOT.func addresses retain code. Exported hooks run after owner publication; hook failure retains code and faults the image. Statically linked JDK libraries resolve through the export table and `System.loadLibrary` accepts the reviewed built-in names. A standalone guest `.so.wasm` with an exported JNI method loads through `System.load` and is called successfully by Java in the native runner, command API and offline Chromium. Named handles now search retained dynamic dependencies breadth-first, including local providers and diamond lifetimes. Both libc profiles have compiled native/sanitizer and offline-browser coverage. Global reopen atomically promotes retained groups; fresh loads defer visibility until initialization, and failed unpublished parents preserve existing local providers. Constructor self-reopen and child unload/reload are covered. Real Java resolves JNI methods exported solely by an imported provider. Direct/dependency constructor waits and yielding teardown use engine-owned resumable transactions. | Stages 4/5/7 lookup/interposition, transactions, interrupted teardown, DSO CRT and late TLS close under the [loader requirement audit](../../../docs/java-loader-audit.md). |
| Clocks, entropy and OS identity | Clock/entropy providers and guest uname exist. Uname reports WASTE/wasm32 plus a protected image-local hostname snapshot; compiled/native/browser probes cover boundaries and concurrent replacement. It exposes no host kernel/CPU or boot history. | Stage 6 OS/resource probes and real JVM startup are verified. Report one execution worker without pretending one live thread. See [guest identity](../../../docs/guest-credentials.md#guest-boundary-and-fixture-ownership). |
| Calendar diagnostics and POSIX CPU statistics | Public bounded date strings, shared-v1 TLS scratch, UTC narrow/wide formatting and UTF-8 conversions pass compiled/direct-provider tests. HotSpot's common OS file compiles with the fixed-UTC target adaptation. `times` and `_SC_CLK_TCK` explicitly return ENOSYS; wall time is not CPU usage. | Stage 6 actual VM startup is verified. Timezone/DST databases and full strftime conformance remain unavailable. See [calendar contracts](../../../docs/guest-libc-state.md#calendar-conversion). |
| Compiler-rt and C++ ABI/runtime | The separate threaded compiler/runtime profile supplies static-local guards, compiler TLS destruction and cross-module Wasm exceptions; legacy remains a distinct profile. | Stages 0/3/6: installed import closure, threaded C++ probes and [loader/exception acceptance](../../../docs/java-loader-audit.md). |
| Resource limits and task admission | NOFILE enforces descriptor admission with a physical 256-slot per-process table; Java's 16-child ProcessBuilder wave passes with the JVM's own descriptors and retained child pipes. NPROC counts live same-real-UID tasks across guest processes and pthreads, with private fork/retained exec tuples and ordinary EAGAIN refusal. STACK starts unlimited and rejects future thread C stacks larger than a lowered soft limit before reservation/publication. FSIZE writes only the prefix within a lowered file-size cap, raises SIGXFSZ and returns EFBIG when no bytes fit; truncate and allocation growth are refused. Real UID zero is exempt from task accounting; retained-record session capacities remain enforced. Native and offline-browser probes pass in both libc profiles. | Stages 4/6 DATA/AS/RSS admission and inheritance, CORE (0,0), stack limits and fork-allocation rollback are verified. CPU/getrusage explicitly return ENOSYS; see [resource limits](../../../docs/guest-resource-limits.md). See [resource limits](../../../docs/guest-resource-limits.md). |
| Large-file offsets | `_FILE_OFFSET_BITS=64` selects versioned wide offsets/streams/locks; default 32-bit symbols remain available. Compiled positional I/O, overflow and provider-layout probes pass. The target JVM uses its image, ZIP/JAR and VFS file providers in native and offline-browser acceptance. | The selected image/JAR/file and NIO mapping profiles are verified; resource classes follow the declared guest capability model; [fatal-failure containment](../../../docs/guest-java-failures.md) has separate audited acceptance. |
| `java.base` image/JAR loading | The matching pinned target image and bundled zlib execute classes, resources and manifest-main JARs. Native/host reference and command/offline-browser gates cover archive metadata, CRC/error framing, ZIP64, signed-entry verification/rejection and Java-written filename/payload charset combinations. Stateful stream/error cases pass; all 173 native charset providers match the host behavior fingerprint. | The stream/charset/JAR expansion item is complete; see docs/guest-java-io.md for boundaries, commands and evidence. |
| ProcessBuilder/native process reaping | Engine fresh-image posix_spawn/posix_spawnp has native/browser/standalone acceptance. The installed native and offline-browser Java ProcessBuilder probe covers four concurrent launch threads, 32 repeated children, 256 KiB pipe backpressure, timeout, graceful/forced termination and reaping. Browser cancellation while Java waits for a child returns `cancelled`; handle destruction frees every process capsule and kernel, then a subsequent Java run succeeds. The focused Graphviz child probe lays out 512 nodes and concurrently drains 151,778 SVG bytes and 88,391 verbose stderr bytes under a 15-second wait deadline; PlantUML also renders its Unicode class fixture through Graphviz natively and in offline Chromium. | Stage 9 concurrent process/pipe/termination acceptance and current receipt refresh are tracked by the plan. See [guest spawn](../../../docs/guest-spawn.md). |
| Headless font/graphics module dependencies | The target image compiles the WASTE OpenJDK font map and bundles Noto Sans, Noto Serif, Noto Sans Mono, and Noto Sans Symbols 2 under OFL. Native Java acceptance verifies a code point absent from the primary face is selected through the logical SansSerif fallback; PlantUML activity SVG includes that glyph. | Stage 9, broader script coverage plus PNG/PDF and interactive AWT/Swing. |

## Compiler findings and provisional decisions

The installed compiler and fallback linker can already emit/link native Wasm
TLS and atomic code. The compiler probes retain these observations:

- Default `_Thread_local` compilation without the threaded target features
  emits neither `__tls_base` nor an emutls call. Do not interpret successful
  compilation in that profile as independent per-thread storage.
- The native-TLS profile (`-matomics -mbulk-memory`, local-exec model) emits
  `__tls_base`; its standalone link exposes `__wasm_init_tls`, `__tls_size`
  and `__tls_align`. This is the preferred starting point for the ABI.
- The executable TLS-template gate explicitly exports `__tls_base`,
  `__tls_size`, `__tls_align` and `__wasm_init_tls`. It initializes separate
  copies in actual C and C++ modules; 123 native assertions verify values,
  alignment, passive-template reuse and independent module state. A normal
  DSO link hides this interface. The loader must retain a TLS base per module
  per thread. Internal prepared-context admission and selection now implement
  that split; a separate C/C++ ownership probe verifies actual frames and TLS
  on two evaluator contexts. See
  [guest-tls.md](../../../docs/guest-tls.md). Engine-owned candidate stack/TLS
  arenas replace fixed probe buffers, and the engine initializes candidate
  templates before returning an internal create handle. Production main startup
  initializes preloaded templates before hooks, libc bootstrap and constructors.
  Public lifecycle, per-thread errno, core mutexes/conditions/semaphores and
  key destructors now have compiled acceptance. Remaining libc locking,
  cleanup/cancellation and dynamic C++ TLS lifetime now have dedicated acceptance in the plan.
- Requesting `-femulated-tls` with the threaded target features still emits
  native TLS with this compiler. There is no observed emutls fallback provider
  to enable by changing a configure result.
- C11 release/acquire, exchange, packed RMW and 32/64-bit compare-exchange
  execute in the engine from actual Clang/LLD shared-memory output. The
  separate canonical `atomic-runtime.wast` checks 24 observations natively
  and in the production worker (25 including its launcher). Language behavior
  has 245 canonical assertions; private C scheduler probes cover wait races.
  This atomic-only gate does not establish compiled pthread/TLS or C++
  publication acceptance; those have separate compiled probes above.

Ordinary process globals stay shared. ABI stack/TLS globals must select the
active thread in every linked engine/provider; duplicating all globals or
copying the entire process for each pthread is incorrect. Static TLS templates
need one initialized per-thread copy and a defined scheme for libraries loaded
after threads exist. Late independent admission is now covered by the loader TLS metadata and allocation-failure gates.

The source audit found an FFI bound: a maximally populated static Java native
method can require 255 Java argument slots plus JNI environment/class
arguments. The executor and new version-1 scalar-call boundary now admit 257
arguments. The parser's parameter bound and typed-block metadata match that
envelope; operand and validation stacks hold 512 values. Canonical regressions
cover direct, indirect, reference and tail calls plus typed block/loop/if
parameters. The libffi probe calls an actual 257-argument guest function;
a separate 258-argument compiled module is rejected before execution.

## Historical footprint observations and current budgets

The initial installed source tree contains 719 regular files totaling
118,427,800 bytes, before new generated test snapshots or a Java image. The
configured VFS byte ceiling is now 384 MiB. This is not a resident-memory
measurement or a complete manifest accounting result. A full Java runtime
cannot be assumed to fit beside the existing toolchain without measuring a
selected package and its runtime data.
The later key-milestone audit records 822 regular files/119,245,615 bytes;
The later constructor-milestone audit records 826 files/119,258,185 bytes.
The C++ TLS milestone records 832 files/119,291,878 bytes.
The cleanup milestone records 839 files/119,325,428 bytes.
`java-audit` remains the source of current observations. These milestone counts predate the installed Java image and exclude engine runtime allocations.

The outer browser engine ceiling is 2 GiB; guest backing pages, thread stacks,
JVM heaps, decoded engine state and package/JS copies consume different parts
of the budget. Keep Java's distribution budget separate from small command
profiles. Establish numeric Java heap/thread defaults only after running the
first target image and measuring these distinct costs.

The [pinned reference-port review](reference-ports.md) separates reusable
Zero/build ideas from Emscripten hosting, mapping and JNI shortcuts. Its
libffi alignment fix adds a concrete requirement to the independent bridge
gate: valid i64/f64 storage may be only four-byte aligned in Zero's argument
slots, so bounded byte copying must not round addresses down.

Stage 0 selection is frozen by the shared-v1 pthread/TLS/scalar-call contracts.
Full and compact runtime-image budgets, native/browser memory samples and
sampled Java stack depths are recorded in the plan. Current budget reports are
`build/aux/java/completion-budget-{full,plantuml}.json`. Actual JVM execution,
compiled C/C++ semantics and PlantUML rendering have separate gates; source or
configure success alone is never runtime acceptance.

Shared-v1 once initialization now publishes completed results, resets after
initializer `pthread_exit`, and serializes fork with active initializers. See
[guest once initialization](../../../docs/guest-once.md) for the control ABI, private
admission imports, callback ownership, recursive waits and verification.
Legacy `pthread_once` and `pthread_atfork` stay unavailable. Shared-v1
implements atfork ordering, callback code leases and child repair of known
libc-private locks; the finite libc-state/fork inventory and deferred cancellation have their reviewed audits linked above.

Shared-v1 now implements process-private [read/write locks](../../../docs/guest-rwlocks.md),
including recursive reads, FIFO writer admission, reader batching, try/timed
operations and fork repair of process-resident wait records. Legacy declarations,
process-shared operation and nonstandard kind selection stay unavailable.
