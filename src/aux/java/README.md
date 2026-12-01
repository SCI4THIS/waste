# OpenJDK Zero guest

The implemented Zero/shared-v1 profile has native and offline-browser
acceptance; current-artifact final verification is tracked in the
[implementation plan](../../../docs/active-java.md). The detailed notes below
retain the scope of individual implementation milestones. Later cancellation,
fork, loader/TLS and resource closure is recorded in the plan and the
[current capability matrix](capabilities.md). `java-zero-image` builds
the statically linked WASTE launcher and matching JDK 21 image.
`java-runtime-package` stages runtime-only files under `build/`, and
`install-java` publishes `/usr/bin/java` and its image through the VFS installer
with the shared-v1 libc profile. `test-java` runs installed version, class,
resource-JAR, filesystem-I/O, thread/monitor and invokedynamic lambda/stream
probes in the native runner. The explicit
memory-profile and TLS-template test targets install their matching libc
providers.

The full runtime image uses `jlink --compress=2` to compress its `lib/modules`
class/resource entries while retaining every module and its debug information.
This keeps the image below GitHub's 100 MiB ordinary Git file limit. The JVM's
existing image reader decompresses entries on demand; this reduces stored size
but adds work during class loading. The optional compact PlantUML image remains
a separate module selection rather than replacing the full runtime.

```sh
make -C src/aux java-audit
make -C src/aux java-source
make -C src/aux java-source-package
make -C src/aux java-zero-image
make -C src/aux java-runtime-package
make -C src/aux install-java
make -C src/aux java-runtime-audit
make -C src/aux test-java WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-processes WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-graphviz WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-stack-metrics WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-streams WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-command-streams
make -C src/aux test-java-command-streams-browser
make -C src/aux test-java-jars WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-jars-browser
make -C src/aux test-java-shutdown WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-shutdown-browser
make -C src/aux test-java-timeout-browser
make -C src/aux test-java-host-limit-browser
make -C src/aux test-java-thread-limit
make -C src/aux test-java-thread-limit-browser
make -C src/aux test-java-external-jni WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-external-jni-browser
make -C src/aux test-java-loader-unload
make -C src/aux test-java-loader-unload-browser
make -C src/aux test-java-classloader-unload
make -C src/aux test-java-classloader-unload-browser
make -C src/aux test-java-dso-profile
make -C src/aux test-java-dso-profile-browser
make -C src/aux test-java-exit-browser
make -C src/aux test-java-callback-fork-schedules-browser
make -C src/aux test-java-fault-jni-browser
make -C src/aux test-java-processes-browser
make -C src/aux test-java-classloader WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux test-java-command-classloader
make -C src/aux test-java-command-classloader-browser
make -C src/aux test-java-classloader WASM_RUNNER=../../build/cli-rt/wasm
# Optional compact image for the reviewed PlantUML SVG profile
make -C src/aux java-zero-plantuml-image
make -C src/aux java-plantuml-runtime-package
make -C src/aux install-java-plantuml
make -C src/aux test-java-plantuml WASM_RUNNER=../../build/cli-rt/wasm
make -C src/aux java-plantuml-html
make -C src/aux java-plantuml-budget
./start.sh --java-audit
./start.sh --java-install
./start.sh --java-test
make -C src/aux test-java-abi
make -C src/aux test-java-memory-profile
make -C src/aux test-java-tls-template
make -C src/aux test-java-pthread
make -C src/aux test-java-mutex
make -C src/aux test-java-conditions
make -C src/aux test-java-semaphores
make -C src/aux test-java-cleanup
make -C src/aux test-java-once
make -C src/aux test-java-once-browser
make -C src/aux test-java-rwlock
make -C src/aux test-java-scalar
make -C src/aux test-java-signals
make -C src/aux test-java-tls-dtors
make -C src/aux test-java-constructor-keys
make -C src/aux test-java-callback-pins
make -C src/aux test-java-allocator
make -C src/aux test-java-stdio
make -C src/aux test-java-exit
make -C src/aux test-java-environment
make -C src/aux test-java-libc-state
make -C src/aux test-java-credentials
make -C src/aux test-java-accounts
make -C src/aux test-java-resource-limits
```

`java-audit` checks all four source pins in `sources.json` and records tool
versions, boot-JDK availability, bundled libraries, VFS bytes and configured
engine limits in `build/aux/java/audit.json`. A successful audit means its
observations were recorded, not that the JVM is ready to compile. The checked
OpenJDK source accepts a boot JDK 20 or 21; a complete host JDK 21 is recommended.
Set `WASTE_JAVA_BOOT_JDK` to an explicit installation when it is outside PATH.
Otherwise the audit resolves `javac` from PATH to the full JDK home and checks
`java`, `javac` and `jlink` from that installation. This supports distributions
where `java` points at a runtime-only home while compiler tools point at the
full JDK. These tools need not all have separate PATH entries. Use the JDK home, such as
`/usr/lib/jvm/java-21-openjdk`, rather than its `bin` directory for the override.
The audit downloads and installs nothing.

`test-java-stack-metrics` and the PlantUML class-render probes opt in to
`WASTE_STACK_METRICS=1`. The WASTE HotSpot adapter then reports each Java
thread's deepest sampled guest stack pointer at process exit. These samples
are observed depths, not a complete watermark of every stack movement.

`java-source-package` creates a deterministic corresponding-source archive
under `build/aux/java/`. It contains exact OpenJDK and libffi git-archive
snapshots, the WASTE-owned OpenJDK patch/overlay set, the libffi WASTE backend,
the repository build controls/shared helpers, ABI/libc and runtime source,
LLVM libc math support, libc++/libc++abi, compiler-rt builtins, source pins and
a SHA-256 manifest.
The target builds the archive twice and
requires byte-identical results. It does not include generated binaries or the
host compiler toolchain.

`java-command-package` builds a standalone command-session embedding from a
build-only VFS containing the compact PlantUML Java image. It does not replace
the canonical full Java image in `src/vfs`; the package uses the selected
guest bytes from its staged VFS and declares the Java session resource limits
in its manifest.

The optional `java-zero-plantuml-image` target uses the reviewed module roots
in `plantuml/modules.json` and verifies that jlink resolves to the recorded
nine-module closure, including `jdk.charsets`. `install-java-plantuml` explicitly switches the VFS Java
component to that compact profile; `install-java` continues to publish the
full image. The compact profile covers the tested PlantUML headless SVG path,
the standard `jdk.charsets` providers and current Java runtime acceptance
probes. Other PlantUML JAR features may need additional modules.

`budget.py` measures the runtime package, standalone page and gzip size, then
enforces the profile ceilings. The full profile uses `java-html` and
`java-budget`; the compact profile uses `java-plantuml-html` and
`java-plantuml-budget`. Reports go under `build/aux/java/`.

```sh
make -C src/aux java-html
make -C src/aux java-budget

make -C src/aux java-plantuml-html
make -C src/aux java-plantuml-budget
```

The experimental [WASTE Zero target](zero/README.md) provides
`java-zero-source`, `java-zero-configure`, `java-zero-hotspot`,
`java-zero-link-probe` and
`test-java-zero-bootstrap`, `test-java-zero-signals`, `test-java-zero-calendar`
and `test-java-zero-system`, plus `test-java-zero-yield` and
`test-java-zero-file`, `test-java-zero-lookup`, `test-java-zero-tasks` and
`test-java-zero-memory`, `test-java-zero-spawn`, `test-java-zero-errors` and `test-java-zero-threads`
for both libc profiles.
Configure, actual HotSpot Atomic/bootstrap, ordinary signal-queue and public
calendar/UTF-8, guest OS-identity, large-file, dynamic-lookup, live-task-limit
and anonymous-memory backend probes pass.
See [guest dynamic lookup](../../../docs/guest-dynamic-lookup.md) for the
published namespace and remaining visibility/loader boundaries. The complete
HotSpot archive now builds with 537 Wasm objects. The installed launcher resolves 283 typed imports and provides all 867
required static JDK exports; `java-runtime-audit` verifies its matching image,
provider, fonts and notices. Actual JVM fault/reuse, safepoint/GC and native
library acceptance have dedicated gates in the plan. See [checked memory and error support](../../../docs/guest-memory-probes.md).
[Guest spawn](../../../docs/guest-spawn.md) documents the compiled native,
production-browser and standalone acceptance and its remaining boundaries.
The Java runtime package includes the target module image, security and
configuration data, notices, a profile record and the WASTE launcher. The JDK
image's `java.wasm` is not used as the command: packaging installs the separate
statically linked launcher built at `zero/config/jdk/bin/java.wasm`.

`test-java-signals` checks shared-v1 masks and directed pending queues,
`pthread_kill`, `sigwait`, actual handler identity, CPU-bound delivery, separate
thread/process coalescing, fork clearing, fatal process actions and exec
retention of masks/pending signals/alarms. It also runs the compiled pthread
baseline. Select its C/C++ artifacts with
`--java-signals=build/aux/java/signal-probes` in the standalone/offline consumers.
See [thread signals](../../../docs/guest-thread-signals.md) for the selected
profile and remaining handler-wait/cancellation boundaries.

`java-ffi` builds the private pinned libffi scalar adapter without installing
it. `test-java-scalar` checks real C/C++ targets, mixed-width/unaligned storage,
257 arguments, blocking nested callbacks, concurrent threads, caught signals,
fork/exit, unload ownership and result-mapping replacement. Unsupported
258-argument calls use a separate compiled negative control whose signature
is checked before execution. Standalone consumers add timeout/cancellation,
trap classification and reuse; select the artifacts with
`--java-scalar-calls=build/aux/java/scalar-probes`. See
[the scalar-call contract](../../../docs/guest-scalar-calls.md) and
[private adapter notes](ffi/README.md). This does not establish JVM execution
or Java-frame/safepoint integration.

`test-java-rwlock` verifies process-private read/write ownership, FIFO writer
admission, reader batching, recursive reads, timed errors, fork repair and
bounded reader admission. Its companion stages controlled handoff/timeout
schedules and a lost-grant negative control. See
[read/write locks](../../../docs/guest-rwlocks.md) for storage and lifetime.
Select the artifacts with `--java-rwlocks=build/aux/java/rwlock-probes` and
`--java-rwlock-schedules=build/aux/java/rwlock-schedules` in the browser consumers.

`test-java-once` checks C/C++ once publication, initializer exit/retry, nested
initialization and fork admission. It includes private paired-lease ownership
checks and strict kernel import/profile rejection. The fork child reads copied
environment state, resolves the root account, and checks that its deterministic
`rand()` sequence is independent of the parent's after fork. The native harness also
checks recursive-entry parking; standalone consumers add timeout/cancellation
and session reuse. See [guest once initialization](../../../docs/guest-once.md).
Select these bytes with `--java-once=build/aux/java/once-probes` in the offline
and standalone consumer gates. Deferred cancellation remains open.

`test-java-cleanup` checks public paired cleanup macros from C/C++, reverse
calls, stack canaries, nested/blocked handlers, detached/initial-thread exit,
fork/unload ownership, capacity and process/exec distinctions. WAST has 139
observations and six v2 boundaries; the page adds one assertion (146). Direct
and worker consumers compare 340 observation bytes. See
[cleanup handlers](../../../docs/guest-pthread-cleanup.md). Deferred pthread
cancellation is still a separate requirement.

`test-java-tls-dtors` builds a C driver, C++ executable and C++ DSO to test
actual automatic TLS destructor registration. It checks 140 observations and
six runtime boundaries; the page adds one assertion (147). Direct/worker
consumers compare its ordinary 324-byte stream. Initial-thread cases use a
preloaded dependency and verify nonzero TLS templates. See
[C++ TLS destruction](../../../docs/guest-cxx-tls.md) for lifetime, fork repair,
ordering, capacity and the remaining late-loaded TLS boundary.

`test-java-constructor-keys` verifies callback registration by actual C/C++
constructors, nested/self loads and retained code across hook failures. Its
78 canonical assertions check the 112-byte success stream, successful resume
after a blocking constructor, and exact fatal-hook process statuses/output;
the page adds its launcher assertion (79). Use
`--java-constructor-keys=build/aux/java/constructor-key-probes` with the offline
and standalone consumer gates. Constructor hooks retain their loader activation across waits; see the
[constructor contract](../../../docs/guest-callback-lifetimes.md#constructor-registration-and-failure).

`test-java-callback-pins` compiles a C executable and C++ DSO and runs 78
canonical lifetime observations plus eight raw profile/signature assertions.
It checks unload rejection while callbacks are retained, invocation across
blocking calls, private fork ownership, exec handle monotonicity and stale
references. The worker adds one launcher assertion. Use `--java-callback-pins`
with the offline and standalone consumer gates for the same guest bytes;
see [callback code lifetime](../../../docs/guest-callback-lifetimes.md).
This prerequisite owns code lifetime; the key implementation below uses it.
The scalar-call adapter has its separate gate above; full loader transactions
and the eventual Java native-library closure remain open.

`test-java-thread-finalization` compiles a C executable and C++ DSO and runs
54 canonical assertions plus six profile/type assertions. A retained
DSO dispatcher blocks before join publication and detached reclamation, reads
its own and executable TLS and survives fork. Use `--java-thread-finalization`
with the offline and standalone consumer gates for the same 208 observation
bytes; the worker adds one launcher assertion. The existing thread CRT is
unchanged. This provides the driver phase used by pthread keys below. See
[thread finalization](../../../docs/guest-thread-finalization.md).

`test-java-keys` builds a C executable, C++ destructor DSO and imported-address
DSO, then runs 134 canonical assertions. It checks all 128 live keys, isolated
values, stale generations, four destructor passes, repopulation/deletion,
ordinary/explicit/initial-thread exits, two callbacks suspended after deletion,
private fork/import ownership, and global/default versus local/handle-based
dynamic symbol lookup and promotion from local to global scope. The worker adds
its launcher assertion for 135. Use
`--java-keys` with offline and standalone gates to compare the same 528
observation bytes, including both DSOs. Legacy declarations remain unavailable.
See [pthread keys](../../../docs/guest-pthread-keys.md).

`test-java-zero-lookup` now passes 726 canonical assertions across the shared
and legacy profiles. Named DSO handles search their retained dependencies in
breadth-first order, including local providers and repeated diamond edges,
while excluding unrelated globals. The compiled graph checks precedence,
function/data pointer identity, relocated data, fork isolation, dependency
lifetime, stale handles and fresh reload. Native ASan/UBSan, standalone, worker
and actual offline Chromium agree on the base 656 shared and 400 legacy bytes; use
`--java-zero-lookup=build/aux/java/zero/lookup-probes`. This does not implement
general relocation interposition or new cyclic-load support. See
[dynamic lookup](../../../docs/guest-dynamic-lookup.md).

The same option includes shared/legacy `promotion` cases, each with 82
assertions and 320 bytes. Global reopen promotes the retained group atomically
without new dependency references; visibility remains until each module's
last reference closes. Fresh runtime loads defer promotion until initialization
succeeds. Cases cover constructor self-reopen, child-only promotion, failed-load
isolation, retained providers and fresh local reload. Native/sanitizer,
standalone, worker and actual offline Chromium agree on both streams. Private
checks cover overflow, invalid graphs, startup visibility and retired fork
registrations.

The `global-order` companions add 66 assertions/256 bytes per profile. New
global groups append breadth-first while earlier global providers retain their
precedence, including after local-to-global promotion. Conflicting parent,
sibling and transitive exports, earlier local/global providers, main-handle
lookup, sticky retention and private fork/reload agree across native,
ASan/UBSan, standalone, worker and offline Chromium. A native ELF reference
compiles the same providers and verifies the search expectations in fresh
processes. General relocation interposition remains open.

The `relocation` companions add 81 assertions/316 bytes per profile. They
exercise real data/function GOT imports, ordered root/global/local-dependency
scopes, explicit default-visible self interposition, unrelated-local exclusion,
retained data/code providers, failed-load isolation, stable bindings after
promotion, fork and breadth-first diamond selection. A native reference built
from the same sources agrees. Full top-level group staging and forward
parent/sibling bindings, direct-import consistency and the remaining metadata
requirements still belong to the loader workstream.

`test-java-semaphores` builds a C executable and C++ DSO and runs 161 canonical
assertions over token bounds, error/errno behavior, absolute realtime waits,
four-worker handoff, busy destruction and real signal-handler posting. It also
runs 69 forced-schedule assertions with a staged provider and detects an
intentionally late wake after the last consumer has destroyed/unmapped its
semaphore. Production providers contain no gates. Worker scenarios add one
launcher assertion each. Use `--java-semaphores` and
`--java-semaphore-schedules` with the offline and standalone gates; see
[guest semaphores](../../../docs/guest-semaphores.md) for commands and limits.

`java-source` exports the pinned JDK and libffi tracked trees through
`git archive`, into `build/aux/java/source/` and
`build/aux/java/dependencies/libffi/source/`. Repetition preserves the existing
staging for the same revision. When deliberately changing pins, use a fresh
`BUILD_DIR` if staging for the previous revision is still present. The command
does not run configure, generators or builds inside either dependency checkout.
PlantUML and Expat pins are recorded for the later application gate.

`java-abi-probes` compiles native-TLS, default-TLS, requested emulated-TLS and
atomic instruction probes, keeping assembly, objects and link diagnostics under
`build/aux/java/probes/`. TLS remains codegen/link evidence without initialized
thread storage. The atomic probe links an executable with its own shared
memory; `test-java-abi` runs its actual instructions. It also builds a normal WASTE
guest executable and DSO, checking their imports against installed shared libc.

`test-java-abi` additionally runs that executable inside installed Bash, then
executes `/bin/wast --verbose` over the canonical
`src/vfs/root/test/system/java-runtime/compiler-abi.wast`. Its 28 assertions
check guest widths, both halves of an i64 argument, f32/f64 arguments/results,
two calls through `dlsym`, nested function-table callbacks, repeated sleep/resume,
live caller/callee stack values, library state, errno-address identity and close.
The C fixtures capture observations; WAST owns the expectations. This verifies
existing single-thread typed calls and continuation behavior, not dynamic FFI
or independent pthread execution.

The same target also runs the compiled C11 atomic executable and checks its
22 observation words, output size and exit status through the separate canonical
`atomic-runtime.wast` (24 assertions). This covers 32/64-bit exchange, packed
RMW, compare-exchange success/failure, release/acquire, wraparound, fence and
immediate wait/notify outcomes. It uses an `env.write` import and its own memory;
matching shared-memory libc/provider artifacts are checked separately below.
Actual compiled pthread publication remains open.

A third executable calls the public `waste_wait_word`/`waste_wake_word` wrappers
in installed shared libc. Its 16 canonical assertions check errors, a real
absolute monotonic timeout and preserved errno. `word-wait-browser.json` runs
the same guest bytes (17 assertions with its launcher). This primitive does
not enable pthread APIs or supply their cancellation/cleanup behavior; see
[the ABI contract](../../../docs/word-waits.md).

`test-java-memory-profile` explicitly builds/installs both libc memory profiles
and compiles the same executable/DSO sources for each graph. The shared DSO is
C++ and uses an atomic counter. Both reject an opposite-profile DSO before
completing the 28 existing typed-call assertions; two additional assertions
observe the rejection. Worker totals are 31 per profile including the launcher.
The shared profile replaces legacy mutex no-ops with real synchronization.
A compile-boundary probe checks mutex declarations and exports while rejecting
legacy-profile condition-variable calls; shared-v1 conditions have their own
acceptance target. This does not establish a
threaded C++ standard library or compiled-thread publication. See
[guest memory profiles](../../../docs/guest-memory-profiles.md).

Host build/run code belongs to `src/engine/test/java-runtime/compiler-probes.py`.
The generated `probes/browser.json` stages the exact same guest modules and WAST
through the existing production-worker harness:

```sh
node src/html-rt/test/guest-session/worker.cjs \
  build/html-rt/bash.html build/aux/java/probes/browser.json
node src/html-rt/test/guest-session/worker.cjs \
  build/html-rt/bash.html build/aux/java/probes/atomic-browser.json
node src/html-rt/test/guest-session/worker.cjs \
  build/html-rt/bash.html build/aux/java/probes/word-wait-browser.json
node src/html-rt/test/guest-session/worker.cjs \
  build/html-rt/bash.html build/aux/java/profile-probes/profile-shared-browser.json
node src/html-rt/test/guest-session/worker.cjs \
  build/html-rt/bash.html build/aux/java/tls-probes/tls-template-browser.json
```

`test-java-tls-template` compiles actual native-TLS C and C++ modules, explicitly
exports their linker metadata/initializer and checks separate template copies
with 123 canonical WAST assertions (124 with the worker launcher). It covers
initialized/zero-filled values, alignment, template reuse, independent module
bases and sleep/resume, plus automatic main TLS observed by a compiled C
constructor exactly once. Alternate copies still use fixed probe buffers and
explicit initialization; this does not establish guest pthreads. The selected native
TLS direction and remaining per-module context work are recorded in
[guest-tls.md](../../../docs/guest-tls.md).

The private `make -C src/cli-rt thread-lifecycle` gate separately compiles
`tls-context.c` as C and C++, automatically discovers and initializes candidate
TLS during internal thread admission, and checks real emitted TLS accesses and
C frames across evaluator switches. Its browser C counterpart uses the same
generated guest bytes.
Prepared per-module contexts and automatic secondary-thread initialization work;
main-thread startup now initializes preloaded templates before startup hooks,
libc bootstrap and constructors. The public lifecycle gate is separate below.

The internal arena backend now allocates guarded stacks and aligned TLS from
the process address space, charges committed backing, and transfers ownership
to a TID. Internal automatic creation runs linker templates on the candidate's
evaluator through ordinary yield/resume before returning its handle. The C/C++
ownership probe and private live-import lifecycle cases cover this path.
The production driver uses the same template contract for resumable main-thread
startup and exec. Complete TLS lifetime and thread-safe libc remain incomplete;
see [guest-tls.md](../../../docs/guest-tls.md).

`test-java-pthread` builds the shared CRT trampoline, a C executable and a C++
DSO, then checks public create/return/exit/self/equal/join/detach, requested
stack/guard/detach attributes, stable 64-bit IDs, suspended stack locals,
independent TLS/errno, DSO unload protection and one process-constructor call.
Its 125 canonical observations plus ten raw profile/signature rejection checks
pass natively; `pthread-browser.json` adds the launcher assertion for 136 checks.
The standalone consumers also accept `--java-pthreads` to compare complete
binary output with the native command. See [guest-threads.md](../../../docs/guest-threads.md)
for wire types, commands and remaining synchronization/libc/cancellation work.

`test-java-mutex` builds a C executable and C++ DSO with four contending
workers. Its 98 canonical assertions cover mutex ABI, static initialization,
attributes, error-checking/recursive behavior, busy destruction, wrong-owner
unlock, real/expired timeouts and protected updates across sleeps. It also
runs both memory-provider scenarios and the baseline ABI/atomic/word-wait
probes. `pthread-mutex-browser.json` adds its launcher assertion for 99 checks.
Use `--java-mutexes` with the offline Bash and standalone consumer gates to run
the same guest bytes. Other libc synchronization remains open.

`test-java-allocator` runs 66 canonical assertions over a fragmented heap and
four C/C++ workers performing 16 rounds of allocation, payload verification,
reallocation, aligned splitting, calloc and reclamation. It checks independent
errno and reuse after thread teardown without further heap growth. Its `pthread-allocator-browser.json`
scenario adds the launcher assertion for 67 checks. Shared heap mutation uses
an allocation-free static mutex and private engine scopes, deferring peer
threads/caught handlers across opcode pumps while preserving host interruption
and other processes. Native/browser private scope checks force these scheduler
boundaries separately; see [guest threads](../../../docs/guest-threads.md).
Use `--java-allocator` with the offline and standalone consumer gates for the
same compiled guest bytes. The remaining global-state libc audit is still open.

`test-java-stdio` runs 138 canonical assertions over recursive stream locking,
grouped records, shared line reads, global flush/close concurrency, logical
input offsets, error-message TLS and pipe-backed blocking I/O. Two 128-KiB
writes retain complete records across pipe backpressure. Its
`pthread-stdio-browser.json` scenario adds one launcher assertion. Use
`--java-stdio` with the offline and standalone consumer gates for these bytes.
Shared stdio locks survive waits without retaining a process-wide registry or
mutation scope; output remains eager. Remaining global-state synchronization,
deferred cancellation and fork reinitialization still need their own gates.

`test-java-exit` runs 130 canonical assertions over concurrent C/C++ process
exit registrations, serialized and recursive finalization, registration from
a callback's helper thread, a compiler-emitted DSO destructor and normal-exit
callbacks. Its `pthread-exit-browser.json` adds the launcher for 131 checks;
`legacy-exit-browser.json` has 22 checks over the same single-thread provider
semantics. Use `--java-exit` with the offline and standalone consumer gates.
`exit-admission-browser.json` adds 12 assertions plus its launcher: return
from main and explicit exit must drain accepted callbacks, reject registration
after sealing, and complete a flush blocked on the registrar's stream lock.
The standalone consumers also compare its 16 observation bytes with native.
Registry metadata uses a short mutex/mutation scope; a separate recursive
dispatch owner spans resumable callbacks without blocking registrations.
DSOs stay loaded until explicit finalization in this gate. Automatic unload
finalization/pinning and deferred cancellation remain separate work. Shared-v1
provides `pthread_atfork` callback ordering and child repair for known libc
locks; broader child-state consistency remains open in the implementation plan.

`test-java-environment` runs 106 compiled assertions over concurrent C/C++
readers/writers, stable copied values, borrowed-vector/duplicate handling,
errno, both allocation-failure steps, bounded heap reuse and quiescent
fork/exec inheritance. Legacy adds 27 assertions. Use `--java-environment`
with the offline/standalone gates; their scenarios add one launcher assertion
each. See [guest environment](../../../docs/guest-environment.md) for lifetime,
direct-access requirements and the remaining fork/cancellation boundaries.

`test-java-libc-state` adds 130 compiled assertions over TLS scratch, fixed
locale/domain ownership, bounded UTC conversion, serialized rand and exclusive
temporary files. Legacy adds 31 assertions; scenarios add one launcher each.
It also runs the native C entropy capability probe under ASan/UBSan. Use
`--java-libc-state` with the offline/standalone gates, including the actual
Blob worker entropy injection. See [libc state](../../../docs/guest-libc-state.md)
for pointer lifetime, UTC/locale limits and remaining ownership work.

`test-java-credentials` adds 114 compiled C/C++ assertions over process-owned
IDs/groups, concurrent group and hostname updates, privilege checks, shared-memory
permissions and fork/exec inheritance. Legacy adds 115 assertions; scenarios add
one launcher each. Use `--java-credentials` with the offline/standalone gates.
See [guest credentials](../../../docs/guest-credentials.md) for ownership,
scalar ABI, hostname fixture semantics and remaining permission work.

`test-java-accounts` runs 107 compiled C/C++ assertions over owned immutable
passwd/group/service fixture records, TLS result structs, concurrent lookup and
shared enumeration, with exhaustion rollback/recovery and interned-value reuse.
Its worker scenario has 108 assertions; the legacy companion has 88. Use
`--java-accounts` with the same gates for native/standalone output parity.
See [guest accounts](../../../docs/guest-accounts.md) for lifetime and API limits.

`test-java-resource-limits` runs 136 compiled C/C++ assertions over kernel-owned
NOFILE/NPROC/STACK/FSIZE limits, descriptor admission, stack-size rejection,
file-size enforcement, privilege transitions, failed creation and fork/exec
inheritance. Its worker scenario has 137 assertions; legacy public and
raw-boundary checks contribute 47 (48 with the launcher). Use
`--java-resource-limits` for browser/standalone parity over 536
observation bytes.
See [guest resource limits](../../../docs/guest-resource-limits.md) for the
versioned wire layout and remaining unsupported resource classes.

`test-java-conditions` adds 128 compiled C/C++ assertions over process-private
wait/notify, clock attributes, absolute deadlines, dynamic mutex binding and
destruction/reuse. It also builds a private staged provider with controlled
park/reacquisition gates and runs 61 assertions plus a detected late-publication
negative control. Worker totals are 129/62, with standalone 504/236-byte parity.
Use `--java-conditions` and `--java-condition-schedules` with their corresponding
build directories. See [guest conditions](../../../docs/guest-conditions.md)
for scope, schedule instrumentation and the remaining cancellation work.

The scenarios include 28, 24 and 16 canonical assertions respectively, plus the
existing launcher assertion in each. These worker gates do not replace actual `file://` browser
acceptance when runtime semantics change. To use an existing native sanitizer
frontend:

```sh
make -C src/aux test-java-abi WASM_RUNNER=../../build/cli-rt/wasm-sanitize
```

On hosts where LeakSanitizer cannot run under tracing, set
`ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1`; this preserves the
address/undefined-behavior checks and does not establish leak coverage.

Read [the capability audit](capabilities.md) for the current gaps and the
evidence needed to freeze the threaded ABI, and the
[pinned reference-port review](reference-ports.md) for reusable build ideas
and Emscripten dependencies that require WASTE implementations.
Production `java`, `install-java` and `test-java` targets, installer/wizard
registration and reproducible corresponding-source distribution are implemented.

[Guest thread metadata](../../../docs/guest-thread-metadata.md) documents the new shared-v1 query, actual
HotSpot stack/identity acceptance, full-width common IDs and remaining VM
thread lifecycle verification.

The [Zero primitive gate](../../../docs/active-java.md#atomic-zero-copy-and-cooperative-pause)
checks element-atomic overlap and cooperative pause. The installed JVM's selected
safepoint/GC profile is verified in [Zero safepoints](../../../docs/guest-java-safepoints.md).

`test-java-thread-limit` runs the command API with a 16-thread cap and Java
workers parked until creation exhausts the host quota. It requires a `limit`
outcome, the thread-slot diagnostic, exactly 16 peak records and no post-limit
marker, then runs Java again under the same cap.
`test-java-thread-limit-browser` runs the same probe in the offline Chromium
Blob worker. Results go under `build/engine/logs/` as
`embedding-java-thread-limit-command-results.json` and
`embedding-java-thread-limit-browser-results.json`.

The external JNI gate also runs `JavaExternalJniProbe yield`. Its native
constructor publishes a readiness byte and waits with the guest atomic wait
primitive until Java writes a release byte. Java observes a competing
`System.load` caller parked behind the JDK per-library `ReentrantLock` before
releasing initialization, then checks one constructor execution and JNI value
73. The native, direct command and offline-browser external JNI targets include
this scenario alongside the original concurrent load and JNI-root/GC probes.

`JavaJniBlockedGcProbe handles` adds three simultaneous native callers under a
16 MiB Java heap. Each native call creates 192 arrays and retains them through
local handles, globals or weak globals. Java keeps only weak observations after
publication. The native callers then make a nested Java/native/Java transition
and park in the deepest Java callback while their peer collects. The probe
requires all 192 weak-only referents to clear, all 384 strongly retained arrays
to remain readable at both ends, and every referent to clear after native
frames and global references are released. Local frames span multiple handle
blocks and include a nested PushLocalFrame/PopLocalFrame promotion. The three
deepest callbacks take normal, JNI-cleared and JNI-rethrown exception paths
after collection. Java verifies the rethrown throwable's identity and every
path's completion. Nine bytecode null checks must recover as
`NullPointerException` before the workers start. After returning from the
callbacks, all three callers publish readiness and park in native atomic
waits. Their peer forces a second collection phase and verifies the roots
again before notifying them. Native content checks and handle release occur
after both phases. The existing native,
command-API and browser external-JNI targets include this
mode. The command/browser reports are
`embedding-java-jni-handles-{command,browser}-results.json` under
`build/engine/logs/`.

`JavaExternalJniProbe dependency-yield` loads a JNI parent that imports
`java-loader-provider`. The provider uses the same explicit wait/release
handshake, and the parent constructor checks the provider is fully initialized
before recording its own execution. Java requires one provider constructor,
one parent constructor and JNI value 73 after both loaders join. The targets
build `java-dependent-jni.so.wasm` and `java-loader-provider.so.wasm` alongside
the primary fixture; the provider mounts under `/usr/lib/waste/shared-v1/` for
normal shared-profile dependency discovery.

`test-java-loader-unload` uses a JNI controller to open and close a separate
DSO. Its compiler-registered destructor publishes readiness and suspends until
Java releases it. A peer starts a same-path reopen while close is pending;
the probe then checks close success, a fresh handle and module state, stale
handle rejection, and exactly one destructor event per close.
`test-java-loader-unload-browser` runs the same case through the direct command
API and actual offline Chromium, followed by `java -version` in the same
runtime. These are explicit JNI loader calls. Automatic JDK class-loader
unloading and JNI_OnUnload have a separate gate below; interrupted teardown
recovery remains open.

The target links [waste-dso-crt.c](../libc/waste-dso-crt.c), which exports the
engine teardown hook `__wasm_call_dtors` and drains compiler C/C++ exit
registrations with `__cxa_finalize(&__dso_handle)`. The hook must be exported
when linking the DSO. A raw LLVM shared object containing only a compiler
`destructor` attribute registers a callback without supplying this hook; it
cannot safely unload before process exit. Adoption by other DSO build profiles
and callback lifetime enforcement for such unadapted objects remain open.

The OpenJDK target compiler now selects this CRT automatically for shared
links (`-shared` or `-Wl,--shared`). `test-java-dso-profile` checks both C
destructor attributes and a C++ global-object destructor via the installed
Java unload probe, a nonempty TLS template and normal executable startup.
`test-java-dso-profile-browser` adds direct command and actual offline Chromium
acceptance for the C++ artifact and subsequent Java reuse. Toolchain profiles
retain actual TLS metadata; empty synthetic templates are omitted so a module
without TLS can load after JVM threads start. Other DSO producers still need
the corresponding adaptation.

`test-java-classloader-unload` runs normal JDK automatic native-library
unloading through two collectable class loaders. Each collection must clear
the class/loader weak references, invoke JNI_OnUnload once and suspend the
C++ destructor until Java releases it. Reload observes fresh native state.
`test-java-classloader-unload-browser` adds direct command and actual offline
Chromium coverage plus Java reuse. The expected total is two JNI_OnUnload
callbacks and two destructor completions; all three runtimes pass.

The automatic class-loader gate now first requires rejection of an unadapted
C++ shared object, then replaces its bytes at the same guest path with the
CRT-linked object and performs both unload cycles. Standard `env`/`libc`
`__cxa_atexit` and private `__waste_dso_atexit` imports require a function
`__wasm_call_dtors`, and every lifecycle
hook must have type `() -> ()`. The C engine lifecycle gate checks these
contracts natively under ASan/UBSan and in offline Chromium with
`make -C src/html-rt thread-lifecycle-browser`.

The DSO CRT also resolves ordinary `atexit` calls locally and scopes them to
the module's finalization identity. Its private data byte gives an otherwise
data-free module its own data-base identity. `test-java-dso-profile` checks
nonzero module storage and no shared `atexit` import for its C/C++ targets.
Explicit unload and both automatic class-loader cycles require exactly one
plain callback after each waiting destructor. Native, direct command and
actual offline Chromium pass (`build/java-dso-atexit-*.log`). The CRT now passes
the original typed callback directly to libc's private scoped registrar, which
retains both callback code and the declared module home. The compiler-profile
gate adds separate home/provider DSOs, 453 canonical assertions, six
observation streams (204/112/132/352/312/624 bytes), isolated plain-only/C++-only
registrations, overlapping process/home finalization, full lease-pool recovery
and malformed import checks. Its browser target checks all six streams
through standalone, worker and offline Chromium APIs. Evidence is in
`build/aux/java/dso-profile/report.json`, its `exit-scope/sanitize-report.json`, and
`build/engine/logs/embedding-exit-scope-browser-results.json`.
The termination case exits or cancels two nested finalizers, checks cleanup
with a stack-backed argument, TLS/key order and complete lease-pool recovery.
The common libc dispatcher retires abandoned static callbacks and recursive
lock ownership before cleanup. Empty static drains and private custom thread
bindings retain their previous contract. Other DSO profiles need adaptation;
arbitrary callback argument storage, repeated termination inside a termination
handler and full failed-teardown recovery remain open.


The scoped-profile gate also repeats cancellation requests during cleanup,
TLS and key destruction after normal return, explicit exit and cancellation.
The committed exit keeps its saved result, starts destruction with cancellation
disabled, retires pending/wait interests and ignores further delivery until
termination ends.
The 80-assertion companion checks all stages, join values, stack arguments and
full callback-pool recovery; it produces 312 bytes. Direct repeated
`pthread_exit` from a termination handler remains unsupported.

The 158-assertion fork cancellation companion checks disabled and pending
state from a noninitial caller, atfork prepare changes, independent delivery,
vanished peer requests and a fork during cancellation cleanup. The child
retains the canceled origin/result, finishes cleanup/TLS/key destruction and
recovers all transient callback leases. Its 624 bytes are also included by
`--java-exit-scope`; kernel wait records are not copied with the logical
cancellation-point scope. See [cancellation](../../../docs/guest-pthread-cancellation.md)
for the native-libc reference and the limits of multithreaded child repair.

The expanded stream/charset/JAR profile and test boundaries are documented in
[Java I/O acceptance](../../../docs/guest-java-io.md). `test-java-jars-browser`
runs all archive cases through bounded command and offline-browser sections;
software RSA verification has its own per-section deadline and timing report.

Selected upstream Open POSIX and jtreg standalone-main acceptance, source pins,
licenses, original expectations, adaptations and explicit skips are documented
in [upstream-tests.md](upstream-tests.md). Run `test-java-upstream` and
`test-java-upstream-browser` after explicit source acquisition.
