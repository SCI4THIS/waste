# Review of an existing Zero/WebAssembly port

The [OpenJDK port commit](https://github.com/bmarti44/openjdk/commit/e339656cdd1c9e09aaf1c4ca9a87c399e3df56a7)
by Brian Martin adds an Emscripten OS target and Zero OS/CPU glue. Its parent
is the OpenJDK 21.0.10 release update `97a3d2372d457c5a72413df14bf08cf99545c695`;
WASTE's separately pinned 21u source is newer. The patch touches 51 files
(3,008 additions, 27 deletions). This is a concrete reference patch set,
not a replacement for WASTE's source pin or evidence of WASTE JVM execution.

[reference-ports.json](reference-ports.json) records immutable repository,
commit, blob and build-script hashes. The review inspected the patch inventory,
OS/CPU implementations, atomics/order headers, build/platform integration,
POSIX/shared-header changes and java.base adjustments. All 22 complete added
files reconstructed under `build/aux/java/reference-openjdk/` match their Git
blob hashes. Downloaded commit metadata and build scripts stay under `build/`;
the source submodules were not changed or built. No third-party port code is
copied into WASTE's authored source by this review. Preserve upstream notices,
licenses and attribution in any later adapted patch.

| Area | Reference implementation | WASTE decision and resolving gate |
| --- | --- | --- |
| Target/build | `platform.m4` maps wasm32 to Zero, 32-bit little endian and a distinct Unix OS. Static builds and LLVM archive symbol extraction gain explicit cases. | Reuse this separation as a design reference; author a WASTE target and rebase against the pinned sources. Verify target/compiler feature checks with executable probes. |
| CPU interpreter | `src/hotspot/cpu/zero/` is unchanged; new `os_cpu/emscripten_zero/` supplies OS-specific stack/frame helpers. | Keep the portable interpreter. Audit the WASTE stack/frame and safepoint boundaries instead of importing a native CPU port. |
| Atomics | Four/eight-byte HotSpot operations use compiler atomic builtins; ordering uses compiler fences. | Use the tested Wasm instruction implementation. Add C++/HotSpot builtin and compiled-thread publication acceptance before enabling the Zero atomic header. |
| Thread startup | Detached pthread creation and a monitor handshake wait for the worker's initialized state. | Implement actual pthreads, TLS and condition variables. A worker must initialize and acknowledge startup; ignoring creation failure cannot satisfy JVM acceptance. |
| Stack information | `emscripten_stack_get_base/end` identify each worker's C stack; signal contexts cannot provide a Wasm PC. | Supply checked engine stack bounds and Zero frame information. Do not substitute a host stack, invented PC or guard-page signal recovery. |
| Mapping | Commit/uncommit return success for already backed reservations; protection relies on Emscripten's emulation. | Implement real WASTE reserve/commit/protect/release semantics. These hooks cannot be copied as successful no-ops. |
| JNI and image loading | Generated static symbol dispatch replaces `dlsym`; jimage decompression routes ZIP lookup through the JVM. | Built-in native registration is useful, but external JNI libraries still require real guest loading and checked typed calls. Verify compressed jimage reads and missing symbols. |
| I/O | Java stdin drains an embedder-specific shared ring buffer; native-thread interruption selects a signal without an implemented delivery path. | Use the existing engine VFS/read/readiness path and implement the declared interrupt semantics. Preserve repeat blocking/resume and peer progress. |
| Final hosting | JavaBox's pinned linker enables pthread workers, shared host memory, JS exports and preloaded external assets, and tolerates undefined symbols. | Build a checked guest executable over shared libc with no unresolved capability stubs. Retain the ordinary offline C runtime and its explicit return/resume path. |

The pinned [image-building script](https://github.com/bmarti44/javabox/blob/b8747164c2bd09c6889829bf747d4b7f82784627/build/build-jdk-modules.sh)
uses the host installation's modules, strips native binaries and creates
placeholder libraries. WASTE must generate matching target modules/native
support from its own source/configuration; this script cannot establish that
closure. Its module list is an inventory input, not a required distribution.

The referenced [libffi fix](https://github.com/bmarti44/libffi-emscripten/commit/0b72a27b7cd647eb31f15144dcfeacde864de9f1)
addresses 64-bit JNI values whose byte address is only four-byte aligned:
typed-array indexing had rounded the address down. Its DataView/JS solution
depends on Emscripten and is unsuitable for the engine bridge. Preserve the
underlying requirement: copy scalar arguments/results with bounded byte
readers/writers, accepting valid Zero argument storage without alignment-based
address rounding. Add four-byte-aligned i64/f64 argument/result buffers to the
stage-5 independent bridge probe alongside exact Wasm call-type validation.

To reproduce the reference inspection, explicitly download the commit JSON
from `https://api.github.com/repos/OWNER/REPO/commits/REVISION` using the pins
above into a fresh directory under `build/aux/java/`. Review each file's patch
and blob SHA, and fetch the pinned raw build-script paths from GitHub. Compare
their SHA-256 values with the recorded metadata. This is a manual source setup
operation; ordinary audit/build/install targets must not download references,
execute their scripts or bootstrap inside their checkouts.
