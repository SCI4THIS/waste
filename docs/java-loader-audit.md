# Java loader requirement audit

This audits the two stage-4/5 loader items in [the active Java plan](active-java.md),
including requirements retained in its implementation history. Updated
2026-11-27. The two loader items are complete for the declared guest contract,
including late admission of independent TLS templates after peers exist.
Concurrent libc/fork admission remains workstream K. This audit does not
substitute for whole-checkout final acceptance.

The private cases below live in `src/engine/test/thread-lifecycle.c`, run by
`make -C src/cli-rt thread-lifecycle` and
`make -C src/html-rt thread-lifecycle-browser`. Their current native sanitizer,
browser Wasm and Chromium receipt has 4,297 checks; allocation refusal/retry has
8,629 checks, including all 102 measured late-TLS load allocations. See
`build/aux/java/late-tls/audit-report.json` for current artifact identities and
`build/aux/java/exception-identity/audit-report.json` for the earlier identity
comparison. Compiled fixture results must be refreshed when their source,
compiler, provider or engine changes.

| Required contract | Implementation and explicit cases | Current disposition |
| --- | --- | --- |
| Typed function, global, memory, table and tag imports retain actual providers | `native_load_module_internal` binds checked externs and retains owners. `test_library_dependency_lifetime` checks mutable data, memory aliases, provider table calls, tag identity and last-close release. | Covered by private native/browser gate. |
| Global, named and relocation scope; promotion and interposition | Ordered process/group traversal and separate search/provider interests in `store.c`. Compiled lookup/scope/promotion/global-order/relocation/group fixtures test both libc profiles against ELF, with private malformed-edge/visibility/type guards. | Native lookup refresh passes 878 WAST assertions. Forward/weak/startup/cycle refresh passes both profiles. Browser streams have a separate current run. |
| Complete sources, validation and capacity before guest hooks | Group preparation captures metadata/code and validates hook types. `test_library_group_validation`, `test_group_table_admission`, `test_library_group_link_rollback` and declared-cycle staging refusal sweep check failure, rollback and retry. | Covered by private native/browser gate and compiled forward fixtures. |
| Group forward binding and dependency graph ownership | Full linking journal precedes starts/relocations/constructors. `test_library_group_forward_bindings`, `test_declared_library_cycle`, `test_weak_pic_imports` and compiled forward/weak/cycle probes check calls, data, pointer identity and teardown. | Covered; a cycle of mutually required explicit Wasm instances rejects with `ELOOP` before guest hooks. |
| Unique thread-aware initialization across yields and reentry | Stateful guest activation is keyed by caller/thread/depth/token. `test_resumable_library_constructor`, `test_resumable_dependency_constructor`, `test_overlapping_library_plans` and `test_competing_constructor_loads` cover same-path waiters, overlapping roots, two/three-party wait cycles and canceled actors. | Covered by private gate; real Java direct/dependency constructor suspension also has acceptance. |
| Interrupted initialization preserves completed work and failed ownership | `test_abandoned_library_initializer` and `test_cancelled_library_initializer` cover ordinary and cyclic groups, waiter wakeup, failed parent/provider interests and independent-provider reuse. | Covered; guest effects already performed are not rolled back. |
| Resumable unload and competing reopen | `test_resumable_library_destructor`, `test_resumable_dependency_destructor`, cycle teardown and outside-release cases retain stable handles/cursors across hooks. | Covered by private gate and real JNI close/reopen. The new Java dependency case checks both teardown stages. |
| Interrupted nested/cyclic close and successor ownership | `test_cancelled_dependency_destructor`, `test_resume_interrupted_close`, and abandoned/cycle cases check EBUSY, active callbacks/calls, partial hook completion, successor cancellation, reload and final references. | Covered by deterministic private schedules. A successor never reruns an abandoned partial hook. |
| Terminal hook failure does not free escaped code | `native_store_library_hook` retains the failed image/error; `test_library_teardown_failure` and `test_stopped_process_library_reclamation` distinguish successful finalization from fatal/raw disposal. | Covered; an unusable partial teardown remains retained until image disposal. |
| Callback code/home ownership and CRT finalization | `test_exit_callback_scope`, `test_callback_home_dso`, constructor ownership, scalar/callback pins and finalizer-contract cases check registration, drain, busy refusal and failure. General compiler drivers and production libcrypto/ncurses recipes link the DSO CRT. | C/C++ compiler profile, package DSO and Java unload gates pass. SDK-wide installation remains blocked by the separately tracked OpenSSL declaration/provider mismatch. |
| Cross-module Wasm exception propagation and lifetime | Canonical `cross-module-exceptions.wast` plus `test_cross_module_exceptions` cover imported/private tags, payload/reference transport, containers, yields, retirement, address reuse, two fork generations and ID exhaustion. | Covered by current native/browser identity audit. |
| Executable startup, fork and exec ownership | Startup shares the group journal and adopts image interests. Legacy-alias/startup/table/exec-namespace cases and compiled executable probes check ordering, binding, rollback, image replacement and private child release. | Covered; concurrent libc/fork admission beyond these loader cases remains workstream K. |
| Independent TLS DSO loaded after peers exist | The loader prepares one arena per existing thread before hooks, updates aliases, initializes checked templates before constructors and tracks module/TID ownership. Private schedules cover storage refusal/retry, invalid writes/context/traps, alias groups, future threads, reaping, fork and peer exec. | Covered by current private gates and compiled pthread/C++ destructor and real Java/JNI late-TLS gates: 13 native WAST assertions, 14 direct/worker/offline browser checks, plus Java isolation/new-thread/reload acceptance. Post-hook failures retain the failed image; pre-hook failures roll back. |

## Java and compiler boundary

The real external-JNI suite covers same-path registration, yielding direct and
dependency constructors, dependency-only JNI lookup, GC during a blocked native
call and concurrent nested JNI handle-table GC. Automatic class-loader unloading
checks raw-object rejection, two `JNI_OnUnload`/C++ teardown cycles and reload.
`JavaLoaderUnloadProbe dependency` adds a parent and separately compiled provider:
Java releases the parent destructor, observes the provider destructor suspended
after parent finalization, and requires both close and competing reopen to remain
pending. Exact parent/provider event files and fresh value 73 establish one
initialization/finalization per load; the old handle must fail after close.

`test-java-loader-dependency-unload` builds the C++ DSOs with the normal DSO CRT.
The probe's separate compiler configuration admits the exact signature inspected
from its actual provider; it does not broaden OpenJDK's production import policy.
`test-java-loader-dependency-unload-browser` runs the same class/DSOs through the
command API and actual offline Chromium, followed by Java reuse.

The selected HotSpot build uses `-fno-exceptions` (generated `spec.gmk` and actual
object command lines); the separate threaded libc++/libc++abi profile also disables
C++ exceptions in `src/aux/clang/runtime-threaded.cmake`. The plan's cross-module
engine exception requirement is tested as Wasm exceptions above. These profiles
do not supply a C++ exception runtime. Java exceptions remain interpreted JVM
behavior and are exercised by the JNI/GC suite. No host C++ exception mechanism
implements cancellation or engine continuation.

Current refreshed logs: `build/java-l3-loader-audit-{native,forward,jni-native,
jni-command,jni-chromium,binding-command}.log` and
`build/java-l3-dependency-unload-{native,command,chromium,compat-native}.log`.
The native lookup log also records an invalid subsequently requested Make target;
its ten completed WAST runs are lookup evidence only. The direct forward probe
has its own successful full rerun. An earlier forward run had a VFS snapshot
read failure; its exact cycle invocation subsequently passed, followed by that
full rerun. Neither discovery failure is counted as a loader acceptance pass.
