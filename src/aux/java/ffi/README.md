# Private Zero libffi profile

Build with `make -C src/aux java-ffi`. Outputs remain under
`build/aux/java/ffi`; the command does not install a guest library. The pinned
libffi revision and license are recorded in `../sources.json`; staging copies
the upstream LICENSE beside the archive.

`prepare.py` stages tracked upstream sources and renders `ffi.h.in` with the
WASTE target configuration. It copies upstream `types.c` and guards its
closure-size query with `FFI_CLOSURES`, returning zero for this profile.
Upstream `prep_cif.c` and the Emscripten Wasm backend are not compiled.

`backend.c` implements checked scalar CIF preparation. After `java.base-copy`,
the Zero build scans the matching boot JDK modules and generates exact Wasm
function-pointer signatures for their native methods. Matching `ffi_call`
requests use an ordinary `call_indirect` through the process table, keeping
these JNI calls inside the active engine evaluation. Other supported scalar
signatures use the reusable engine bridge through public guest libc. This
fallback remains available for ABI probes and native methods outside the
generated JDK signature set. Aggregate, long-double, complex and variadic
preparation are rejected. Closure APIs are unavailable; the audited Zero
interpreter does not require them. The eventual JDK native-library selection
still needs its own closure audit.

See [the bridge contract](../../../../docs/guest-scalar-calls.md) and
`make -C src/aux test-java-scalar` for acceptance. A passing adapter probe does
not establish a working JVM, JNI Java-frame anchors or safepoint support.
