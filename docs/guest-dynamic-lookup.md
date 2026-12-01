# Guest dynamic symbol lookup

Both guest libc profiles use the same engine-owned lookup implementation.
`RTLD_DEFAULT` searches the active process root first, then startup/runtime
providers in registration order, then dynamically published global groups.
Each new group's members append in breadth-first dependency order; modules
already global keep their earlier position. Physical dependency-first module
registration does not determine this search order. DSOs opened with `RTLD_LOCAL` remain
available through their explicit handles; reopening one with `RTLD_GLOBAL`
promotes its retained dependency group for default-scope lookup. The complete
bounded graph is validated before any visibility flag or user reference
changes. Promotion takes no additional dependency references and remains in
effect while each module is retained, including after the global reopen's
user reference closes or another caller reopens it locally. Fork inherits
private visibility and order; child-only promotion or reload does not affect
the parent. Publication validates the entire graph and order capacity before
committing flags, ranks or references, without allocating. A module loses its
rank at final retirement, so a fresh group receives a fresh order. This follows
the group update in [glibc's loader](https://raw.githubusercontent.com/bminor/glibc/master/elf/dl-open.c).
Engine-owned startup providers remain
process-visible. `dlopen(NULL, flags)` acquires a reference to
that process namespace. Repeated opens share an opaque handle and increment its
reference count; the final close retires that handle without unloading the root.
Fork copies the references and guest data privately. Exec starts with no such
references.

Fresh `dlopen` dependencies stay local while their parent initializes. The
root records pending global intent across yields and commits the group's
visibility after its hooks succeed; a failed unpublished parent cannot
silently promote an existing local provider. Prepared executable namespaces
remain isolated and publish their complete startup group after relocation,
before running constructors. Dependency edges are recorded with the stable
owner before guest hooks, so a constructor may reopen itself globally and
promote its full group without rerunning initialization. Explicit completed
reopens retain their effects; constructor side effects are not rolled back.

An ordinary DSO handle searches that DSO, then its retained dynamic dependencies
in breadth-first order. Direct dependency order follows the recorded import
edges; each stable library slot is visited once, including in a diamond.
Declared `dylink.0` NEEDED paths precede additional named-import edges; paths
are deduplicated while preserving their first position.
Local dependencies are visible through this handle without becoming visible
to `RTLD_DEFAULT`. The handle contract excludes unrelated global modules.
The dependency array has a fixed declared-search prefix and a suffix of
additional interposition-provider interests. Named lookup, relocation traversal
and promotion follow only the prefix; ownership release processes the entire
array. Retaining an interposed provider does not expose its unrelated exports
through the consumer's handle. The prefix remains fixed across constructor
suspension, and fork copies both roles privately.
The bounded worklist has no heap allocation and follows fork's private library
catalogue. Invalid, retired or failed dependency edges fail without publishing
an address. Each slot is visited once, including in a declared cycle.
This ordering follows the dependency search list used by
[glibc](https://raw.githubusercontent.com/bminor/glibc/master/elf/dl-deps.c)
for its [named-handle lookup](https://raw.githubusercontent.com/bminor/glibc/master/elf/dl-sym.c).
Function lookup returns a
nonzero slot in the process's shared function table. Repeated lookup preserves
pointer identity, including after fork. Admission respects the table maximum;
allocation or capacity failure leaves the result unpublished. Data lookup
accepts immutable i32 address exports, adds the owning DSO's memory base and
checks address overflow. Absolute symbols do not receive the base adjustment.
An exported mutable or non-i32 global is not a data address.

The application/DSO loader checks `dylink.0` export metadata before allocating
regions or running module initialization. Hidden, local and undefined symbols
are excluded from lookup. Dynamic TLS addresses require a separate ABI and are
unavailable; a TLS offset must never be returned as an ordinary data address.
Core WAT/WAST custom sections retain their usual ignored-section behavior.
Linking with `--export-all` can deliberately promote hidden input symbols; the
loader follows the resulting module's export table and metadata.

`waste_kernel.dlsym_v2(handle, name, length, output)` has four i32 arguments and
an i32 status. Zero means success, including a valid address of zero. Errors
are negative guest errno values and leave the output word unchanged. The
output mapping is prepared before lookup can mutate the function table. Names
are bounded and cannot contain embedded NUL bytes. The legacy three-argument
`dlsym_v1` import remains available for installed binaries, with its original
ambiguous zero result and rejection of a zero handle.

The public wrapper consumes this separate status and address. `dlerror` records
a generic error, is consumed once, and survives successful calls until consumed.
Its state is thread-local in shared-v1. Lookup leaves `errno` alone; the existing
failed `dlclose` convention sets `EINVAL`.

## Limits and remaining loader work

PIC loading discovers declared NEEDED paths and named imports through the active
profile's library search path. Before running a new constructor, it captures all
new sources and checks decoding, dynamic metadata, memory-profile compatibility,
finalizer contracts, function bodies and lifecycle hook signatures. The body and
declaration pass uses private placeholder imports and cannot run Wasm start code
or guest hooks. Missing inputs, invalid code or hook signatures, and cycles
of explicit Wasm instance dependencies reject before constructor side effects.
Linker-declared NEEDED cycles can use already materialized external
dependencies and deferred PIC bindings between their members. The subsequent
dependency-ordered stage links real instances, applies active segments and
reserves their memory and table space, including actual GOT allocations.

A DSO's Wasm start function runs after typed import matching, GOT resolution,
hook validation and registration of its stable owner. It precedes the data
relocation and constructor hooks. A guest `dlopen` activation resumes a
yielding start function without repeating its body. A start trap retains the
failed owner and reports a terminal loader error. The ordinary Wasm
instantiation entry points still run start as part of instantiation.

The group shares an undo journal through all real links. A failure restores
applied data and element segments on borrowed objects, memory and table growth,
GOT slots, region reservations, linker allocations and existing provider
reference counts. Restoration keeps borrowed object addresses and the
identity of shared backing pages. The loader releases the journal after every
link succeeds. Each existing instance retains its fixed graph. A new
consumer takes its provider interests after the group has stable handles and
before resolving deferred PIC imports or running any hook.

Source plans own immutable bytes across initializer yields and release them on
completion, failure, cancellation retirement or process reclamation. Competing
roots that overlap a captured new path wait on that dependency while preserving
their requested root and activation identity. A completed dependency newly
admitted by an unfinished group stays reserved until that group releases its
source plan. Existing warm providers stay available through each importing
member's reference. Members awaiting initialization reject handle lookup and
close. The root activation retains the group and its hook cursor across yields.
Each importer records stable provider handles and holds a
reference for every distinct dependency; final importer unload runs its
destructor, removes its publication, then releases dependencies in reverse
order. A pre-publication dependency failure releases references acquired by
that attempt. A cycle of explicit Wasm instance imports returns `ELOOP`.
An initializer failure after publication keeps the existing terminal
failed-image owner and its guest side effects. This provides dependency
lifetime for deferred PIC cycles and for explicit function imports and mutable
global imports, shared-memory imports and table imports. Same-path guest
callers wait while a load or unload transaction is active. Broader concurrent
publication and failure recovery remain open. The lifecycle fixture verifies
mutable-global aliasing, shared-memory writes visible through the provider,
and an imported table call into provider-owned code. Each importer retains its
provider until close. An imported exception tag resolves to the identical
provider tag object and retains its owner through importer close.
Before an overlapping or same-path guest load parks, the loader follows the
current owners of blocked dependency paths. The request that would close a
wait cycle returns zero through `dlopen_v1` and leaves the constructor's
outer activation in control. Acyclic callers wait for the owner to finish
or retire. A distinct root that needs a provider being unloaded can wait
for that provider and take a fresh source snapshot after notification.
Cancellation also marks a completed new member failed if it retains a failed
initializer through a declared or relocation dependency. An independent
completed provider remains usable.

Final close handles cycles from both declared dependencies and retained
provider interests. The loader subtracts internal ownership from
reference counts, traces outside roots and identifies the affected unrooted
component. Admission validates the complete graph before changing references;
active calls, foreign importers, callback interests and thread-finalizer bindings
can refuse teardown without consuming the requested reference. Every member
stays published until all group destructors finish. Stable-handle journals retain
hook and dependency-release cursors across yields, including a yielding outside
provider's teardown. Hooks run in deterministic reverse postorder; no ELF order
within a cycle is promised. Publication is removed before engines are freed.
Ordinary final close retains a terminal failed image if a hook fails or
leaves live callbacks or active members. Non-cancellation owner removal also
leaves a terminal image. Process discard releases those engines without
reentering guest hooks. Forked graphs reclaim privately.

Deferred `pthread_cancel` can interrupt a nested provider destructor or a
cyclic close. Once the canceled thread's evaluator is discarded, the loader
can reclaim the whole close immediately when its remaining releases need no
guest calls. A later guest `dlopen` of the interrupted close's root can take
ownership of the saved cursors and run any pending destructors. Its own
evaluator can yield and resume those hooks while peers wait for the same
path. The journal skips an interrupted destructor and retains any committed
releases. A callback pin or a suspended call can defer retirement until a
later retry. Fork and checkpoint refuse a close journal with pending work.
An interrupted direct singleton destructor still retains its failed image
until process teardown.

The remaining integration work includes broader relocation and interposition
coverage, cross-module exception propagation, multi-memory/table profile
combinations, cyclic explicit Wasm imports and compiled/JVM reentry coverage.
The private lifecycle gate verifies imported
tag identity and ownership, yielding direct destructors, reverse dependency
release and successor ownership during interrupted close. It also covers
resumable constructor loading.
The default-process handle implements the current process-visible namespace;
this does not establish complete POSIX or ELF loader semantics. Guest `dlopen` can resume a yielding
constructor through its stateful engine activation; direct host loader calls
without such an activation still cannot wait. Existing callback and
function-import code leases remain covered by
[callback code lifetime](guest-callback-lifetimes.md).

## PIC relocation scopes

`GOT.mem` and `GOT.func` use the same ordered process scope as default lookup:
the process root, startup/runtime providers, then previously published global
groups. The current consumer's own public definitions and retained dependencies
follow, with dependencies visited breadth-first. An unrelated local library is
outside this scope. Hidden/local self definitions bind internally before global
search; hidden/local/undefined definitions in other modules cannot satisfy the
reference. Explicitly unsupported TLS addresses fail rather than becoming static
data addresses.

Data bindings require an immutable i32 address export, honor absolute-symbol
metadata and reject relocation overflow. Function bindings publish the selected
provider's typed guest function in the shared table. Both data and code owners
gain a retained dependency interest before consumer publication; duplicate
interests are avoided and the existing unpublished-load rollback releases them
on failure. Closing a provider's user handle leaves its consumers valid.
Bindings remain fixed when another library is promoted globally; later consumers
use the updated scope. Fork copies bindings and guest data privately.

The compiled self-interposition case explicitly marks its definition with
default visibility. Wasm Clang otherwise emits a hidden, module-relative
reference, which does not pass through a GOT import. Runtime lookup does not
rewrite those local instructions. This distinction is verified against emitted
code and a native reference built from the same source.

The group links in dependency order and binds bare C and GOT imports after
the staged exports are available. Existing global precedence and the
consumer's own scope are searched first. A miss can then reach the group's
root and declared dependency closure in breadth-first order. A bare import
excludes the consumer itself so a host wrapper cannot call itself by name.
The linker validates the selected Wasm function type and uses the same
target for its paired `GOT.func`. The group's starts run first, then data
relocations, then constructors, each in dependency order. A constructor can
therefore see shared-memory data initialized by a parent's Wasm start.

## Remaining relocation contract inventory

The completed L1 binding contracts below remain acceptance requirements as
the loader gains broader transaction and compiled integration support.

| Binding path | Current implementation | Required next evidence |
| --- | --- | --- |
| Group relocation | Dynamic groups search ordered globals and the consumer's declared scope before group fallback. Executable startup links its declared graph in one journal. Linker-declared cycles admit stable internal interests after materialization and before PIC binding. Compiled parent, sibling and cyclic bindings match ELF. | Audit cycles that require mutually instantiated explicit Wasm externs separately. |
| Executable/provider lifetime | Initial startup and exec replacement adopt one image interest per declared dependency or selected loaded provider. It covers data-only GOT relocations, named imports and legacy aliases. Fork copies interests with the private graph. Replacement and reaping release the old image and its provider graph. Both WAST runtime startup paths keep a process interest in bootstrap libc. | Exercise interruption beyond startup binding as part of L2. |
| Direct imports | Eligible bare PIC `env` functions use the selected relocation scope. The linker checks the actual Wasm type and makes paired direct and GOT calls share their target. Legacy libc aliases, explicit providers and preferred host bindings retain precedence. A missing compiler-declared weak address is zero and a direct call traps. A present provider is typed and retained. | Preserve these results during interrupted-load and teardown recovery. |
| Dependency/visibility metadata | Runtime preparation reads actual `dylink.0` NEEDED entries before extending the graph with named imports. It validates memory, table and symbol metadata, including weak import records, target architecture and runtime path records. The resolver uses profile-specific VFS roots and rejects wasm64 PIC relocations. | Keep this guest loader ABI distinct from general ELF discovery. |
| Group region/table admission | Declared regions are projected before materialization. Real linking then reserves the full group's memory and function-table space, including forward GOT slots, within declared bounds. Unpublished failures restore earlier materialization. An unpublished synthetic startup provider may select the executable's table profile. | Constructor-time additions use the normal capacity checks. Complete lifetime rules before reusing retired ranges. |

Use the [WebAssembly tool conventions](https://github.com/WebAssembly/tool-conventions/blob/main/DynamicLinking.md)
to identify the selected compiler's PIC import/relocation metadata. Its dynamic
linking ABI is still evolving; do not assume WASTE's explicit module namespaces
are interchangeable with an ELF global symbol namespace. Native ELF references
can establish the intended C interposition behavior, while compiled guest probes
must establish the corresponding WASTE binding and ownership contracts.
Cancellation and interrupted publication/teardown cases also remain in L2.

Provider-interest reclamation covers both a back-reference to a parent and
a cycle of declared dependency references.
Private checks cover both real forward linking and directly constructed
ownership graphs, including a full 32-engine cycle, outside releases, fork,
callback guards and failed teardown. The compiled two-library fixture also
checks constructor access to peer data, an outside handle keeping the cycle
alive, destructors calling both peers and fresh state after reload.

## Verification

`make -C src/aux test-java-zero-lookup` compiles C++ with the actual configured
HotSpot toolchain and a C caller against legacy libc, plus the shared and
legacy lookup DSOs, a generated PIC dependency pair and a compiled scope graph
with constructor-reopen and failed-import variants for each libc profile.
The base 166 shared and 102 legacy canonical WAST assertions cover root
precedence, named/default pointer identity, relocated
writable data, hidden/TLS rejection, the actual `pthread_condattr_setclock`
export, concurrent error state, fork isolation, unload, main-handle references,
recursive dependency loading, dependent symbol invocation and local-scope
visibility. New cases distinguish breadth-first order from depth-first and
registration order, check equal-depth precedence, relocated data and pointer
identity, exclude an unrelated global module, preserve child COW data and
exercise diamond lifetime through close and fresh reload. The browser scenario
adds its launcher assertion. Standalone direct, Node worker and offline
file/Blob-worker consumers compare all 656 shared and 400 legacy observation
bytes to native execution. Those base streams fail 45 observations per profile
with the saved pre-fix engine. Native ASan/UBSan matches every expected word.
The `promotion` companion adds 82 assertions per profile and two 320-byte
streams. It checks child-only promotion, sticky visibility, provider retention
through diamond teardown, constructor self-reopen, failed global-load isolation
and promotion of an already-local subtree during a fresh global load. Each
fresh local reload becomes local again after the previous group is released.
Run the companion through the same `--java-zero-lookup` consumer option.
Native and sanitizer execution match every promotion word; standalone, worker
and actual offline Chromium match both 320-byte streams. The saved engine
before promotion fails 21 observations per profile. A second saved engine
with promotion but stale registered-module discovery fails three observations:
direct-command children cannot reload after unloading their inherited group.
Discovery now excludes null retired fork bindings while retaining the parent's
canonical registration. The Bash exec path and direct-command path are both
covered. Evidence is under `build/aux/java/global-promotion` and in
`build/java-global-promotion-*.log`; the combined browser report is
`build/engine/logs/embedding-exit-scope-browser-results.json`.
Real Java JNI constructor waits, dependency-only method resolution, GC during
a blocked native call, and two automatic class-loader unload cycles with reuse
also pass through native, command-API and actual offline Chromium consumers
with the final promotion/discovery changes.
Use `--java-zero-lookup=build/aux/java/zero/lookup-probes` with those consumers.

The `global-order` companion adds 66 assertions and 256 observation bytes per
profile, bringing the combined gate to **564 native assertions** (565 with
the Bash browser launch) at that checkpoint. It distinguishes a parent's definition from its
dependency, direct siblings from deeper providers, earlier global groups from
new groups, and an earlier local sibling from its new group's search order.
It also verifies main-handle lookup, earlier global function/data precedence,
sticky retained-provider order, fresh local reload and private forked-child
retirement/global reload. The native ELF reference compiles the same provider
sources and runs five fresh host processes; its search observations agree with
the canonical WAST. Host `RTLD_DEFAULT` may retain providers, so guest retirement
expectations are tested separately rather than inferred from host `dlclose`.
The former engine fails 12 assertions in each profile. Native, ASan/UBSan,
standalone direct, Node worker and actual offline Chromium now pass; private
lifecycle checks cover promotion-order overflow without partial publication.
The reference receipt is `build/aux/java/zero/lookup-probes/host-reference/report.json`;
the regression logs are `build/java-lookup-global-order-*.log`. The aggregate
`build/aux/java/global-order-audit-report.json` records source/artifact identity,
all six real Java/JNI cases in native and offline Chromium, and installed-corpus
acceptance. These include concurrent loads, yielding direct/dependency
constructors, dependency-scoped methods and blocked/concurrent JNI GC. This completes
global `dlsym` order for the tested contract, not general relocation interposition.

The `relocation` companion adds **81 assertions and 316 bytes per profile**,
bringing the combined gate at that checkpoint to **726 native assertions**
(727 with the Bash browser launch). It checks unrelated-local exclusion for data/functions,
root definitions, explicit default-visible self interposition, earlier globals,
function/data pointer identity, retained providers after user close, failed-load
isolation, stable old versus new bindings after promotion, private fork bindings
and breadth-first data/function selection in a diamond. Six native-reference
scenarios built from the same provider sources agree with the canonical WAST.
The saved pre-fix browser engine fails 108 observations in the current scenario;
the fixed native, ASan/UBSan, standalone direct and Node worker gates pass.
Actual offline Chromium agrees on all eight observation streams and browser
Bash passes all 727 assertions. The build checks exact GOT import sets in all
14 fixture variants, preventing a compiler-local reference from masquerading
as a relocation test. All six Java/JNI compatibility cases and automatic
class-loader collection with two yielding unload cycles pass in native and
offline Chromium; a following Java command also succeeds.
Private checks additionally cover hidden/local self binding, rejected foreign
visibility/undefined/TLS exports, mutable/wide/wrong-kind data, absolute addresses,
overflow, function leases and corrupt/full dependency worklists. The native
lifecycle gate records 3,695 checks. Evidence is in
`build/aux/java/relocation-audit-report.json`, `build/java-relocation-*.log` and
the lookup probe's reference report.

The `group` companion adds **52 assertions and 200 bytes per profile**; the
combined gate now has 830 native/sanitizer assertions and 831 in browser Bash.
It verifies actual linker-declared dependencies, direct/address-taken identity,
retained owners, pre-constructor missing/malformed dependency rejection and a
constructor replacing a later library's source. The admitted group keeps its
captured bytes; fresh loading observes the replacement. Two native ELF reference
scenarios agree on binding, identity, constructor count and replacement values;
they do not impose ELF sibling-constructor order on the guest. The former browser
engine completes setup but fails 66 assertions. The updated engine passes all
ten observation streams in standalone/Node and actual offline Chromium.
Private gates additionally check metadata ordering, borrowed-name bounds,
alignment and memory rounding, overlapping-root dependency waits and snapshot
reclamation after resume, initializer retirement and raw host teardown.
Whole-group materialization, warm-provider admission, forward bindings and the
remaining inventory above stay open. Evidence is in
`build/aux/java/group-audit-report.json` and `build/java-group-*.log`.

The standalone `table-admission.wast` system fixture adds 16 public boundary
assertions without changing the combined lookup gate's count. The old browser
engine completes setup but fails nine assertions. Native/sanitizer, production
worker and actual offline Chromium pass; private native, browser-Wasm and
Chromium gates pass 3,796 checks. They cover aggregate declared capacity,
exact-bound retry, startup profile selection, existing GOT-slot reuse and
provisional provider-interest rollback after refusal. The current native/browser
Java/JNI and automatic unload gates also pass. See
`build/aux/java/table-admission-audit-report.json`. Complete group reservation
and unpublished region/table rollback remain required.

`src/vfs/root/test/engine-regressions/default-lookup.wast` owns 24 raw boundary
assertions, including successful address zero, unchanged output on error,
invalid output before table growth, pointer identity, main-handle retirement
and incompatible import signatures. Private C lifecycle checks additionally
exercise bounded allocation, malformed metadata, visibility flags, absolute
symbols, unsupported TLS, maximum tables, cloned table ownership and terminal
loader failure. The ASan/UBSan thread-lifecycle gate also loads a dependent
PIC module through its transitive provider, checks that the provider remains
owned until importer unload, verifies recursive release, and confirms a
two-module explicit import cycle fails without publishing either module.
The declared cycle fixture verifies late rollback and same-store repair.
The lifecycle gate also verifies
mutable-global and shared-memory aliasing, table calls into provider code,
exception-tag identity and ownership, same-path initialization and unload
waiters, reload after a completed dependency unwind, direct and nested constructor resume, direct and
reverse-dependency destructor resume, and owner-thread removal for suspended
load and unload hooks. The shared browser C lifecycle artifact runs the same
cases. Production Java direct and imported-provider constructor suspension
are covered below; broader dependency graphs and yielding-unload cases through
Java remain open.

Private C checks additionally traverse all 32 library slots with duplicate
edges and a synthetic cycle, reject oversized counts and invalid/retired/failed
edges, and preserve failed output and refcounts. These metadata guards do not
change public cycle admission. The current lifecycle gate passes 3,566 checks
under native sanitizers, Node and actual Chromium; allocation-failure coverage
remains 3,026 checks. Evidence is in `build/java-dependency-lookup-*.log`,
`build/aux/java/dependency-lookup`, the lookup-probe report and browser JSON.

## Production Java constructor suspension

`JavaExternalJniProbe dependency-scope` exercises named dependency lookup in
the installed JVM. It loads a parent that exports no JNI methods, then calls
native value and constructor-count methods exported only by its imported
provider. The host fixture audit checks the absent parent JNI exports and
exact provider signatures, avoiding a parent forwarding stub that would hide
the lookup requirement. Native and compact command-API runs return 73 and one
constructor; the saved pre-fix engine raises `UnsatisfiedLinkError` on the same
class and DSOs. This is included by `test-java-external-jni` and its browser
counterpart, alongside constructor suspension and blocked-call GC regressions.
Actual offline Chromium passes the same dependency-only JNI resolution and
the complete external-JNI suite, with only file and Blob requests. Its report
is `build/engine/logs/embedding-java-loader-dependency-scope-browser-results.json`.

`JavaExternalJniProbe yield` enables a constructor in the external JNI fixture.
Java precreates its control files; the constructor publishes readiness and
suspends with `memory.atomic.wait32` until Java writes the release marker. A
second Java thread attempts the same `System.load` path while initialization is
pending. The probe requires that peer to be `WAITING` with a non-null park
blocker and neither load completed before release. The pinned JDK uses a
per-library `ReentrantLock`, so this peer waits at the Java registration layer;
it does not demonstrate a second Java activation reaching the engine loader.
After release, both loads join, the constructor count is one and the JNI
method returns 73. The installed native external-JNI gate passes this case and
the existing JNI root/GC checks. This complements the C lifecycle fixtures
that exercise engine-level same-path waiters and dependency unwind.

The direct command API and actual offline Chromium Blob worker also pass the
yielding-constructor case. The browser records only its `file://` page and Blob
worker request, with no host exceptions or worker errors. Reports live under
`build/engine/logs/embedding-java-loader-yield-command-results.json` and
`build/engine/logs/embedding-java-loader-yield-browser-results.json`. Broader dependency graphs and resumable destructor transactions through Java,
cancellation
beyond the existing C cases, and full loader failure recovery remain open.

The `dependency-yield` mode moves the waiting constructor into a separate
provider imported by the JNI parent. The provider is discovered through the
normal shared-v1 library directory, without an explicit Java load of that
provider. The parent constructor calls the provider to check initialization
completed before it starts, and Java verifies one execution of each constructor
and JNI value 73. Installed native and direct command gates pass this nested
resumption case; the direct report is
`build/engine/logs/embedding-java-loader-dependency-yield-command-results.json`.

Offline Chromium also passes this dependency case without external requests or
host/worker errors. Its report is
`build/engine/logs/embedding-java-loader-dependency-yield-browser-results.json`.
Both reports record 12 peak threads and the exact provider-once/parent-once
completion marker. Broader dependency graphs, provider release and yielding
unload through Java remain separate requirements.

## Compiler-registered DSO destructors

`src/aux/libc/waste-dso-crt.c` supplies `__wasm_call_dtors` for a DSO using
compiler C/C++ exit registrations. Link this PIC object into the shared object
and export the hook. It calls `__cxa_finalize(&__dso_handle)` while the engine
still owns the module code, table entries and dependencies. Registrations are
claimed before callbacks execute, so the normal libc continuation can suspend
and resume a destructor without invoking it again. Modules with their own
teardown hook must provide the corresponding finalization semantics.

The Java JNI unload fixture exposed why the CRT is needed: its raw LLVM
destructor attribute registered an atexit callback but supplied no loader hook.
The first close returned success without running it, and process exit trapped
on the cleared callback slot. The target now links the reusable CRT and the
installed native probe passes: a Java thread closes the target while its
destructor waits for a Java release file; a peer starts reopening that path.
After release, close succeeds, the peer obtains a distinct fresh handle, the
old handle fails lookup, and two closes produce exactly two destructor events.
The constructor count is volatile so compiler folding cannot hide repeated
initialization. The installed guest compiler and automatic JDK class-loader
unloading are covered below.

The direct command API and actual offline Chromium also pass the explicit JNI
unload case, then run `java -version` successfully in the same runtime. Both
record 12 peak threads in the unload case and nine during recovery; Chromium
records only the offline page and Blob worker requests and no host errors.
Run `make -C src/aux test-java-loader-unload` or
`make -C src/aux test-java-loader-unload-browser`. Evidence is in
`build/java-loader-unload-native.log` and the command/browser JSON reports
under `build/engine/logs/embedding-java-loader-unload-*.json`. Broader
dependency unwind through this Java path, interrupted
teardown recovery and callback lifetime enforcement for raw objects missing
the DSO CRT remain open.

## OpenJDK compiler shared-link profile

The OpenJDK target driver recognizes `-shared` and `-Wl,--shared` and selects
the DSO CRT automatically, exporting `__wasm_call_dtors` instead of linking
application/main startup objects. The CRT object and shared flags belong to
the immutable compiler profile. Older profiles reject shared links with an
explicit regeneration diagnostic. Executable links retain their application
CRT and pass a separate startup regression.

LLD can synthesize empty TLS metadata even for a module without TLS. The driver
reads the linked immutable `__tls_size` under the normal Wasm input bounds and
relinks empty-template modules without those synthetic exports. Real TLS
templates keep their exports and engine checks. The loader prepares and
initializes late independent templates through its checked TLS admission path.

`make -C src/aux test-java-dso-profile` verifies C destructor attributes and C++
global-object destructors through actual shared links and the installed Java
unload/reopen probe. It also preserves a four-byte TLS template and executes
an ordinary application CRT. Native evidence is
`build/aux/java/dso-profile/report.json`. The C++ artifact passes the direct
command API and offline Chromium unload/recovery probe through
`test-java-dso-profile-browser`, with only the page/Blob requests and no host
errors. Other DSO producers and lifetime enforcement for raw objects without
this adaptation remain open.

## Installed guest compiler shared links

`install-clang` packages the legacy-profile `dso-crt.o` alongside `crt1.o`.
The driver selects the DSO object for `-shared` and `-Wl,--shared` when
using the installed configuration. It exports the constructor and
destructor hooks, keeps caller-supplied exports, and forwards the relocation
hook when the linker defines one. Executable links use the application CRT.
Raw linker recipes and custom compiler configurations supply their own CRT
and link options.

The installed linker reserves `__dso_handle` for the DSO being built.
A C destructor attribute emits a weak reference to this identity, which
must agree with the local address that the CRT passes to `__cxa_finalize`.
A provider's exported identity is excluded from shared-link symbol resolution
so LLD synthesizes the DSO's own identity. The ordinary installed Clang
package test opens a C and a C++ DSO together, verifies that closing the C
DSO leaves the C++ DSO callable, and repeats the load with fresh handles.

## Automatic JDK class-loader unloading

`JavaClassLoaderUnloadProbe` defines a native-owning class with a collectable
class loader and invokes its native value method through reflection. All
strong class/loader references leave the interpreted helper frame. Collection
clears both weak references and drives the JDK Cleaner path, including
`JNI_OnUnload` followed by the compiler-registered C++ destructor. The
destructor waits for a release file while the Java main thread verifies that
its completion event has not been written. After release, another distinct
loader loads the same path and observes fresh native state (73), then
collection repeats both callbacks and the explicit wait. Exactly two events
from each callback are required. No explicit dlclose controller is used.

`make -C src/aux test-java-classloader-unload` passes in the installed native
JVM. The direct command API and offline Chromium Blob worker also pass and
then run Java successfully in the same runtime; both record ten peak threads
for unloading and nine for recovery. Chromium records no external requests
or host/worker errors. Reproduce with `test-java-classloader-unload-browser`;
results are `build/java-classloader-unload-native.log` and
`build/engine/logs/embedding-java-classloader-unload-{command,browser}-results.json`.
Broader dependency unwind, class-loader races and interrupted cleanup recovery
remain separate acceptance requirements.

## Finalization admission contract

Dynamic libraries importing `__cxa_atexit` or the private
`__waste_dso_atexit` registrar from `libc` or `env` must export a function named
`__wasm_call_dtors`. The engine checks this requirement before
allocating guest module regions or table slots, so a missing hook cannot leave
a compiler registration pointing at code later removed by dlclose. All
exported lifecycle hooks (`__wasm_apply_data_relocs`, `__wasm_call_ctors`,
`__wasm_call_dtors`) must be functions of type `() -> ()`. A wrong kind or
signature fails before constructors and publication; references to code in
the rejected image are cleared and the original process remains usable.

The lifecycle fixture covers absent, non-function, parameterized and
result-bearing teardown hooks, unchanged region allocation for early rejection,
constructor suppression and continued guest execution. Native ASan/UBSan,
Node/browser C and actual offline Chromium each pass 3,459 lifecycle checks.
The browser gate is `make -C src/html-rt thread-lifecycle-browser`; evidence
is `build/engine/logs/embedding-thread-lifecycle-browser-results.json` and
`build/java-finalizer-admission-native.log`. The older exit-registry worker
now links the shared DSO CRT and its native gate passes.

The automatic class-loader probe also stages a real C++ shared object without
that CRT, requires rejection, writes the adapted bytes to the same guest path
and then verifies both automatic unload cycles and Java reuse. Native, command
API and offline Chromium pass this sequence without host errors or external
requests. Logs are `build/java-finalizer-admission-*.log`; the class-loader JSON
reports record the `unadapted rejected` completion marker.

The OpenJDK target compiler selects the DSO CRT for `-shared` and forwarded
`--shared` links. The CRT's hidden `atexit` binding scopes ordinary
registrations to that DSO's `__dso_handle`; the private libc registrar records
the original `void ()` function directly during selective finalization. A private byte forces module
storage even for an otherwise data-free DSO, so the linker-provided data-base
identity remains distinct. The compiler-profile fixture checks nonzero module
storage (eight bytes in the linked fixture), no remaining shared `atexit`
imports, a four-byte TLS template and executable startup. The explicit and
automatic Java unload probes require one plain callback after each suspended
C++ destructor, then repeat after reload. Native, command API and actual
offline Chromium pass; see `build/java-dso-atexit-*.log` and
`build/aux/java/dso-profile/report.json`. Other DSO producers still need CRT
adoption. Shared libc now retains the original callback code and declared home
for both C++ and plain exit registrations. Published pending work scoped to a
valid CRT home is drained during close; running and unpublished work refuses
close. The engine checks the drain before unpublishing the image and retains a
failed image if interests remain. See [scoped exit registrations](guest-callback-lifetimes.md#scoped-c-and-c-exit-registrations)
for cross-DSO ownership, overlapping finalization, exact private import types
and the remaining cancellation/recovery limits.

## Package DSO producers and exception integration

The libcrypto and libncurses recipes now link the same `waste-dso-crt.c` as
compiler-produced shared libraries. OpenSSL's ordinary exit registration binds
to the CRT's scoped registrar. Both recipes retain their package export policy
and explicitly export the constructor/destructor hooks. The ncurses source list
also includes `resizeterm.c`, required by its emitted `GOT.func.resizeterm_sp`
reference. `test-java-package-dso` exercises initialization, cross-library use,
finalization, stale-handle rejection and reload (14 native assertions).
`test-java-package-dso-browser` runs the same contract through the actual offline
Bash page (15 assertions including launch), retaining host-error and network
checks. Custom raw linker recipes still supply their own lifecycle contract.

Cross-module exception references preserve their owning instance through
arguments/results, imported tables, globals and GC containers. Fork rebinds
references and tags in the cloned graph rather than depending on an intermediate
parent's lifetime. The canonical `engine-regressions/cross-module-exceptions.wast`
covers typed and opaque payloads, rethrow, tail calls and null/uncaught errors.
The private lifecycle probe adds retained globals across two fork generations,
producer retirement, repeated suspension before an imported throw, and an exnref
local surviving repeated yields before return to its provider. Native sanitizers,
browser Wasm and offline Chromium passed 4,233 lifecycle checks at that milestone.

Exception-object IDs now come from a nonrecycled sandbox counter. References
to an unloaded object's owner trap even if the allocator reuses that address.
Tag identities use the same admission counter and travel with the error and
captured object; typed catches compare those identities without dereferencing
the retired producer's tag. A receiver-owned exception from an indirect call
therefore remains usable after the tag provider retires, including across fork.
An exhausted counter rejects capture or module tag admission without wrapping.
The lifecycle gate now passes 4,248 checks in native sanitizers, browser Wasm and
offline Chromium; restoring the former ID/tag behavior fails five checks.
The public canonical fixture also passes all 13 assertions natively and in
offline Bash. See `build/aux/java/exception-identity/audit-report.json` for
current identity and evidence. The broader loader/JNI requirement audit remains
open.

The real Java dependency-unload fixture adds a C++ parent and a separately
compiled C++ provider to the JNI controller. Java releases the parent hook,
observes the provider hook blocked after parent finalization, and checks that
both the close and competing same-path reopen remain pending. The parent calls
the still-live provider during its destructor. Both libraries then reload with
fresh value 73 and finalize exactly once on the second close. Native execution,
the command API and actual offline Chromium pass, followed by Java reuse.
Reproduce with `test-java-loader-dependency-unload` and
`test-java-loader-dependency-unload-browser`. Receipts are
`build/engine/logs/embedding-java-loader-dependency-unload-{command,browser}-results.json`.

The [loader requirement audit](java-loader-audit.md) records late independent
TLS admission after peers exist. The loader validates and prepares each
thread's storage before guest hooks, initializes every copy before constructors
and retains failed ownership after hook entry. The compiled pthread and Java/JNI
gates check actual late loading; private schedules and allocation injection
check rollback, aliases, fork, exec and reclamation. See
[late library TLS](guest-tls.md#late-library-admission) and
`build/aux/java/late-tls/audit-report.json`.
