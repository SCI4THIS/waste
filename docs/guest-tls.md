# Native guest TLS: compiler evidence and runtime contract

The Java port uses native Wasm TLS as its selected direction. The template
probe verifies linker initialization, including C `_Thread_local` and trivial
C++ `thread_local` objects. Per-module thread context switching is implemented
and tested with actual compiler-generated frames. Engine-owned stack/TLS arena
allocation and automatic main/secondary-thread template initialization are
implemented. Main-thread startup runs before the startup hook, libc bootstrap
and constructors in shared-v1 images. A [public lifecycle subset](guest-threads.md)
now uses those paths, including libc's thread-local errno. Keys/destructors and
the remaining libc locking work are unfinished.

## Compiler and linker boundary

Compile every threaded object with `-matomics -mbulk-memory` and the tested
`-ftls-model=local-exec` model. Link a
[shared-v1 memory graph](guest-memory-profiles.md). The audited Clang 23.1.3
and LLD 23.1.4 emit the native model for these inputs. Default compilation
without the features does not establish thread-local storage. Requesting
`-femulated-tls` with these features still emitted native TLS in the earlier
probe; an emulated-TLS provider has not been implemented.

Each TLS-bearing executable or DSO owns this linker-generated interface:

| Export | Required type and meaning |
| --- | --- |
| `__tls_base` | Mutable i32 global selecting this module's current thread copy. |
| `__tls_size` | Immutable i32 global giving the template allocation size. |
| `__tls_align` | Immutable i32 global giving the allocation alignment. |
| `__wasm_init_tls` | `(i32) -> ()`: select the supplied base, initialize its template and apply linker TLS relocations. |

Request those exports explicitly. A normal shared-library link may hide all
four while still emitting functions that use its private base. Finding only
`__tls_base` in optional debug names cannot establish an initialized TLS ABI.
The ordinary `dylink.0` memory-size/alignment information describes module
storage; it is not a replacement for the per-thread TLS interface.

LLD's implementation and its authored TLS tests are available in the read-only
dependency at `submodules/llvm-project/lld/wasm/Writer.cpp`
(`createInitTLSFunction`) and `lld/test/wasm/tls-*.s`. The generated initializer
sets the module's base and uses `memory.init` on its retained passive template.
It may also apply TLS relocations. A runtime must preserve those semantics,
including zero-filled objects and repeat initialization of different copies.

Keep TLS symbols local to their linked module. Cross-DSO TLS-symbol lookup,
TLS-address exports and derived mutable `GOT.TLS` globals need their own
checked ABI/context handling; the template probe does not establish them.
Do not treat those globals as ordinary process-wide addresses or copy all
ordinary Wasm globals to approximate TLS.

## Required runtime ownership

One thread needs a separate initialized TLS block for **each** TLS-bearing
module. The C stack pointer remains shared by that thread's linked calls;
module-local TLS bases must remain distinct. A single base for the whole
process graph would overlap independent templates whose local offsets start
at zero.

The internal `native_store_create_thread_with_tls` API accepts prepared
bindings naming one enrolled engine and a base per distinct TLS global. Missing,
duplicate, foreign and non-TLS bindings fail before publishing a thread ID.
A binding may name an importing engine; every explicit alias receives the same
saved value. The older single-base helper retains its alias requirement and
rejects graphs with distinct module-local bases.

Each thread's module slots retain the borrowed ABI global and its saved base.
Selection captures every live base before restoring any target value, then
exchanges the evaluator graph at ordinary C returns. Dispatch allocates
nothing. Ordinary mutable globals remain process-owned, and compiler stack
pointers must still alias across providers. A newly enrolled TLS alias inherits
the selected live value and each dormant thread's saved value. A new independent
template is rejected once peers exist until initialization for all contexts is
implemented. Fork clones the caller's live globals and rebuilds enrollment
against child-owned objects; it does not borrow a parent's thread cache.

The prepared-context API trusts its internal caller to own and initialize the
storage. It supplies neither a guest allocation ABI nor automatic initialization.
The automatic internal path below discovers and initializes those bindings;
guest-facing admission still needs its public ABI and attributes.

Alternatively, `native_store_prepare_thread_storage` accepts a stack size,
guard size and bounded TLS size/alignment list. It allocates one process-owned
arena with fully committed stack/TLS backing and demand-free guard pages.
After initializing its TLS templates at a safe boundary, an internal caller
transfers it through `native_store_create_thread_with_storage`. Failed admission
retains the unowned lease for retry or explicit release. Raw borrowed-storage
admission remains available for the existing internal probes.

Preparation publishes VMAs, region metadata and backing together, retaining
the process memory identity and linear extent. Sizes round to 64-KiB Wasm pages;
TLS alignment is checked independently, including alignments larger than a
page. All wasm32 bases and the stack top remain representable. The current
internal descriptor cap is 256 TLS allocations. Alignment padding consumes
committed backing and is included in the page budget.

Engine-owned guard access and out-of-range/misaligned compiler stack-pointer
writes produce a structured stack fault and guest SIGSEGV; no native signal
recovery is used. The owned arena cannot be unmapped or have its guard made
accessible by guest VM calls. Data-page protections remain available. This
internal reservation policy supports the lifecycle stack/guard attributes;
externally supplied stacks still need their own contract.

Join/detach reclaim only after evaluator teardown and selection away from the
stack. Reaping allocates nothing and cancels old word interests before backing
release. Exec abandons old arenas at its ordinary-return commit boundary.
Fork copies lease metadata and the caller's ownership with the cloned address
space; COW keeps the parent's contents independent. Other inherited arenas
retain their copied process memory until explicitly released or image teardown.

## Main-thread startup

Shared-v1 images with identified TLS prepare an engine-owned main stack and
one aligned TLS block per preloaded module. The initial C stack currently has
1 MiB of committed backing and a 64-KiB unbacked guard; TLS and alignment padding
are charged separately. Moving the stack before startup consumers execute
preserves the image's linear data/startup block. Legacy images keep their
existing startup profile. The lifecycle attributes use these defaults;
externally supplied stacks and scheduling attributes remain separate work.

Fresh startup defers preloaded DSO constructors. Once the executable exists,
explicit DSO stack imports that borrowed the resource provider's temporary
stack are rebound to the executable's stack global. Unrelated private stack
definitions still fail graph validation. Metadata validation and arena
preparation finish before initial start returns; the first driver invocation
runs the TLS initializers and resumes them across ordinary pump yields. There
is no temporary change to a live application frame.

After all templates complete, startup runs the deferred `__waste_startup` hook,
executable data relocator, allocator/environment/stdio bootstrap and preloaded
DSO constructors. The CRT then runs executable constructors and main. Exec
uses the same resumable path after publishing its replacement namespace. A
post-commit initialization trap faults the new process with status 127 while
retaining its trap category; it cannot return to the replaced caller. Host
cancellation and fatal signals can stop pending main TLS. Initial metadata
rejection restores the fresh store and original kernel.

This does not generalize arbitrary Wasm start functions, yielding startup hooks
or constructors or late-loaded TLS modules.
[Compiler C++ TLS destruction](guest-cxx-tls.md) now has its own registry and
acceptance gate for initialized templates. Module starts
and DSO relocators retain the loader's synchronous restrictions. The selected
linker profile initializes data at that boundary and runs TLS template copying
through the explicit phase described here; arbitrary code requiring TLS during
module instantiation needs the remaining loader/startup work.

## Automatic secondary-thread initialization

`native_store_create_thread_auto` discovers each distinct module TLS global,
validates its defining module's exported metadata and initializer signature,
and prepares an arena before admitting a private candidate. The creator keeps
its evaluator and ABI context. The first call returns
`NATIVE_THREAD_CREATE_PENDING`; the import returns `EXEC_YIELD_THREAD_CREATE`
through ordinary C returns. No output
handle changes while initialization is pending.
Negative errors, including thread-limit `-EAGAIN`, report admission failure
without establishing a pending wait.

The driver selects the candidate and runs each linker initializer on its own
evaluator. Pump yields preserve the initializer cursor and continuation; worker
entry waits until the complete plan succeeds. Each module receives its own
aligned block. Empty templates receive a distinct base too. The creator resumes
its original import to collect either the completed TID or a negative error.
Concurrent creators retain independent plans and completion results.

This profile accepts linker template copying and relocation code: reachable
direct calls must remain in the defining module, and global writes may touch
only identified stack/TLS ABI globals. Host services, indirect calls, memory
growth, table/segment mutation and ordinary global writes are rejected before
admission. Runtime memory checks confine initializer writes to the candidate's
arena. Completion checks the planned TLS base and restored stack pointer.
These restrictions make failed initialization discardable without exposing
partial process mutations; they do not describe arbitrary constructors.

Keep every initializer's module pinned until the whole phase commits, including
completed entries. A trap or allocation failure notifies the creator and retires
the candidate after leaving its evaluator. Removing or exiting a creator cancels
its uncommitted candidate; exec discards all old plans at commit. Private TIDs
consumed after admission are never recycled, even when creation later fails.
Caught signal handlers are deferred during creation/initialization; fatal
process signals and host cancellation remain effective. This internal phase
does not implement deferred pthread cancellation.

Validate sizes, power-of-two alignment, checked address arithmetic, writable
ranges, nonoverlap with stacks/guards and resource limits before publication.
Initialize a new copy before running code that accesses it. Initialization
must not temporarily replace a live caller's module context. Loading a new
TLS-bearing DSO after threads exist needs transactional allocation/init for
each affected context, rollback and constructor ordering. Reclaim TLS only
after no evaluator or destructor can reference it; preserve module ownership
through those callbacks. Dynamic C++ TLS initialization/destructors, pthread
keys and the remaining libc state require separate gates. Thread-local errno
now has the [public lifecycle gate](guest-threads.md).

## Late library admission

The loader admits a new independent template after pthreads exist. It validates
the initializer profile and prepares a TLS-only arena for every existing thread
before starting guest hooks. Every alias slot receives the same prepared base
for its thread. Preparation refusal restores enrollment, mappings, regions and
borrowed memory through the loader journal; the same load can retry.

After all starts and relocators finish, checked template initializers run for
every prepared base before any group constructor. They use a private scratch
stack, preserve the selected TID and all suspended evaluators, and restore the
caller's stack/storage and ABI globals before returning. The initializer's
write guard permits only its declared TLS extent and scratch stack. The pure
initializer profile excludes imports, callbacks, service waits and process
global writes. A trap, changed ABI context or resource failure after hook entry
retains a failed image and its storage until disposal, as for other loader hook
failures; earlier guest effects are not replayed or rolled back.

Late arenas belong to both their module and TID. Peer reaping releases its
late arenas; final unload releases the module's remaining late arenas. Fork
copies caller values, rebinds module owners and leaves parent storage private.
Exec disposes old arenas with the abandoned image. Threads created after loading
use the ordinary combined startup arena; its storage remains owned by that
thread until reaping. Callback leases keep C++ TLS objects and their DSO alive
until their destructors finish.

`make -C src/aux test-java-late-tls` compiles an aligned, nonzero C++ template
and starts two pthread peers before `dlopen`. Its 13 canonical WAST assertions
check isolation, a refused close while C++ TLS destructors retain the module,
exactly two destructor observations and fresh reload state. Real Java/JNI also
checks two preexisting threads, a later thread and reload. The browser target
runs the same artifacts in the offline Bash page. Private lifecycle checks add
alias groups, partial storage refusal, invalid initializers, future threads,
fork and peer exec; native allocation injection covers all 102 measured load
allocations. See `build/aux/java/late-tls/audit-report.json` for receipts.

## Executable probe

```sh
make -C src/aux test-java-tls-template
make -C src/html-rt bash-html
node src/html-rt/test/guest-session/worker.cjs \
  build/html-rt/bash.html build/aux/java/tls-probes/tls-template-browser.json
node src/html-rt/test/offline-browser.cjs --page=bash \
  --java-tls-templates=build/aux/java/tls-probes
```

The target explicitly installs shared-v1 libc, compiles the template as C in
an executable and C++ in a real DSO, then runs both through native Bash.
`src/vfs/root/test/system/java-runtime/tls-template-runtime.wast` owns its 123
assertions. They check template metadata bounds, initialized 32/64-bit values,
zero-filled TLS, 64-byte alignment, separate copies, reuse of the passive
template, surrounding guards and independent executable/DSO state. Actual
sleep/resume calls occur between mutations and observations. The production
worker adds its launcher assertion for 124 checks. Eight checks additionally
observe values captured by a compiled C constructor before main's explicit
template operations, the initial base alignment and exactly one constructor call.

Main TLS is initialized automatically on an owned arena before the C constructor.
The probe then supplies fixed, aligned buffers and explicitly initializes
alternate executable/DSO copies to verify template reuse. It does not create
independent guest pthreads or establish C++ standard-library thread support.

The separate private ownership gate (`make -C src/cli-rt thread-lifecycle` and
`make -C src/html-rt thread-lifecycle-probe`) additionally compiles
`tls-context.c` as C and C++. Both modules execute real TLS accesses and volatile
C stack locals, suspend in imports on two evaluator contexts and resume after
context switches. Their ordinary counters remain shared. The same generated
guest bytes are embedded in both C probes under `build/engine/test/tls-context/`;
generation is locked, the header is published atomically and unchanged builds
reuse it. This gate also checks prepared-binding rejection, aliases, provider
growth, fork and allocation rollback. The candidate uses automatic metadata
discovery and initialization on an engine-allocated guarded stack, with distinct
C/C++ TLS blocks. Initial-thread template setup in this private probe remains
explicit. Additional live-import cases exercise pump/resume, simultaneous
creators, failed initialization/retry, creator removal, host cancellation,
fatal signals and exec. Native fault injection covers all automatic admission
and initializer evaluator allocations, including cold code materialization.
Limit rejection/retry also verifies that admission EAGAIN cannot become a
pending create wait. These checks do not establish public
pthread startup. Separate production startup cases cover a preloaded DSO's
TLS, startup/bootstrap/constructor ordering, pump/resume, rejection, failure,
cancellation and exec. Main preparation has its own allocation-failure sweep.

For standalone consumer parity, run the native canonical gate first, then:

```sh
node src/html-rt/test/embedding.mjs \
  --java-tls-templates build/aux/java/tls-probes
node src/html-rt/test/embedding-browser.cjs \
  --java-tls-templates=build/aux/java/tls-probes
```

Both compare the compiled program's complete binary observation stream with
the native command. The latter runs the actual offline standalone Blob worker;
portable language expectations remain in the canonical WAST.

Multi-context or live-arena checkpoint capture/restore is explicitly unsupported. Existing
snapshots do not retain dormant evaluator graphs, TLS caches or join records;
rejection preserves both the old snapshot and the live thread states. This
boundary must remain explicit until complete thread-state snapshots exist.
