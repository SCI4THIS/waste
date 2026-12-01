# Java implementation handoff to Antigravity

Checkpoint: 2026-11-29, repository `/home/a/Work/waste`.

The goal is **execute [active-java.md](active-java.md) to completion**: run
OpenJDK Zero 21 and the supported PlantUML SVG profile inside WASTE's native
and self-contained browser C runtimes, including the reusable pthread, libc,
loader and POSIX capabilities that make them work. Java startup or a successful
diagram alone does not satisfy the goal.

The plan marks **90 of 90 implementation items complete**. Final acceptance
is still open: several aggregate receipts describe older sources or artifacts,
the latest Coreutils/libc changes need browser acceptance, and distribution
packages need reconciling with installed files. Finish that audit and repair
any original requirement it exposes before declaring completion.

This replaces the earlier handoff describing an unfixed condition-variable
cancellation bug. That fix and the resource-limit work have landed. Use the
completion board at the start of `active-java.md` for current status; its later
implementation record preserves historical checkpoints.

## Architecture and repository state

WASTE's C engine executes the guest Wasm JVM. The selected guest pthread
profile shares process memory while retaining per-thread execution, stack and
TLS state. Blocking operations save explicit evaluator/process state, return
`EXEC_YIELD` through ordinary C returns, and resume through engine APIs.

Keep shared semantics in `src/engine/`, platform adapters in `src/cli-rt/` or
`src/html-rt/`, and guest libc in `src/aux/libc/`. The browser remains an offline
`file://` document. Do not introduce Asyncify, external runtime assets or
successful stubs for unsupported capabilities. Read [architecture.md](architecture.md),
[techniques.md](techniques.md), the repository `AGENTS.md` and
[submodule-policy.md](submodule-policy.md) before changing those boundaries.

The checkout contains extensive uncommitted and untracked work, including
installed guest binaries. Preserve it; there is no handoff commit to reset to.
All submodules are read-only dependencies. Stage and build under `build/`.
`src/vfs` is the installed guest filesystem source of truth; publish binaries
through explicit install targets. HTML packaging must use those files without
silently rebuilding or replacing them.

## Implementation checkpoints

| Area | Implemented behavior and recorded acceptance |
| --- | --- |
| Java and PlantUML | Native and offline-browser command execution, runtime images, JNI, threads, GC, files/streams/JARs, ProcessBuilder and the reviewed PlantUML SVG profiles. |
| Loader, workstream L | Lookup/interposition, transactional initialization, dependency teardown, retained callbacks, DSO CRT, Wasm exception identity and independent TLS loaded after peers exist. See [java-loader-audit.md](java-loader-audit.md). |
| Fork, workstream K | Inventoried libc/loader mutations with admission and child repair, plus deterministic publication, stream, callback, condition and rwlock schedules. See [java-fork-audit.md](java-fork-audit.md). |
| Cancellation, workstream C | All 80 documented entries, queue/AIO suspension, formatter cleanup, 16 committed-resource handoffs, condition notification replacement and remaining wait boundaries. See [java-cancellation-audit.md](java-cancellation-audit.md). |
| Resources, workstream R | NOFILE, NPROC, STACK, FSIZE, DATA, AS, RSS and CORE `(0, 0)` semantics. CPU limits and `getrusage` return honest `ENOSYS`, as allowed by the documented capability model. See [guest-resource-limits.md](guest-resource-limits.md). |
| Failure containment, workstream F | Guest fatal faults and handled host resource/allocation failures release ownership and permit subsequent Java reuse. Arbitrary native host crashes remain outside the in-process contract. See [guest-java-failures.md](guest-java-failures.md). |

Recorded cancellation acceptance is 1,010 native / 1,011 browser entry-matrix
checks, 146 / 147 committed-handoff checks with a 16-failure negative control,
and 109 / 110 condition-cancellation checks with a five-failure pre-fix control.
The condition implementation retains notified waiters through mutex
reacquisition, forwards a consumed single notification when cancellation wins,
and handles destruction/reuse without dereferencing expired condition storage.
Preserve those ownership boundaries and deliberate failure controls.

## Most recent work

The final corresponding-source check exposed genuine Coreutils build and load
problems. The package cross-configuration now distinguishes unavailable
`fpathconf`, selects real Gnulib `memrchr` and `wmempcpy` implementations, and
uses guest close-on-exec/input-flush behavior. The managed patch separates the
`pathconf`/`fpathconf` guards and preserves the SDK's `fcntl` redirection.
The private `src/aux/coreutils/include/string.h` declares the package-owned
fallback. Keep the force-included compatibility header macro-only: declarations
there contaminated Autoconf's extracted compiler flags during a real rebuild.

The rebuilt `ls` also needed `wcscat`. A real implementation now lives in
`src/aux/libc/wchar.c`, its public header exposes it as available, and
`wide-memory.wast` adds 20 assertions for contents, terminators, return pointers,
canaries, unchanged source and errno. Both libc profiles were rebuilt and
explicitly installed.

New canonical tests under `src/vfs/root/test/aux/coreutils/` exercise all 13
installed commands by explicit `/usr/bin/NAME` paths. The package's
`test/system` alias and Make targets use those authored inputs. Browser
acceptance remains to run.

| Recent gate | Result and evidence |
| --- | --- |
| Coreutils installed commands | 28 pass, zero fail; `build/coreutils-installed-native.log`, results under `build/aux/coreutils/tests/run-9UgaxV/`. All 13 installed binaries match current build outputs. |
| Native libc ASan/UBSan | 42 package fixtures, 1,179 assertions, plus 13 system fixtures, 123 assertions; zero failures. Includes the expanded 81-assertion wide-memory fixture. See `build/java-final-libc-sanitize.log`. |
| SDK/provider closure after `wcscat` | 236 headers, six include orders, ten package-provider checks; 7,524 available functions, 168 unavailable, 32 globals. See `build/java-final-sdk-check.log` and `build/engine/guest-sdk/providers.json`. |
| Full native Java runtime | Passed classes, resource/stream JAR APIs, files, charsets, threads, class-loader race, lambdas, ProcessBuilder, child termination, Graphviz pipes, constrained-heap GC and 11 fatal modes with subsequent recovery. See `build/java-final-runtime.log` and `build/aux/java/final-runtime-tests/`. This run preceded the latest libc/Coreutils publication. |
| Standalone Java packaging | `java-command-package` completed; `build/java-final-command-package.log`. Its packaged libc predates the latest `wcscat` install, so it needs refreshing. |

The old SDK error report `build/engine/guest-sdk/header-provider-errors.json`
is historical. Use the fresh successful gate above; do not reopen the old
OpenSSL errors solely because that file remains present.

Missing host `gperf` and `wget` were staged locally from checksum-verified
distribution archives. Their manifest is
`build/host-tools/packages/verified.json`. No global installation is needed.
For package commands in this checkout, use:

```bash
export PATH="/home/a/Work/waste/build/host-tools/root/usr/bin:$PATH"
```

## Next steps in dependency order

1. **Finish the latest package acceptance.** Refresh the installed test corpus,
   then run `test-coreutils-browser`. It runs native checks, repackages Bash,
   and executes the same fixture in the production worker and actual offline
   Chromium. Also run the expanded `wide-memory.wast` through both browser
   paths; its 81 assertions become 82 with the launcher. Preserve result JSON
   before another scenario overwrites shared output paths.

2. **Reconcile and freeze the Java artifacts.** The root VFS has the full
   62-module image; the standalone Java package deliberately uses a compact
   nine-module image. Their `modules` and `release` files should differ. The
   installed and freshly built launchers currently differ in Wasm export and
   data-section ordering despite identical code sections. Resolve publication
   identity explicitly before claiming parity. Refresh standalone resources
   with current libc and engine, then avoid further relinking while collecting
   acceptance.

3. **Refresh affected aggregate receipts.** At this checkpoint the late-TLS
   report has six of 12 source hashes and seven of 12 artifact hashes changed;
   containment has nine of 25 sources and four of 18 artifacts changed. The
   fork aggregate also predates subsequent libc/engine work. These are accepted
   historical checkpoints, not current whole-goal proof. Re-run affected
   native, sanitizer, worker and Chromium cases, then regenerate their audits
   against the frozen files.

4. **Complete final acceptance from the plan.** Reconcile every original
   requirement and supported-profile limit. Refresh relevant Java/JNI/GC/I/O,
   PlantUML, memory/budget, corpus, lifecycle, SDK, frontend, offline Bash and
   standalone-browser gates. Earlier corpus results were 355 native passes /
   233 skips and 302 browser passes / 286 skips; the new Coreutils fixture
   changes the inventory. Inspect new totals and skip reasons rather than
   requiring those old counts.

5. **Finish distribution evidence after source edits stop.** Generate Java and
   Coreutils corresponding-source archives and verify reproducibility and
   provenance against delivered artifacts. Update the completion board with
   current evidence. Mark the overall goal complete only when the
   requirement-by-requirement audit passes.

Two independently staged Coreutils archives were byte-identical earlier, but
the latest libc/config/test edits make that evidence stale. In particular,
`build/aux/coreutils/source-package-audit.json` still records older
installed-binary mismatches. Regenerate it; those fields do not describe the
current installation. Wait for packaging to finish before opening the archive.
Verify archived build inputs, managed patch, provenance and all 13
build/installed binary identities, as well as byte-identical output.

## Commands and evidence locations

Run from the repository root, serializing guest execution and installations:

```bash
make -C src/html-rt vfs-tests-install vfs-tests-check
make -C src/aux test-coreutils-browser
make -C src/aux coreutils-source-package
make -C src/html-rt guest-sdk-check
make -C src/cli-rt libc-sanitize
```

Java recipes and acceptance targets are in `src/aux/java/java.mk`.
`java-command-package` can rebuild the JVM through its dependencies. For a
resource-only refresh after freezing the launcher, inspect its existing
`stage_command_vfs.py` and `package-embedding.mjs` invocations and reuse the
already-built matching runtime package.

For the stale aggregates:

- Loader: `test-java-late-tls{,-browser}`; existing receipt
  `build/aux/java/late-tls/audit-report.json`. Refresh affected private
  `thread-lifecycle` and allocation-failure coverage too.
- Containment: `test-java-fault-containment`, its `-browser`, `-native` and
  `-native-embedding` variants, followed by `java-fault-containment-audit`.
  `src/aux/java/audit_failures.py` validates receipts; it does not run cases.
  Its native fault path expects `fault-native-tests/`, while the latest full
  Java run wrote `final-runtime-tests/`. Preserve provenance when reconciling
  them; changing a path does not make an older receipt fresh.
- Fork: generated drivers `build/aux/java/fork-current-acceptance/run.py` and
  `browsers.py` show eight schedule families and artifact checks. Preserve
  old receipts when making a fresh run directory. Prefer serial native guest
  runs over the old driver's two-worker setting, and keep its unchanged-input
  checks. Retain registry, counter and additional waiter coverage from
  [java-fork-audit.md](java-fork-audit.md).

The final plan names `corpus-native`, `i32-smoke`, `process-lifecycle`,
`thread-lifecycle`, `exec-matrix`, `wast-check{,-sanitize}`, SDK/corpus checks,
`frontend-packaging.cjs`, `vfs-browser.cjs`, `./start.sh --html-check`,
`./start.sh --html-browser-full`, Java/PlantUML acceptance and source-package
reproducibility. Use the owning runtime's Makefile or plan for invocation.
Refresh gates when relevant inputs changed; unrelated documentation edits do
not justify rerunning every expensive suite.

## Operational notes

Overlapping native guest runs and VFS installs have produced setup failures
such as `cannot load VFS path`. Serialize them; setup failures are not semantic
test results. Chromium and sanitizer runs may require sandbox escalation in
this environment. Use the supported approval mechanism when required.

Long native Java runs can remain quiet for many minutes. Track their execution
session and last completed case before restarting or adjusting timeouts. This
environment isolates process visibility between tool sessions, so `ps` in a
new session is not proof that an earlier command stopped. Offline Chromium
also has an unpacking deadline; distinguish unpacking failures from executed
fixture failures.

Before delivery, run `bash -n start.sh`, bytecode checks for changed Python
tools, `git diff --check`, and verify submodules remain unchanged. Preserve
negative controls, scoped evidence and honest unsupported outcomes throughout.
