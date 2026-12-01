# Guest scalar calls

`<waste/scalar-call.h>` exposes `waste_call_scalar(slot, request)` through
`waste_kernel.call_scalar_v1(i32, i32) -> i32`. Guest libc provides the public
wrapper. This is an application capability: ordinary WAST module execution
returns `-ENOSYS`. It does not expose host function addresses.

The version-1 wire structures live in
[`scalar-call.h`](../src/vfs/usr/include/waste/abi/scalar-call.h).
The 24-byte request consists of six little-endian u32 words:

| Word | Meaning |
| --- | --- |
| `version` | 1 |
| `flags` | 0; other values are rejected |
| `count` | 0 through 257 |
| `result_type` | 0 for void, or one scalar tag |
| `arguments` | Guest address of `count` eight-byte descriptors |
| `result` | Guest address of result storage; ignored for void |

Each argument descriptor contains a u32 scalar tag and a u32 guest address.
Tags 1, 2, 3 and 4 represent Wasm i32, i64, f32 and f64. Pointers are i32;
Java longs are i64. The actual guest definition must have precisely the given
parameter types and zero or one matching result. Host imports, vector and
reference arguments, aggregates and multiple results are rejected. The bridge
does not synthesize variadic signatures.

All request, descriptor and value reads are bounded byte copies. Four-byte
aligned i64/f64 interpreter slots work, and byte-aligned scalar storage is
also accepted. Addresses are never rounded down. Floating-point transport
preserves the bit representation, including negative zero and NaN payloads;
arithmetic in the target remains ordinary Wasm arithmetic.

The engine resolves a nonzero slot against the calling process's live guest
table and namespace before dereferencing its owner. Caller and target must
share process memory and the execution controller. A successful admission
copies the entire request and all argument values once. Later writes to that
wire storage or edits to the original table slot cannot redirect the call.
Caller and target code remain retained until completion or abandonment, so
`dlclose` rejects unloading either while the request is active.

The result address is captured at admission and checked for writable storage
before entry. Completion checks permissions again. Removing or replacing any
mapping covering the result permanently invalidates that captured result,
even when another mapping reuses the same address. The target may complete its
side effects, but the bridge returns `-EFAULT` without writing the replacement
storage. Ordinary copy-on-write and changes in permissions do not constitute
mapping replacement.

Calls use ordinary evaluator returns and continuations. Blocking targets,
typed callbacks, nested scalar calls and other runnable threads retain their
own activation state. Internal monotonic import tokens distinguish repeated
calls at the same evaluator depth. A fork copies only its calling thread's
active requests and remaps their caller/target engines into the child graph;
it does not copy peers' requests or the parent's spare cache. Thread exit,
exec, fatal termination and session teardown retire the appropriate requests.
Checkpoint capture rejects active requests.

The process owns at most 1,024 retained request records. Completed storage is
reused without retaining code interests. After the target's evaluator frames
and memory spans are warm, admitting a valid call requires no allocation.
Cold admission or fork can allocate and must roll back on failure.

The return value is zero or a negative error number; the wrapper does not
change guest errno. Invalid version, flags, types or target yield `-EINVAL`;
bad storage yields `-EFAULT`; failed allocation yields `-ENOMEM`; exhausting
request storage yields `-EAGAIN`. Target traps and nonlocal process transitions
propagate through the engine rather than becoming successful scalar results.
The command-session API preserves trap/failure/timeout/cancellation outcomes;
the native CLI retains its existing exit-127 translation for image faults.

## Private Zero libffi adapter

`make -C src/aux java-ffi` builds the pinned libffi type definitions plus
[`backend.c`](../src/aux/java/ffi/backend.c) into
`build/aux/java/ffi/libffi.a`. The authored target/configuration headers and
staging helper live beside the backend. The submodule remains unchanged.
The archive is a private Java build dependency, pending a complete executable
and matching runtime image; it is not an installed general libffi package.

`FFI_WASTE_WASM32` is the default ABI. The adapter supports fixed scalar
signatures, signed/unsigned 8/16/32/64-bit integers, wasm32 pointers, float,
double and void results. Narrow integer arguments are widened to i32 with the
appropriate sign extension. Narrow results occupy a four-byte `ffi_arg`, as
required by the libffi API. A null result pointer discards a nonvoid result.
Unsupported ABI, aggregates, long double, complex types and variadic
preparation return explicit libffi errors. Invalid `ffi_call` use traps.

The audited Zero interpreter uses `ffi_prep_cif` in `interpreterRT_zero.cpp`
and `ffi_call` in `zeroInterpreter_zero.cpp`. Those directories do not use
libffi closure APIs. This profile declares `FFI_CLOSURES=0` and reports closure
size zero; it generates no host machine code, guest trampoline code or JS.
Callbacks in the compiled probe are existing typed guest table definitions.
Audit the eventual native archive closure before extending this finding to a
whole Java image. JVM Java-frame anchors and safepoints remain stage-6 work.

## Verification

`make -C src/aux test-java-scalar` installs the selected libc snapshots and
builds the compiled C/C++ observer with its private archive. Canonical system
WAST checks mixed representations and unaligned storage, 257 arguments,
invalid requests, concurrent/nested blocking callbacks, signal-handler calls,
fork/thread exit, unload refusal, stale targets and replacement mappings.
Private native/browser C probes inspect copied ownership and fork remapping;
native allocation injection covers cold admission, allocation-free warm
admission and every allocation in the measured fork path.

Use `--java-scalar-calls=build/aux/java/scalar-probes` with
`embedding.mjs`, `embedding-browser.cjs` and `offline-browser.cjs`. The direct
and worker consumers compare the native observation stream and check parked
call timeout/cancellation, target traps, unsupported arity and subsequent
reuse. The arity negative control exports its 258-argument definition and
checks its compiled type so compiler argument elimination cannot erase the
boundary under test.
