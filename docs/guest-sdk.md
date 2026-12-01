# Mounted guest C headers

The SDK describes a deliberately partial wasm32 guest ABI. Public
declarations, provider signatures, compiler include closure and selected ABI
probes are checked. This is not full ISO C/POSIX support or an implemented
in-guest compiler; a provider can still be a documented compatibility stub.

## Ownership and installation

Authored guest headers live in `src/vfs/usr/include`. Private libc helpers remain
in `src/aux/libc/include/`; engine and native headers remain in their
own include roots. `waste/abi/posix.h` contains fixed-width guest wire layouts,
not Linux host structures. Public `FILE` is opaque. `waste/wait.h` exposes the
[versioned word wait/wake primitive](word-waits.md), with negative error returns
and absolute monotonic/realtime deadlines. The primitive has its own contract,
separate from pthread cancellation behavior.
The [legacy/shared-v1 memory profiles](guest-memory-profiles.md) have distinct
provider artifacts; shared-v1 provides real mutexes in place of legacy no-ops. The
[native TLS contract](guest-tls.md) includes owned arenas and automatic main/
secondary-thread initialization. The [shared-v1 lifecycle ABI](guest-threads.md)
uses 64-bit TIDs, 32-byte attributes and libc TLS errno; compile with
`WASTE_SHARED_MEMORY_V1` and the matching CRT/provider artifacts. Remaining
loader state locking and cancellation remain separate implementation work.
Shared-v1 also provides [compiler C++ TLS destructors](guest-cxx-tls.md), with
resumable calls and retained code/home DSO ownership.
[Cleanup macros](guest-pthread-cleanup.md) have a four-byte private frame,
reverse dispatch before TLS/keys and preserved stack arguments through v2
finalization; legacy declarations remain unavailable. Shared-v1 [pthread keys](guest-pthread-keys.md) have
generation-safe values, four destructor passes and retained in-flight callbacks.
Shared stream operations have recursive FILE locks and
pinned global-flush snapshots. Shared allocator mutations are serialized by a static
mutex and private engine scopes; the contract is in [guest threads](guest-threads.md).
Shared scratch uses compiler TLS, locale records are immutable, calendar
conversion writes caller storage or thread-local results, and secure entropy
is separate from the serialized rand stream. See [libc state](guest-libc-state.md)
for fixed UTF-8/UTC limits, domain ownership and cross-runtime evidence.
The [large-file ABI](guest-file-offsets.md) selects 64-bit `off_t` with
`_FILE_OFFSET_BITS=64` independently of the memory profile. It provides wide
seek/stream/record-lock interfaces and real positional I/O/allocation while
retaining the default 32-bit offset symbols for existing binaries.
Both profiles provide [dynamic symbol lookup](guest-dynamic-lookup.md) through
typed status/address results, relocated DSO data and process-namespace handles.
Visibility scopes and resumable loader transactions remain separate work.
The OpenJDK host target driver has a shared-link profile that supplies
`waste-dso-crt.c` and exports the resumable destructor hook, with native C/C++
and offline Java unload acceptance. See [DSO compiler profiles](guest-dynamic-lookup.md#openjdk-compiler-shared-link-profile).
The installed guest Clang SDK provides a legacy-profile DSO CRT for shared
links. See [installed guest compiler shared links](guest-dynamic-lookup.md#installed-guest-compiler-shared-links).
The [live task limit](guest-resource-limits.md#live-task-limits) provides
`RLIMIT_NPROC` accounting at fork and pthread creation, scoped to current real
UIDs within one session and independent of retained-record session quotas.

Selected Clang 22.1.8 support headers are installed snapshots under
`src/vfs/usr/lib/waste/cc/include`, with LLVM's license under
`usr/share/licenses/clang`. They supply C11 fundamental headers plus the
checked-arithmetic/count-of extensions used by the pinned Coreutils source.
Their dependencies are selected explicitly, not mounted from a host directory.

Configured ncurses headers are snapshots from `build/aux/libncurses/build/include`.
The adapted upstream `curses.h` lives under `waste/ncurses`; the public wrapper
preserves C11 `bool` while parsing ncurses declarations with the DSO's four-byte
`unsigned` Boolean ABI. Rogue's named legacy build profile intentionally uses
`NCURSES_BOOL` in its own structures. Missing optional/debug/SP functions receive
unavailable attributes without changing the DSO ABI. The manifest records both
upstream and adapted hashes. `ncurses_cfg.h` stays private.

`usr/share/waste/sdk.json` records informational target assumptions, header
origins, compiler version and dependency configuration at installation time.
Recorded hashes describe those inputs; they are not freshness requirements.
The current files in `src/vfs` are authoritative. Edit or add a header/binary
there and native mounting uses it on the next run; rebuild `bash.html` to include
it in the browser package. No metadata refresh or import approval is required.

Explicit provider checks discover current headers and compare actual Wasm
signatures against current libraries and the adapter signatures in
`sdk-api-policy.json`. Their API report is generated under `build/`, not stored
in the mounted SDK as an approval ledger. Source changes do not require a new
source hash. The historical `browser-env` provider label and
`browser_adapter_review` policy key remain for compatibility; they do not
imply a separate native guest ABI or establish full semantic conformance.

Check current public headers and providers with:

```sh
make -C src/html-rt guest-sdk-check
```

Use `make -C src/html-rt guest-sdk-install` only when deliberately refreshing
selected compiler and configured ncurses headers. It uses the available Clang,
generated ncurses headers and compiled guest libc; the target builds libc first.
SDK preparation runs the provider/signature check before atomic publication.
A rejected candidate leaves existing files untouched; edited or additional
files are not rejected for differing from recorded hashes. To refresh a library
and its matching headers together:

```sh
make -C src/aux install-libncurses
```

The SDK installer preserves files outside its explicit copy list. Filesystem
metadata comes from current files; inode IDs are derived from sorted paths.
HTML packaging neither installs headers nor checks SDK provenance freshness.

## Build profiles and ABI

`make -C src/aux sysroot` delegates to
`src/aux/libc/test/sdk/build-sysroot.py`, which copies the mounted public/compiler tree for its
default wrapper. It uses `-ffreestanding -nostdinc -nostdlib`; no host C include
directory or implicit Clang resource path is permitted. Compiler predefined
types/limits, builtin `va_list`, attributes, and `push_macro`/`pop_macro` remain
explicit requirements for a future compatible parser/compiler.

`src/aux/coreutils/cc.sh` adds the separate gnulib/SELinux compatibility
profile from `src/aux/coreutils/include`, plus Gnulib templates staged under
`build/aux/coreutils/include`. Those package-only declarations are not mounted public APIs.
The normal `waste-wasm-clang` wrapper does not force-include them. Implementation
builds may still use their own generated/private configuration headers.
Gnulib locale-object layouts and UTF-32 helpers live only in that profile;
default `locale_t` is opaque. The named Coreutils profile retains inherited
declarations for its own implementations. Rogue opts into its historical abort
binding explicitly; neither exception makes those APIs default capabilities.

The current wasm32 profile has four-byte pointers/int/long, eight-byte
`long long`, `time_t` and `off64_t`, and default four-byte `off_t`.
`_FILE_OFFSET_BITS=64` selects eight-byte `off_t` and its matching interfaces;
see [large-file types and layouts](guest-file-offsets.md). `PATH_MAX` is 256
including the terminator, checked against the engine's pathname storage.
`struct stat` is 128
bytes, `dirent` 280, termios 60, timeval/timespec 16. The engine adapter's
`mmap` offset is explicitly `int64_t`, not legacy `off_t`; addresses and lengths
use unsigned wasm32 values. `MAP_NORESERVE` uses demand backing, and `MAP_FIXED`
supports checked private anonymous replacement. Incoming file/shared fixed
mappings remain unavailable. See [virtual memory](guest-virtual-memory.md).
These are guest layouts, not native Linux declarations.
The spawn attribute/action containers retain their 80/44-byte public layouts;
only copied scalar data crosses the versioned engine boundary. Fresh-image
spawning, supported attributes, file actions and PATH behavior are described in
[guest spawn](guest-spawn.md).
`<waste/memory.h>` exposes a bounded checked four-byte guest read. It returns
EFAULT/ENOMEM with unchanged destination bytes instead of delivering a signal;
see [memory probes](guest-memory-probes.md) for the SafeFetch and fault boundary.
`lseek` uses the shared libc's four-byte `off_t` signature; its internal kernel
call carries an i64 offset. `__fpurge` uses the declared void signature from
shared libc. Both are available through the normal libc link profile.
`abort` uses the engine-owned SIGABRT boundary and terminates the guest while
its host runtime and parent remain alive. Default `assert` traps without a diagnostic or
SIGABRT; `NDEBUG` omits evaluation.

Other unavailable APIs fail on calls or address-taking through Clang's
`unavailable` attribute. Available does not mean fully implemented: examples
include legacy single-threaded mutex helpers and fixed-locale compatibility.
Shared-v1 provides mutex ownership and synchronized exit registrations;
normal exit drains callbacks before flushing streams and closes registration
before termination. Environment setters copy and publish real values;
shared-v1 synchronizes API access and `execv` snapshots. See
[guest environment](guest-environment.md) for pointer lifetime and direct-access
requirements. Sleep uses engine-owned timed waits. Network wrappers return unsupported errors; there
is no host socket or filesystem access. Consult the mounted capability notes.

Signal-set helpers now operate on the public 16-byte, four-word `sigset_t`.
`sigprocmask` implements block/unblock/setmask and old-mask queries;
`sigpending` reports blocked queued signals without consuming them. SIGKILL and
SIGSTOP cannot be blocked by process-mask updates. The compiled C probe checks
this layout and an adjacent canary. Handler delivery remains the engine's
existing pselect/function-index ABI; compiled C handler pointers, sigaction
flags, general delivery on unblock and SELECT handler invocation remain
unverified or unsupported. The capability ledger keeps these limits explicit.

Guest libc and existing CRT/runtime link builders still supply execution.
Mounting these headers does not install a compiler, general-purpose link driver,
or new POSIX capabilities.

## Verification

`make -C src/aux check-sdk` runs
`src/aux/libc/test/sdk/check.py` to check standalone headers, include orders, hermetic
dependencies, ABI sizes/offsets, real Wasm variadic execution and negative
host/private-header cases. Native directory-mount sanitizer tests verify all
mounted bytes/metadata; `src/engine/test/guest-sdk/mounted.wast` checks public presence
and private exclusion in both runtimes. `src/html-rt/test/vfs-browser.cjs` also
compiles with the installed-only sysroot and executes variadic, stat-buffer
canary, signal-set/mask canary and assertion-trap probes through the compiled C engine. The SDK check
rejects every unavailable declaration on address-taking and tests missing
providers, incompatible signatures and malformed signature inputs.

```sh
python3 src/html-rt/tools/audit-guest-providers.py
```

The command inspects declarations and compiles an address-reference probe to
compare actual Wasm signatures against installed libc/ncurses and selected
package providers. `package_providers` in `sdk-api-policy.json` associates
installed `openssl/` headers with `/lib/libcrypto.so.wasm`. Each selected
library's function imports must match its named provider or a reviewed env
binding, including private dependencies without public declarations. A library
cannot satisfy its own unresolved env import merely by exporting that name.
Browser adapter signatures and binding precedence remain explicit. This is
signature/capability accounting, not semantic conformance proof.

Use `--profile=shared-v1` to inspect the matching shared libc and declarations
with `WASTE_SHARED_MEMORY_V1`; the default is legacy. For example:

```sh
python3 src/html-rt/tools/audit-guest-providers.py --profile=shared-v1 --output=build/engine/guest-sdk/providers-shared.json
```

Candidate-tree checks require their own provider files. Header staging selects
its provider tree explicitly rather than silently borrowing missing libraries
from the working checkout. The report records selected paths and digests.
Reviewed application-defined hooks such as `OSSL_provider_init` retain their
exact callback signatures but are distinguished from library implementations.
The IPv6 any-address constant is reviewed libc data with an ordinary linker
relocation; its presence does not imply socket support.

Failed checks return nonzero, keep all diagnostics in the JSON report, and
print a bounded terminal summary. Missing/malformed inputs and compiler failures
replace an earlier successful report with an explicit failed input report. In the current tree both profiles still
report 598 unprovided SSL/EBCDIC declarations/variables: libssl is linked
privately into the OpenSSL command, and the public library/EBCDIC backends are
not installed. Recognizing libcrypto and reviewing the legacy-only pthread
unavailable annotations does not hide these gaps. The full SDK gate remains
failing until the advertised declarations and installed providers agree.
Focused provider tests use compiled fixtures under `build/` and cover both
profiles, wrong declaration/hook signatures, absent optional libraries,
named dependency mismatch, self-satisfaction, candidate isolation and stale
success-report replacement; run
`python3 src/aux/libc/test/sdk/providers.py`.

There is no strict metadata freshness gate. `guest-sdk-check` checks current
header compilation, layouts and provider compatibility without comparing a
stored report or source hashes. Rebuild browser packages after file changes.
The three standard stream globals require CRT startup; other data addresses require normal link
relocations, not wasm-ld's unresolved-data address-zero fallback.

## Guest permission changes

GNU Coreutils `chmod` is built with `make -C src/aux chmod` and installed with
`make -C src/aux install-chmod`. Shared libc delegates `openat`, `fstatat` and
`fchmodat` through versioned kernel imports. Directory-relative paths use the
open directory without changing process cwd; absolute paths ignore dirfd.
`fdopendir` takes ownership of a directory descriptor only on success.
`umask` controls file creation and GNU chmod's omitted-who symbolic modes.
Numeric and symbolic permissions, special bits, `--reference` and recursive
traversal update the engine-owned guest namespace for the current session.
They do not change host/source permissions or persist into the packaged page.
`AT_SYMLINK_NOFOLLOW` works for ordinary files; changing symlink permissions
returns `EOPNOTSUPP`. `fchmod`, ownership changes and full POSIX pathname
conformance remain outside this supported subset.

Shared-v1 once initialization now publishes completed results, resets after
initializer `pthread_exit`, and serializes fork with active initializers. See
[guest once initialization](guest-once.md) for the control ABI, private
admission imports, callback ownership, recursive waits and verification.
Legacy `pthread_once` stays unavailable; deferred cancellation and
`pthread_atfork` remain unfinished.

Shared-v1 now implements process-private [read/write locks](guest-rwlocks.md),
including recursive reads, FIFO writer admission, reader batching, try/timed
operations and fork repair of process-resident wait records. Legacy declarations,
process-shared operation and nonstandard kind selection stay unavailable.

`<waste/scalar-call.h>` provides a checked, versioned call to a process-owned
guest table definition. It supports at most 257 i32/i64/f32/f64 arguments,
including byte-aligned storage, and zero or one result. Arguments are copied
before invocation; result storage is checked again on completion and cannot
be redirected by remapping the address. Calls retain code through waits and
nested callbacks. See [scalar calls](guest-scalar-calls.md) for the contract and
the private Zero libffi profile; general libffi closures are not provided.

Shared-v1 now provides `pthread_sigmask`, `pthread_kill` and `sigwait` over
per-thread masks, separate directed/process pending sets and the shared kernel
wait scheduler. Their errors are positive return values, with errno preserved.
Legacy declarations stay unavailable. See [thread signals](guest-thread-signals.md)
for fork/exec retention, handler/delivery rules and the unsupported profile.
Shared-v1 `sigwaitinfo` and `sigtimedwait` use the same scheduler and deferred
cancellation scope, with optional 128-byte `siginfo_t` output shared with
`waitid`. These two APIs return a signal number on success and `-1` with errno
on failure; timeout is `EAGAIN` and an unrelated caught signal is `EINTR`.

Shared-v1 `<waste/thread.h>` provides `waste_get_thread_info`: full-width live
thread identity, actual guest C-stack/guard bounds and live/saved compiler stack
pointers. The 40-byte output is unchanged on errors; legacy public use is
unavailable. See [thread metadata](guest-thread-metadata.md) for lifetime, wire ABI and acceptance.
