# Selected upstream conformance gates

`upstream-tests.json` pins a bounded upstream acceptance selection. It supplements
the deterministic WASTE scheduling/ownership fixtures; it does not establish
full POSIX certification or execution of the entire jtreg harness.

Open POSIX inputs come from LTP revision
`b603b3a875a9122123a3ed978217c26c1b83da26`. The SHA-256-checked source archive,
all extracted sources, original `COPYING`, test assertion XML and runners stay
under `build/aux/java/`. The six selected legacy Intel tests retain their
GPL-2.0-or-later headers. OpenJDK inputs use the existing `sources.json` pin,
retain their GPL-2.0-only headers and copy the upstream `LICENSE` into staging.

Acquire the source explicitly, then build/run without network access:

```sh
mkdir -p build/aux/java/upstream-posix-inputs
curl --fail --location \
  https://codeload.github.com/linux-test-project/ltp/tar.gz/b603b3a875a9122123a3ed978217c26c1b83da26 \
  --output build/aux/java/upstream-posix-inputs/ltp-b603b3a.tar.gz
make -C src/aux test-java-upstream
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 \
  make -C src/aux test-java-upstream WASM_RUNNER=../../build/cli-rt/wasm-sanitize
make -C src/aux test-java-upstream-browser
```

The source hash is
`0849aba4878fdfeb2b23421097e1565e8208b22c77a98e49a79c4cc1b3030dfa`.
`JAVA_LTP_ARCHIVE` selects an already downloaded copy; a mismatch is rejected
before extraction. Neither test target fetches sources, bootstraps upstream
build systems or changes a dependency checkout. Guest compilation uses the
production shared-v1 Java compiler profile and provider. Host reference runs
compile the same C sources against host pthreads and run the same Java sources
on the host JDK. Generated reports retain commands, source and artifact hashes,
original expected statuses, explicit skips and adaptation records.

| Selected upstream input | Original expectation and specification trace |
| --- | --- |
| `pthread_create/1-1.c` | A distinct thread in the same process; assertion 1, `ref:XSH6:32840:32842`, in the pinned `assertions.xml`; [pthread_create](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_create.html). |
| `pthread_join/1-1.c` | Join completes after target termination; assertion 1 in the pinned XML; [pthread_join](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_join.html). |
| `pthread_mutex_lock/1-1.c` | Contending owners serialize protected updates; assertion 1 in the pinned XML; [pthread_mutex_lock](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_mutex_lock.html). |
| `pthread_cond_signal/1-1.c` | Signal wakes a waiter which reacquires the mutex; assertion 1 in the pinned XML; [pthread_cond_signal](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_cond_signal.html). |
| `pthread_once/1-1.c` | One initialization despite repeated calls; assertion 1 in the pinned XML; [pthread_once](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_once.html). |
| `pthread_key_create/1-1.c` | Opaque keys retain their corresponding values; assertion 1 in the pinned XML; [pthread_key_create](https://pubs.opengroup.org/onlinepubs/9799919799/functions/pthread_key_create.html). |
| OpenJDK `java/lang/Thread/HoldsLock.java` | Unchanged main tests null, unowned, owned and contended monitor queries; success is normal exit. |
| OpenJDK `java/lang/Thread/IsAlive.java` | Unchanged main checks pre-start, running, interrupt/join and termination visibility; success is normal exit. |

Adaptations are kept separate from the pristine source tree. Open POSIX uses
`-Dtest_main=main` to select the ordinary guest CRT instead of the upstream
runner. `upstream-posix-wasm.patch` gives two old-style C callbacks an explicit
unused `void *` parameter so their Wasm signatures match the pthread ABI. It
changes no function body or expectation; original/adapted hashes are recorded.
The two unchanged jtreg standalone main entry points run in separate guest JVMs;
the WASTE session runner supplies process isolation and a host deadline.
No shortened sleeps, changed loop bounds or relaxed expected results are applied.
Original timing loops remain upstream smoke coverage;
WASTE's forced schedules separately establish race/ownership boundaries.

Open POSIX status 0 alone is a pass. Failure, unresolved, unsupported and untested
statuses remain failures of this selected gate. The policy explicitly skips
the named real-time scheduling and process-shared synchronization tests because
those capabilities are outside the declared profile. Other upstream files are
not selected, including virtual-thread/JFR/JVMTI/native-host jtreg cases.

The authored `system/java-runtime/upstream-conformance.wast` checks all eight
original exit expectations. Native/sanitizer runs require eight canonical
assertions; worker/offline Chromium add the installed-launcher assertion (nine).
The same Wasm/classes are used in both C runtimes. Source, license, expectation
and compiled-byte evidence lives beside `report.json` and `browser.json`.
