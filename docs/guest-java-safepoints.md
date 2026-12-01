# Zero safepoints, roots and Java faults

This audit covers the WASTE OpenJDK Zero/Serial-GC profile pinned in
`src/aux/java/sources.json` (JDK revision
`ccb06ed8ec75927d88ff859a9198a7ea72f698b6`). The target disables JIT, JFR,
JVMTI and native sampling services in `src/aux/java/zero/build.py`. Ordinary
Java exceptions and VM handshakes remain enabled.

## Source audit

| Requirement | Implementation |
| --- | --- |
| Interpreter safepoint polling | Upstream `bytecodeInterpreter.cpp` uses `RETURN_SAFEPOINT`, which calls `SafepointMechanism::should_process` and enters the VM. Repository patch `0084-waste-bytecode-backedge-safepoints.patch` adds this check on negative branch offsets, including tight Java loops. |
| Handshake acknowledgement | `safepointMechanism.inline.hpp` reads the thread polling word with acquire ordering. Pending global polls or per-thread handshake operations enter the normal safepoint machinery. |
| Native transitions | `zeroInterpreter_zero.cpp` publishes its last-Java-frame anchor before entering native state. Return uses `_thread_in_native_trans`, checks safepoint/suspend conditions, processes them, and returns to Java state before resetting the anchor. |
| Suspension | `JavaThread::java_suspend` and `java_resume` delegate to `HandshakeState`. `do_self_suspend` waits on its monitor in `_thread_blocked`. The WASTE build excludes `suspendedThreadTask.cpp` and POSIX crash-protected sampling. It provides no native register-context suspension API. |
| Polling pages | Common initialization reserves protected/unprotected polling pages and stores their addresses in thread metadata. Zero's executed interpreter checks the polling word; it does not perform the machine-code polling-page loads used by compiled backends. The shared-source accessors also support diagnostics. These reservations do not provide a guest signal recovery mechanism. |
| Null checks | Zero's `CHECK_NULL` explicitly constructs `NullPointerException` through `VM_JAVA_ERROR`. Array, field, invocation and monitor bytecodes use these checks. They do not depend on a native null-address signal. |
| Java stack overflow | Zero checks available Zero-stack words. Patch `0083-waste-zero-evaluator-stack-overflow.patch` also checks the remaining WASTE evaluator depth and reserves 160 frames for normal exception construction. `ZeroStack::handle_overflow` publishes a walkable anchor and throws `StackOverflowError`. |
| C stack guards | WASTE thread records supply guest C-stack bounds and separate guard/TLS pages. `native_process_validate_memory_access` reports guard violations as structured engine memory faults. This protects the guest C stack independently of the recoverable Java stack-overflow check. |
| Fault recovery | WASTE's `vmError_waste.cpp` handles ordinary raised guest signals without a native fault PC or register context. `safefetch_waste.cpp` uses the checked-read import. Evaluator faults remain execution errors; they are not converted into host signal contexts or resumed through native crash recovery. |
| JNI roots | Patch `0071-waste-zero-jni-handle-roots.patch` gives each native entry a `JNIHandleMark`, scoped argument handles and retained argument roots. JNI local frames and global/weak-global tables remain owned by HotSpot. |

Upstream source paths above are under `submodules/jdk21u/src/hotspot/`, with
the interpreter in `share/interpreter/zero/`, transitions in `cpu/zero/`, and
handshakes in `share/runtime/`. Repository patches live in
`src/aux/java/zero/patches/`; target OS/CPU sources live in
`src/aux/java/zero/overlay/src/hotspot/`. Dependency checkouts remain read-only.

## Runtime acceptance

`JavaGcThreadProbe` retains arrays in four monitor waiters, a runnable Java
loop and a sleeping VM-transition worker. Its peer allocates 80 MiB under a
16 MiB heap and forces collection. The unrelated weak referent clears; all
worker roots survive, every worker resumes and joins. This exercises the
backedge poll and native/blocking state transitions.

`JavaThreadSemanticsProbe` verifies interpreted stack traces and peer stack
walks, recoverable `StackOverflowError`, Java exception delivery, monitor and
park/unpark operations, publication and interruption.

`JavaJniBlockedGcProbe handles` adds three concurrent
Java/native/Java/native/Java chains. Native code creates 576 arrays; Java keeps
weak observations and clears its temporary publication array. Each caller
retains 192 local handles, 64 globals and 64 weak globals, exceeding the pinned
32-entry local and wasm32 OopStorage block capacities. The deepest callbacks
park while their peer collects. All 192 weak-only referents must clear; all
384 strong referents must remain readable at both ends. After JNI frame and
global release, every remaining observer must clear.

The three callbacks then take different exception paths: normal return,
`ExceptionOccurred`/`ExceptionClear` in JNI, and `Throw` of the same throwable
back through native cleanup and return. Java checks the rethrown object's
identity and requires all three paths to finish. The native code checks its
handle contents after those transitions. Before releasing its handles, each
caller publishes a readiness bit and parks in a guest atomic wait without
entering JNI or Java. The main thread waits for all three native-state bits,
forces four more collections, and rechecks all weak observers. It then sets
the release word and notifies all native waiters. This proves roots survive
collection while the callers are in native state as well as while they are
blocked in their nested Java callbacks. The final native content checks run
after both phases. Failure cleanup releases both barriers before joining.
Nine additional bytecode cases must
recover as `NullPointerException`: field read/write, virtual/interface calls,
array length/read/write, monitor entry and throwing null.

The existing external-JNI native and browser targets include this mode:

```sh
make -C src/aux test-java-external-jni
make -C src/aux test-java-external-jni-browser
make -C src/aux test-java-gc test-java-thread-semantics
make -C src/aux test-java-command-gc test-java-command-threads
make -C src/aux test-java-command-gc-browser test-java-command-threads-browser
```

Current acceptance passes in native, command API and actual offline Chromium:
GC enrolls 16 peak guest threads, thread/stack semantics 13, and the JNI probe
13. The final two-phase JNI fixture also passes ASan/UBSan and `-Xcheck:jni`
without diagnostics. Browser runs use only file/Blob requests and report no
worker/browser exceptions. Native GC and stack gates pass against the installed
image. Freshly compiled class files match the exercised fixtures; installed,
built and compact launchers match, and repository target inputs match the
staged patch/overlay fingerprint.

The aggregate record is `build/aux/java/safepoint-audit-report.json`, with
artifact identities in `build/aux/java/safepoint-audit-artifacts.json`.
Full logs are `build/java-safepoint-audit-{command,browser}.log` and
`build/java-jni-native-state-{runtime,checked,sanitize,command,browser}.log`.
Per-probe command/browser JSON records are under `build/engine/logs/`.

This audit concerns the selected interpreter and its Java/JNI execution
boundaries. Virtual threads, JIT-generated polling, asynchronous profiling,
native register contexts are outside this profile's acceptance. Fatal command
failure/resource containment has separate [native/browser
acceptance](guest-java-failures.md).
