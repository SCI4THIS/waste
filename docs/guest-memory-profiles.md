# Guest memory and provider profiles

The C guest ABI has two memory profiles. Both use the same shared libc sources,
kernel imports and function namespace; their Wasm memory import types differ.
They are separate installed artifacts. `shared-v1` is a shared-memory build
profile with a [pthread lifecycle subset](guest-threads.md), not a claim that
libc is thread-safe. It replaces the legacy mutex no-ops with real ownership,
contention and timed locking. Compile shared
guests with `WASTE_SHARED_MEMORY_V1` defined: lifecycle declarations select
64-bit TIDs/32-byte attributes and eight-byte-aligned mutex objects. See
[guest threads](guest-threads.md) for the supported synchronization subset.

| Profile | Build output | Installed library paths |
| --- | --- | --- |
| `legacy` (default) | `build/aux/libc/libc.so.wasm` | `/lib/libc.so.wasm`, `/usr/lib/libc.so.wasm` |
| `shared-v1` | `build/aux/libc/shared-v1/libc.so.wasm` | `/lib/waste/shared-v1/libc.so.wasm`, `/usr/lib/waste/shared-v1/libc.so.wasm` |

Build and install explicitly:

```sh
make -C src/aux LIBC_PROFILE=legacy libc
make -C src/aux LIBC_PROFILE=shared-v1 libc
make -C src/aux LIBC_PROFILE=legacy install-libc
make -C src/aux LIBC_PROFILE=shared-v1 install-libc
make -C src/aux test-java-memory-profile
```

Each profile owns separate objects, dependency files and staged math support.
The shared build adds `-matomics -mbulk-memory -ftls-model=local-exec` and links shared memory with an
explicit wasm32 maximum. Its libc import permits up to 65,536 linear pages;
an executable may select a smaller maximum. The installer checks the actual
memory import type, rejects the wrong profile before publication and preserves
mode 0644. `vfs.py install --component libc --libc-profile shared-v1` selects
the alternate paths. HTML packaging reads these installed files without
building or reinstalling either profile. The existing wizard/default libc
targets retain the legacy profile.
Shared libc's errno is compiler TLS; its initializer and size/alignment/base
exports participate in automatic main/secondary-thread startup. Legacy errno
and the legacy pthread type/declaration profile remain unchanged.

A compiled shared executable must use the same target features for all input
objects, including CRT and DSOs, and link with `--import-memory --shared-memory`
and an explicit `--max-memory`. Its typed `env.memory` import selects the
shared process profile. The equivalent `waste-runtime.memory` import also
selects it for authored executables. An unshared runtime memory import selects
legacy. Standalone language modules with their own memories retain ordinary
Wasm behavior; this profile mechanism concerns the process resource provider.

Selection happens before loading executable dependencies. Only a fresh,
unpublished synthetic resource provider may acquire the selected sharedness
and maximum. Conflicting imports, memory64 process imports and impossible
limits fail explicitly; this ABI is wasm32. Instantiation retains strict Wasm
sharedness/address-width/limit matching. It never coerces an existing provider
to make an incompatible module link. Linear-memory maxima remain separate
from the existing sparse POSIX virtual-address reservations.

For a shared process, named libraries resolve only under
`/usr/lib/waste/shared-v1/` and `/lib/waste/shared-v1/`. Missing providers fail
without a legacy-directory fallback. Legacy processes retain `/usr/lib/` and
`/lib/`. Logical import names such as `libc` remain unchanged. Other memory-using
DSOs need matching artifacts in the selected directory. Absolute `dlopen`
paths are permitted, but opposite memory types fail before guest library
regions, table growth, active segments or constructors can modify the process.
A memory-neutral DSO may serve either profile.

Exec prepares the replacement in its private namespace. Failure preserves the
old profile, providers and sibling continuations. Commit publishes the new
graph; a process may exec an image of the other profile. Fork preserves the
calling process's memory type, maximum and provider namespace. A child's
profile remains valid if its parent later switches profiles through exec.
Wasm sharedness is independent of POSIX shared-page backing: these profiles
use engine-owned C pages in one execution worker and require no host
SharedArrayBuffer or cross-origin isolation.

`test-java-memory-profile` installs both current provider artifacts and runs
canonical compiler/ABI WAST over actual C executables and DSOs. Each profile
rejects an opposite-profile DSO, then completes its matching mixed-signature
calls, blocking callbacks and unload. The shared DSO is compiled as C++ with
an atomic counter. Generated production-worker scenarios are under
`build/aux/java/profile-probes/`. To exercise them in an actual offline page:

```sh
make -C src/html-rt bash-html
node src/html-rt/test/offline-browser.cjs --page=bash \
  --java-memory-profiles=build/aux/java/profile-probes
```

These are compiler/provider graph gates. They do not establish independent
compiled thread stacks, TLS initialization, concurrent libc safety, C++ guard
initialization, deferred cancellation or publication across actual guest
threads. Independent thread/TLS and allocator acceptance have their own gates
in [guest threads](guest-threads.md); the remaining work is tracked in
[active-java.md](active-java.md).
