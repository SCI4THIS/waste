# Java final acceptance audit

Post-acceptance packaging update (2026-12-01): the full module image is now
compressed with `jlink --compress=2`. The launcher and all 26,337 extracted
classes/resources are unchanged; targeted installed/native/offline-browser
acceptance and current artifact identities are recorded under
`build/java-compression/`. The receipts and source archive hashes in this
original audit identify the pre-compression baseline. See
[the image notes](guest-java-image.md) for the current storage contract.

Audit date: 2026-12-01. This preserves the complete scope of
[active-java.md](active-java.md): reusable thread/system capabilities, installed
OpenJDK Zero, command-session embedding and offline PlantUML SVG rendering.
The checklist has 90 implementation requirements. The repeat-build launcher
changed only export-entry serialization order: `completion-launcher-equivalence.json`
proves identical typed bindings and byte-identical non-export sections. The
freshly published bytes additionally pass the full native runtime and fresh
command/Chromium JNI, GC, threading and fatal-failure/reuse gates. Earlier
broad archive/class results are used with that exact compatibility proof. **All 90 requirements and final delivery checks passed.** The generated
`completion-audit-report.json` records 53,885 receipt/content checks, exact
source/archive/artifact identities and the individual requirement mappings. Historical checkpoint reports are not
substitutes for the current receipts listed here.

## Evidence families

All generated paths below are relative to the repository root. Canonical test
bodies remain under `src/vfs/root/test`; host runners remain with their owning
runtime/package. Reports record individual cases and original expectations.

| Key | Current authoritative evidence |
| --- | --- |
| A | `build/java-completion-source-audit.log`, `build/aux/java/audit.json`, `src/aux/java/sources.json`, `reference-ports.md` and `capabilities.md`; source pins, host tools, staged target/build separation and selected ABI. |
| N | `build/java-completion-native.log`: native corpus, libc ASan/UBSan, executor smoke, process/thread lifecycle (226/4,531), 9,182 thread-allocation checks, exec matrix and 38 standalone WAST boundaries in each native profile. |
| B | `build/java-final-thread-lifecycle-browser.log` and `build/engine/logs/embedding-thread-lifecycle-browser-results.json`: the same C lifecycle source in browser Wasm and real offline Chromium, 4,531 checks; compared with N. |
| P | `build/aux/java/completion-probes{,-sanitize}/report.json`: compiled C/C++ ABI, TLS, lifecycle, synchronization, libc state, cancellation, signals, scalar calls and resource fixtures. Each canonical native result is referenced by its report key. `completion-probe-browsers/report.json` records all 37 scenarios in production workers and Chromium (74 runs, 7,662 launcher-inclusive checks). |
| X | `build/aux/java/completion-cxx-threaded{,-sanitize}/report.json` and `build/java-completion-cxx-threaded-browser.log`: actual threaded libc++/libc++abi, `std::thread`, mutex/condition, guards, TLS and static destruction; 8 native/9 browser assertions. |
| K | `build/aux/java/fork-current-acceptance/{report,browser-report}.json`: 16 native/sanitizer and 16 worker/Chromium controlled schedule runs. `fork-inventory/` rechecks all 64 C translation units, 99 file-static variables, LLVM math state and 105 installed imports. The [fork inventory](java-fork-audit.md) maps ownership rules. |
| C | `build/aux/java/completion-waits/report.json`: 40 native/sanitizer/worker/Chromium runs of System V/POSIX queues, AIO, both offset widths where applicable, the 80-entry cancellation matrix, condition notification handoff and committed-resource handoff. The [cancellation audit](java-cancellation-audit.md) retains explicit unsupported notification contracts and controlled negative cases. |
| L | `build/java-completion-lookup{,-command,-browser}.log`, `build/aux/java/zero/lookup-probes/report.json`: both provider profiles, native ELF reference, lookup/interposition, group/relocation ordering, promotion, fork/reload and compiled group-source/validation cases. N/B cover interrupted/cyclic loader ownership and rollback; the [loader audit](java-loader-audit.md) names the exact private cases. |
| T | `build/aux/java/completion-late-tls{,-sanitize}/report.json` and `build/java-completion-late-tls-{worker,browser}.log`: compiled C++ TLS/destruction and real Java/JNI admission after existing peers, future threads and unload/reload; 13 native/14 browser assertions plus the Java oracle. |
| J | `build/java-completion-runtime.log`, `java-completion-jni.log`, `java-completion-java-{command,browser}.log` and the matching per-case JSON under `build/engine/logs/`: installed full/compact Java class/JAR, stream/charset, GC, thread/stack semantics, class-loader races, JNI callback/root/exception and automatic unload acceptance. |
| M | `build/java-completion-{mapped-native,file-heap-native}.log`, Java browser mapping/heap receipts, and N/B mapping/checked-read/allocation cases: real file-backed heaps, Java NIO shared/private/readonly maps, transactional failure, EOF/SIGBUS, protection and lifetime. |
| F | `build/aux/java/fault-containment-audit-report.json`: 20 direct/20 Chromium failures followed by Java reuse, 11 native JNI modes, two same-native-host ASan/UBSan faults/recoveries and 99 allocation-refusal/recovery pairs. Normal finalization and process disposal remain distinct. |
| R | `build/java-completion-runtime-audit.log`, `build/aux/java/runtime-audit.json`, SDK/provider logs and `completion-code-inventory.json`: installed 261-file image matches its package, all 283 typed imports resolve, all 867 required static JDK exports and referenced fonts/notices exist. Static startup code comprises the launcher and shared-v1 libc, 14,430 defined functions; this is not a peak DSO/evaluator-instance count. |
| E | `build/java-completion-compatibility.log`: continuation and non-local-control fixtures, process continuation/groups, terminal descriptors, direct start, embedding ownership, allocation refusal/recovery and public C API. |
| U | `src/aux/java/upstream-tests.{json,md}`, `upstream-posix-wasm.patch`, `build/aux/java/upstream-conformance{,-sanitize}/report.json` and worker/Chromium logs: six pinned Open POSIX cases traced through original assertion XML and two unchanged standalone jtreg main tests. Host references and all four C-runtime paths pass the original eight exit expectations. Licenses, two prototype-only adaptations, harness adaptations and explicit skips are retained. |
| D | Java and Coreutils corresponding-source archives and reproducibility receipts; full/compact Java budget reports, installed corpus audits, final frontend packaging, `--html-check` and `--html-browser-full`. Source delivery includes build controls/helpers, ABI/provider/runtime sources, LLVM libc/C++/builtins sources and licenses as well as patches/overlays. |
| G | `build/java-completion-plantuml.log`, `class-{smetana,graphviz}-rss.json`, `completion-plantuml-browser-report.json` and the separate sequence browser log: native and offline SVG sequence/class/activity, Unicode/fallback, labels, escaping and geometry. Browser requests remain file/Blob only. Host/current Smetana SVGs were rasterized and visually compared; geometry remains 119×92 versus 121×95 with the same readable labels/arrangement. |
| Q | `build/java-completion-process-browser.log` and ProcessBuilder/reuse JSON: concurrent launches, 32-child bursts, pipe backpressure, timeout/termination/reaping and cancellation while waiting for a child. Native J also runs the 512-node Graphviz/dual-stream fixture. |

## All 90 implementation requirements

IDs use stage number followed by one-based checkbox ordinal in the plan. Evidence
must match the named contract; a version-only result does not close Java, JNI,
threading or PlantUML behavior. The tables map every checkbox to its owning
implementation and acceptance family.

| ID | Contract and authoritative evidence |
| --- | --- |
| 0.1 | Exact pins, boot/build JDK and tool versions, explicit acquisition: A, source-stage/build separation in `prepare.py` and `zero/build.py`. |
| 0.2 | Read-only inputs and generated staging: A, `zero/{patches,overlay}`, `build/aux/java/zero/{source,config}` and the separate host build-JDK output. |
| 0.3 | Symbol/capability matrix with real owners: `capabilities.md`, R, P, J, M and F. |
| 0.4 | Reference-port provenance and rejected hosting shortcuts: `reference-ports.md` and its pinned metadata; guest-only FFI adapter in P. |
| 0.5 | Mixed signatures, blocking/nested calls, TLS, stack context and atomics: P (`scalar-call`, `tls-template`, `pthread`, `atomic`), N/B. |
| 0.6 | Frozen pthread/TLS/profile/scalar layouts: `guest-threads.md`, `guest-tls.md`, `guest-memory-profiles.md`, `guest-scalar-calls.md`, P/X/T and J JNI. |
| 0.7 | Current source-tree VFS footprint: A's `vfs` counts; transport/runtime memory is separately measured. |
| 0.8 | Modules/native archives/fonts and separate full/compact budgets: R, D, compact module selection and J session resource reports. |
| 0.9 | Native JVM startup RSS: `build/aux/java/native-startup-rss-current.json`: current full-image startup took 10.81 s and sampled 691,280 KiB peak native-runner RSS; J/R verify compatibility. |
| 0.10 | Outer Chromium process-tree RSS/PSS: Graphviz browser memory JSON in G, including measurement scope/sample count. |
| 0.11 | Sampled Java C-stack depths at startup/render: `native-startup-rss-current.json` (eight sampled stacks, deepest 432,768 bytes in a 1 MiB span), G's current class RSS/stack reports and real bounds checks in N/B/J. |
| 0.12 | Native rendering RSS: G's current Graphviz report (533,008 KiB peak, 12 sampled thread stacks). |
| 1.1 | Engine-owned monotonic TIDs/initial thread: `process_driver.c`, N/B exhaustion/lifecycle cases, P. |
| 1.2 | Thread-local continuations/waits/masks/non-local state: `runtime_internal.h`, `store.h`, N/B/E and P signals. |
| 1.3 | `(pid,tid)` selection, fairness, pump progress and warm context selection: N/B fairness/mutation cases, E and CPU-bound J. |
| 1.4 | Independent descriptor/timer/record-lock/child waits and deadlines: N/B, P cleanup/signals/stdio and Q. |
| 1.5 | Worker/main/initial-thread/process exit and deadlock classification: N/B lifecycle/finalizer cases, P cleanup/finalization and F. |
| 1.6 | Separate thread quota/admission/rollback and retained join accounting: N/B allocation tests, P lifecycle and F's exact thread-limit/reuse case. The ABI exposes record caps and bounded evaluator depth, not a separate evaluator-byte quota. |
| 2.1 | Shared/address-width/max metadata and strict import matching: canonical atomic fixtures through N/full corpus, P profile negatives and SDK provider negatives. |
| 2.2 | Atomic widths/RMW/fence/wait/notify, alignment/bounds/wrap: canonical atomic fixtures, P atomic and N/B private wait/signal cases. |
| 2.3 | Single-worker atomic ordering on every memory path: `execute_memory.c`, N/B and compiled atomic/volatile publication in P/J. Future multicore limitations remain explicit. |
| 2.4 | Copied, backing-identity wait registration and one completion decision: N/B atomic/word/mapping cases, C controlled cancellation/queue cases. |
| 2.5 | Versioned libc wait/wake, clocks/signals/cancellation: `waste/abi/wait.h`, P word-wait/signals/synchronization and C. |
| 2.6 | Distinct shared-v1/legacy providers and rejection of mixed graphs: P profile fixtures, R signatures, L's both-profile runs. |
| 3.1 | Create/join/detach/attributes and transactional publication: P pthread, N/B automatic TLS/storage/joins, allocation refusal. |
| 3.2 | Owned stack/guard/TLS arenas and safe reclamation: N/B storage transitions, P attributes, J recoverable stack overflow and F guard faults. |
| 3.3 | One native compiler TLS model, alignment/templates/linked modules: P TLS/C++ destruction, N/B context switches and T late admission. |
| 3.4 | Keys/iterations/deletion/reuse, cleanup, errno and C++ TLS: P key/cleanup/TLS/finalizer/callback fixtures, N/B and C. |
| 3.5 | Real core mutex ownership: P pthread/mutex and U contention; no shared-v1 mutex success stubs. |
| 3.6 | Allocator/FILE/environment/locale/time/random/exit synchronization: P corresponding canonical observers, K finite mutation inventory and C formatter/stdio cleanup. |
| 3.7 | Allocation-free lock bootstrap and atomic mutation publication: P allocator, N/B mutation/pump cases and K publication schedules. |
| 3.8 | Separate threaded libc++/libc++abi profile: X; legacy compiler profile remains explicit. |
| 4.1 | Real cooperative yield and process-first fairness: N/B `test_sched_yield`, continuation/non-local variants, E and P scalar/threads. |
| 4.2 | Mutex types/try/timed/attributes/error convention: P mutex and condition boundary fixtures, U contention, N/B word waits. |
| 4.3 | Condition enrollment/unlock/reacquire/deadlines: P conditions, K controlled publication and C notification/cancellation handoff. |
| 4.4 | Once/rwlock/semaphore ownership, retry and progress: P and K forced schedules/negative controls; U original once fixture. |
| 4.5 | All documented deferred cancellation/cleanup: C's 80-entry/two-offset matrix, resource handoff, P cleanup/rwlock and N/B finalizer cases. |
| 4.6 | Directed/process signals, masks/inheritance/fatal status: P signals, N/B metadata/signal waits, C signal cancellation and J interruption. |
| 4.7 | Atfork ordering/leases/caller-only repair and exec atomicity: K, N/B/E exec and P lifecycle/cleanup. |
| 4.8 | Every admitted libc/loader snapshot class has an owning rule: K's finite source/import/math audits and composed schedules. |
| 4.9 | Shared FD close/dup/reuse/OFD pinning and peer child waits: N/B process lifecycle, E terminal/process sessions, P stdio and Q. |
| 4.10 | Thread-aware initialization/dlopen ownership: L, N/B loader graph/interrupt/cycle cases, T and actual JNI in J. |
| 4.11 | Unsupported realtime/async/process-shared/robust capabilities fail honestly: public header/provider negatives, P attribute errors, U explicit skips and capability contracts. |
| 5.1 | Versioned bounded scalar/libffi bridge: `scalar-call.h`, P mixed signatures/257-argument and terminal probes. |
| 5.2 | Exact guest table types, copied descriptors and representations: P scalar negative probes, N/B stale/fork/mapping cases. |
| 5.3 | Resumable native/Java/C callback chains: P scalar and J direct/dependency constructor waits, nested Java/JNI/GC/exception probes. |
| 5.4 | No closure API required; unsupported FFI categories rejected: pinned Zero source and `ffi/` adapter, P scalar/header/type negatives. |
| 5.5 | Code pins and stale-slot/ownership checks: N/B callback/scalar cases, P callback-pin/finalizer fixtures and J unload/reuse. |
| 5.6 | Concurrent registration/dependencies/init/unload: L, N/B transaction/cycle/cancellation cases and J/T compiled integration. |
| 6.1 | Versioned 64-bit offsets/positions/locks/backing/path bounds: SDK ABI negatives, N/B positional I/O, C both offset widths and J/M. |
| 6.2 | Explicit WASTE OS/CPU profile: `zero/build.py` and overlay, A feature/config fingerprints, R and actual JVM J. |
| 6.3 | Zero/Serial GC, feature selection and real required service threads: generated `spec.gmk`, J's startup/GC/thread behavior and F. |
| 6.4 | Real stack/TID/clocks/entropy/file/CPU/resource data: P metadata/resource/signal/credential probes, R, N/B memory budgets and J. Unsupported CPU/getrusage remains ENOSYS. |
| 6.5 | Transactional reserve/commit/protect/release/file mappings: M and N/B native/browser mapping/allocation/EOF faults. |
| 6.6 | Explicit safepoints/handshakes/null/stack checks and GC roots: J constrained heaps, parked/runnable/native callers, 576 JNI handle referents and exception paths; N/B depth checks. |
| 6.7 | No host registers/native anchors; Zero frame/stack walks: overlay, J thread stack/Throwable/reflection and nested JNI gates. |
| 6.8 | Shutdown/halt/uncaught Java exception outcomes: J native runtime and browser shutdown results, exact 23/29/1 statuses and hook distinctions. |
| 6.9 | Fatal/resource/deadline containment and subsequent reuse: F, including real JNI and same-native-host sanitizer recovery. |
| 7.1 | Shared-CRT launcher/argument/classpath/JAR behavior: J and R; `java.wasm` matches installed/package copies. |
| 7.2 | Target base/native ZIP/module support: J compressed resources, signed/ZIP64/JarFile/JarInputStream and R image closure. |
| 7.3 | Matching target modules/classes: pinned source/config/image generation, R exact package comparison and compact target JMOD selection. |
| 7.4 | Built-in library registration and System.loadLibrary semantics: R 867 required JDK exports and J/G real native-library consumers. |
| 7.5 | Real external Wasm JNI: J yielding/concurrent/dependency-only lookup and nested roots/GC; T late TLS. |
| 7.6 | VFS file/resource/class-loading behavior and narrow ABI preservation: J/P/M, SDK eight profile/include-order offset combinations. |
| 7.7 | Expanded streams/charsets/JARs: J per-section archive/signature/charset receipts and canonical host behavior comparisons. |
| 7.8 | Java threads/monitors/interruption/atomics/park/exceptions/reflection/lambdas/class initialization/GC: J and U; virtual threads remain outside the declared profile. |
| 8.1 | Build/package/install/test separation and integration: `java.mk`, top-level aux Makefile, A/J/R and package README. |
| 8.2 | Complete corresponding source and two independent byte-identical archives: D; manifests include build helpers, ABI/provider/runtime sources and licenses. |
| 8.3 | Exact installed launcher/image/config/security/notices/shared provider: R, installer profile-switch checks and current J. |
| 8.4 | Typed import/provider/resource closure: R's 283 imports, 867 required exports and 261 matching package files; SDK negatives. |
| 8.5 | Installer/wizard and explicit no-network builds: `vfs.py`, `start.sh`, `java.mk`, A and source policy. U has an explicit archive input. |
| 8.6 | Existing standalone command-session API/offline profile: J/E/F/Q, package resource digest checks and negotiated resource limits. |
| 8.7 | Raw/gzip/package/startup/page/engine memory and configured limits: A/R/D, J resource receipts and G startup/render memory samples. |
| 8.8 | Separate full/compact review ceilings: D budget reports; no small-command budget relaxation. |
| 8.9 | Notices/revision/patch metadata and source reproducibility: R/D, original OpenJDK/libffi/license trees and authored-input manifests. |
| 9.1 | Pinned PlantUML and target nine-module closure: sources/profile JSON, target JMOD selection and G's actual application runs. |
| 9.2 | Bundled headless/font/text stack and maps: R/G, target FreeType/HarfBuzz sources and OFL fonts; no host-font/browser-canvas dependency. |
| 9.3 | Same installed sequence SVG in native/browser Bash: G native sequence/API/pipe and offline Java/sequence run. |
| 9.4 | Unicode Smetana class native/offline: G, current 121×95 SVG and browser status/labels. |
| 9.5 | Visual host/WASTE Smetana comparison: G current rasterizations, same labels/arrangement, accepted 2×3-pixel viewBox difference. |
| 9.6 | Activity geometry/escaping/control-flow reference: G host/native metrics and offline activity labels/12 shapes. |
| 9.7 | Non-primary supplementary glyph fallback: G Font.canDisplay/selected Noto Symbols 2 and activity U+1F4A3, with escaped labels. |
| 9.8 | ProcessBuilder echo/cat/status/stdin/stderr/wait/termination/reaping: J and Q. |
| 9.9 | Concurrent launches, 32-child bursts and 256-KiB pipes: Q and J's native process gate. |
| 9.10 | Actual offline embedding ProcessBuilder with refreshed spawn default: Q and packaged-byte identity in R/J. |
| 9.11 | Cancellation while parent waits, child disposal and reuse: Q/F public command-handle disposal and current recovery receipt. |
| 9.12 | Expat HTML-like dot labels, source pin/license/entropy configuration: installed dot WAST in native/full browser corpus, package sources/notice and G Graphviz render. |
| 9.13 | Graphviz testdot and large dual-stream subprocess: J's 512-node fixture, dot corpus and Q termination/reaping. |
| 9.14 | Unicode Graphviz class through real child process: G current native/offline SVG/status, RSS/PSS/stack samples. |
| 9.15 | Separate installed PlantUML JAR/wrapper/license: `src/aux/plantuml`, explicit install and G canonical-VFS invocation. |

## Invariants and delivery boundaries

The production C engine owns processes, threads, files, waits, clocks, loader
state and continuations. The browser uses one worker, integer handles and
ordinary `EXEC_YIELD` return propagation. There is no Asyncify transform, second
JavaScript JVM, parallel-worker pthread model or required network/server/COOP
configuration. Source checkouts remain read-only; all generated/staged outputs
stay below `build/`, with explicit installation into `src/vfs`.

The supported profile remains platform threads, Zero and Serial GC, typed Wasm
JNI and the reviewed headless SVG/module/font profile. Declared unsupported
capabilities retain errors. The finite pthread/loader/cancellation contracts are
not claims of full POSIX, all Java configurations, arbitrary host-crash recovery,
virtual threads, interactive AWT/Swing, PNG/PDF or multicore guest execution.

Canonical upstream source bodies/expectations, local deterministic schedules and
private lifetime/type/allocation checks provide different evidence. Neither host
ThreadSanitizer nor a successful `java -version` replaces those boundaries.

Final generated delivery evidence is recorded in
`build/aux/java/completion-audit-report.json`; its source/artifact fingerprints,
per-check status and all 90 requirement mappings are the completion receipt.

The final native corpus is 356 pass / 0 fail / 234 explicit skips; the actual
offline browser corpus is 302 pass / 0 fail / 288 explicit skips. The final
source validation checks all 17,785 Java archive inputs and 18,159 Coreutils
source/build inputs, including their original licenses and build controls.
Both source archives are byte-identical across independent builds.
