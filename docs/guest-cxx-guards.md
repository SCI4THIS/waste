# Guest C++ local-static guards

The OpenJDK Zero overlay implements Clang's Itanium local-static guard ABI for
the selected wasm32 shared-v1 profile. Its first guard byte is zero until the
initializer publishes completion. The aligned first 32-bit word holds either
zero, a pending state whose low byte remains zero, or the completed value one.
Waiting threads sleep on that word and retry after wakeup. Release publishes
with release ordering; acquisition reads with acquire ordering. Each active
initializer belongs to a guest thread, with nested initialization tracked in
the thread's TLS. Recursive initialization of the same guard terminates with
SIGABRT.

A registered guest cleanup resets a claimed guard if its initializer exits via
`pthread_exit`. Guard claims join the same engine admission barrier used by
`pthread_once`: a fork by another thread waits for active initializers, while
fork from an initializer is rejected by the existing barrier policy. Cleanup,
state publication, wakeup and barrier accounting use the engine's mutation
scope. Allocation or an unexpected kernel failure terminates the process;
there is no silent fallback to unsynchronized initialization.

`make -C src/aux test-java-zero-cxx-guard` compiles real C++ local statics and
runs the canonical guest WAST assertions through Bash. It covers a waiting
thread, fork admission (including a fork by an initializer), nested guards,
initializer thread exit and retry, explicit guard abort, and recursive
initialization. Set `WASM_RUNNER` to the sanitizer runner
for native sanitizer coverage. The same guest binary and assertions can run in
the production browser session. This is a profile-specific component of the
unfinished JVM, not a complete C++ runtime or proof of Java startup. Exception
unwinding is disabled in this target; cancellation, exhaustive signal
interleavings, and dynamically unloaded initializer ownership are not covered
by this probe.
