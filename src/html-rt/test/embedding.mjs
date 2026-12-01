import assert from "node:assert/strict";
import {mkdir, readFile, writeFile} from "node:fs/promises";
import {createWaste, createWasteWorker} from "../command/waste.mjs";
import {Worker} from "node:worker_threads";
import {gzipSync} from "node:zlib";
import {spawnSync} from "node:child_process";
import {entropyCapabilityProbe} from "./entropy-capability.mjs";
import {parkingProbe} from "./parking-probe.mjs";
import {signalWaitProbe} from "./signal-wait-probe.mjs";
import {scalarCallProbe} from "./scalar-call-probe.mjs";
import {onceRecursionProbe} from "./once-probe.mjs";
import {errorReportProbe} from "./error-report-probe.mjs";

const testOptions = new Map();
for (let index = 2; index < process.argv.length; index++) {
  const argument = process.argv[index];
  const separator = argument.indexOf("=");
  const name = separator < 0 ? argument : argument.slice(0, separator);
  assert(["--legacy-engine", "--legacy-libc", "--java-tls-templates", "--java-pthreads", "--java-mutexes", "--java-conditions", "--java-condition-schedules", "--java-semaphores", "--java-semaphore-schedules", "--java-callback-pins", "--java-thread-finalization", "--java-keys", "--java-constructor-keys", "--java-tls-dtors", "--java-cleanup", "--java-once", "--java-scalar-calls", "--java-signals", "--java-zero-signals", "--java-zero-calendar", "--java-zero-system", "--java-zero-yield", "--java-zero-file", "--java-zero-lookup", "--java-zero-forward", "--java-zero-tasks", "--java-zero-memory", "--java-zero-errors", "--java-zero-threads", "--java-zero-posix-init", "--java-zero-os-init2", "--java-zero-primitives", "--java-zero-spawn", "--java-rwlocks", "--java-rwlock-schedules", "--java-allocator", "--java-stdio", "--java-exit", "--java-exit-fork-schedules", "--java-exit-scope", "--java-environment", "--java-libc-state", "--java-credentials", "--java-accounts", "--java-resource-limits"].includes(name), `unknown test option: ${argument}`);
  const value = separator < 0 ? process.argv[++index] : argument.slice(separator + 1);
  assert(value && !value.startsWith("--"), `missing path for ${name}`);
  assert(!testOptions.has(name), `duplicate test option: ${name}`);
  testOptions.set(name, value);
}
assert(!testOptions.has("--legacy-libc") || testOptions.has("--legacy-engine"),
  "--legacy-libc requires --legacy-engine");

const engine = await readFile("build/html-rt/wasm.wasm");
await mkdir("build/engine/logs", {recursive: true});
const files = {
  "/lib/libc.so.wasm": await readFile("src/vfs/lib/libc.so.wasm"),
  "/usr/bin/awk": await readFile("src/vfs/usr/bin/awk"),
  "/usr/bin/m4": await readFile("src/vfs/usr/bin/m4"),
  "/usr/bin/dot": await readFile("src/vfs/usr/bin/dot")
};
const decode = value => new TextDecoder().decode(value);
const compiledProbes = [];
for (const [flag, executable, library, guestLibrary, bytes, label, execCopy, providerName, extraFiles = [], legacy = false, probeArgs = []] of [
  ["--java-tls-templates", "tls-template", "tls-template-dso", "java-tls", 121 * 4, "main TLS compiled C constructor"],
  ["--java-pthreads", "pthread-main", "pthread-worker", "java-pthread", 112 * 4, "compiled pthread lifecycle/TLS/errno"],
  ["--java-mutexes", "pthread-mutex", "pthread-mutex-worker", "java-mutex", 96 * 4, "compiled C/C++ mutex contention"],
  ["--java-callback-pins", "callback-pin", "callback-pin-worker", "java-callback", 304, "compiled C/C++ callback lifetime", "/usr/bin/java-callback-exec"],
  ["--java-thread-finalization", "thread-finalize", "thread-finalize-worker", "java-finalize", 208, "compiled C/C++ thread finalization"],
  ["--java-cleanup", "pthread-cleanup", "pthread-cleanup-worker", "java-cleanup", 340, "compiled C/C++ pthread cleanup", "/tmp/java-cleanup.wasm", null,
    [["/tmp/java-loader-cancel.so.wasm", "pthread-loader-cancel-dso.wasm"],
      ["/tmp/java-loader-dtor-cancel.so.wasm", "pthread-loader-dtor-cancel-dso.wasm"]]],
  ["--java-signals", "pthread-signals", "pthread-signals-worker", "java-signals", 1028, "compiled thread signals", "/tmp/java-signals.wasm"],
  ["--java-zero-signals", "signals", null, null, 400, "compiled Zero signal queue"],
  ["--java-zero-calendar", "calendar", null, null, 460, "compiled calendar and UTF-8"],
  ["--java-zero-system", "system", null, null, 268, "compiled guest OS identity"],
  ["--java-zero-yield", "yield", null, null, 144, "compiled cooperative scheduler"],
  ["--java-zero-yield", "legacy", null, null, 36, "legacy cooperative scheduler", null, null, [], true],
  ["--java-zero-file", "file", null, null, 512, "compiled large-file ABI"],
  ["--java-zero-file", "legacy", null, null, 96, "legacy large-file interfaces", null, null, [], true],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 656, "compiled default, dependency and named lookup and concurrent loader references"],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 400, "legacy default, dependency and named lookup", null, null, [], true],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 320, "transitive global promotion, constructor reopen and failed-load isolation", null, null, [], false, ["promotion"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 320, "legacy transitive global promotion and failed-load isolation", null, null, [], true, ["promotion"]],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 256, "global group order, conflicting providers, fork and reload", null, null, [], false, ["global-order"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 256, "legacy global group order, conflicting providers, fork and reload", null, null, [], true, ["global-order"]],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 412, "PIC relocation scopes, retained providers and stable bindings", null, null, [], false, ["relocation"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 412, "legacy PIC relocation scopes, retained providers and stable bindings", null, null, [], true, ["relocation"]],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 200, "declared groups, pre-hook rejection and captured sources", null, null, [], false, ["group"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 200, "legacy declared groups, pre-hook rejection and captured sources", null, null, [], true, ["group"]],
  ["--java-zero-forward", "shared", null, null, 24, "shared compiled forward bindings and constructor data", null, null, [["/usr/lib/waste/shared-v1/forward-leaf.so.wasm", "shared/forward-leaf.so.wasm"], ["/usr/lib/waste/shared-v1/forward-sibling.so.wasm", "shared/forward-sibling.so.wasm"], ["/tmp/forward-root.so.wasm", "shared/forward-root.so.wasm"], ["/tmp/forward-rogue.so.wasm", "shared/forward-rogue.so.wasm"]], false],
  ["--java-zero-forward", "legacy", null, null, 24, "legacy compiled forward bindings and constructor data", null, null, [["/usr/lib/forward-leaf.so.wasm", "legacy/forward-leaf.so.wasm"], ["/usr/lib/forward-sibling.so.wasm", "legacy/forward-sibling.so.wasm"], ["/tmp/forward-root.so.wasm", "legacy/forward-root.so.wasm"], ["/tmp/forward-rogue.so.wasm", "legacy/forward-rogue.so.wasm"]], true],
  ["--java-zero-forward", "shared-exec", null, null, 16, "shared compiled executable dependency bindings", null, null, [["/usr/lib/waste/shared-v1/forward-sibling.so.wasm", "shared/forward-sibling.so.wasm"]], false],
  ["--java-zero-forward", "legacy-exec", null, null, 16, "legacy compiled executable dependency bindings", null, null, [["/usr/lib/forward-sibling.so.wasm", "legacy/forward-sibling.so.wasm"]], true],
  ["--java-zero-forward", "shared-startup", null, null, 24, "shared executable and breadth-first startup graph", null, null, [["/usr/lib/waste/shared-v1/forward-startup-leaf.so.wasm", "shared/forward-startup-leaf.so.wasm"], ["/usr/lib/waste/shared-v1/forward-sibling.so.wasm", "shared/forward-sibling.so.wasm"], ["/usr/lib/waste/shared-v1/forward-descendant.so.wasm", "shared/forward-descendant.so.wasm"]], false],
  ["--java-zero-forward", "legacy-startup", null, null, 24, "legacy executable and breadth-first startup graph", null, null, [["/usr/lib/forward-startup-leaf.so.wasm", "legacy/forward-startup-leaf.so.wasm"], ["/usr/lib/forward-sibling.so.wasm", "legacy/forward-sibling.so.wasm"], ["/usr/lib/forward-descendant.so.wasm", "legacy/forward-descendant.so.wasm"]], true],
  ["--java-zero-forward", "shared-weak", null, null, 36, "shared weak function and data imports", null, null, [["/tmp/weak-link-strong.so.wasm", "shared/weak-link-strong.so.wasm"], ["/tmp/weak-link-consumer.so.wasm", "shared/weak-link-consumer.so.wasm"], ["/tmp/weak-link-provider.so.wasm", "shared/weak-link-provider.so.wasm"]], false],
  ["--java-zero-forward", "legacy-weak", null, null, 36, "legacy weak function and data imports", null, null, [["/tmp/weak-link-strong.so.wasm", "legacy/weak-link-strong.so.wasm"], ["/tmp/weak-link-consumer.so.wasm", "legacy/weak-link-consumer.so.wasm"], ["/tmp/weak-link-provider.so.wasm", "legacy/weak-link-provider.so.wasm"]], true],
  ["--java-zero-forward", "shared-cycle", null, null, 56, "shared declared dependency cycle", null, null, [["/usr/lib/waste/shared-v1/cycle-a.so.wasm", "shared/cycle-a.so.wasm"], ["/usr/lib/waste/shared-v1/cycle-b.so.wasm", "shared/cycle-b.so.wasm"]], false],
  ["--java-zero-forward", "legacy-cycle", null, null, 56, "legacy declared dependency cycle", null, null, [["/usr/lib/cycle-a.so.wasm", "legacy/cycle-a.so.wasm"], ["/usr/lib/cycle-b.so.wasm", "legacy/cycle-b.so.wasm"]], true],
  ["--java-zero-tasks", "tasks", null, null, 356, "compiled live task limits", "/tmp/java-zero-tasks.wasm"],
  ["--java-zero-tasks", "legacy", null, null, 96, "legacy live task limits", null, null, [], true],
  ["--java-zero-spawn", "spawn", null, null, 664, "compiled fresh-image spawn", "/tmp/java-zero-spawn.wasm", null, [["/tmp/java-spawn-path/probe", "spawn.wasm", 0o755], ["/tmp/java-spawn-input", "spawn-input.txt"], ["/tmp/java-spawn-denied", "spawn-invalid.txt"], ["/tmp/java-spawn-invalid", "spawn-invalid.txt", 0o755], ["/tmp/java-spawn-script", "spawn-script.sh", 0o755]]],
  ["--java-zero-spawn", "legacy", null, null, 96, "legacy fresh-image spawn", null, null, [], true],
  ["--java-zero-primitives", "primitives", null, null, 4164, "compiled Zero copy and pause"],
  ["--java-zero-posix-init", "posix-init", null, null, 40, "compiled HotSpot POSIX initialization"],
  ["--java-zero-os-init2", "os-init2", null, null, 264, "compiled HotSpot second-phase initialization"],
  ["--java-zero-threads", "threads", null, null, 416, "compiled engine-owned thread stacks"],
  ["--java-zero-threads", "legacy", null, null, 8, "compiled engine-owned thread stacksLegacy", null, null, [], true],
  ["--java-zero-errors", "errors", null, null, 392, "compiled SafeFetch and error signals"],
  ["--java-zero-errors", "legacy", null, null, 64, "legacy checked memory reads", null, null, [], true],
  ["--java-zero-memory", "memory", null, null, 832, "compiled Zero virtual memory"],
  ["--java-zero-memory", "legacy", null, null, 96, "legacy sparse virtual memory", null, null, [], true],
  ["--java-scalar-calls", "scalar-call", "scalar-call-worker", "java-scalar", 436, "compiled scalar FFI", "/tmp/java-scalar.wasm", null, [["/usr/bin/scalar-oversized", "scalar-oversized.wasm"]]],
  ["--java-once", "pthread-once", "pthread-once-worker", "java-once", 536, "compiled C/C++ pthread once", "/tmp/java-once.wasm"],
  ["--java-rwlocks", "pthread-rwlock", "pthread-rwlock-worker", "java-rwlock", 1076, "compiled C/C++ read/write locks", "/tmp/java-rwlock.wasm"],
  ["--java-tls-dtors", "tls-dtor", "tls-dtor-worker", "java-tls-dtor", 324, "compiled C++ TLS destruction", "/tmp/java-tls-dtor.wasm"],
  ["--java-tls-dtors", "tls-dtor", "tls-dtor-worker", "java-tls-dtor", 8, "resumable TLS fixture DSO teardown", null, null, [], false, ["teardown-yield"]],
  ["--java-constructor-keys", "constructor-key", "constructor-key-worker", "java-ctor", 112, "compiled constructor callbacks", null, null,
    [["/tmp/java-ctor-leaf.so.wasm", "constructor-leaf.wasm"]]],
  ["--java-keys", "pthread-key", "pthread-key-worker", "java-keys", 528, "compiled C/C++ pthread keys", null, null,
    [["/tmp/java-key-import.so.wasm", "pthread-key-import.wasm"]]],
  ["--java-semaphores", "pthread-semaphore", "pthread-semaphore-worker", "java-semaphore", 636, "compiled C/C++ semaphores"],
  ["--java-semaphore-schedules", "observer", null, null, 268, "controlled semaphore schedules", null, "controlled.so.wasm"],
  ["--java-conditions", "pthread-condition", "pthread-condition-worker", "java-condition", 504, "compiled C/C++ condition variables"],
  ["--java-condition-schedules", "observer", null, null, 236, "controlled condition schedules", null, "controlled.so.wasm"],
  ["--java-rwlock-schedules", "observer", null, null, 300, "controlled rwlock schedules", null, "controlled.so.wasm"],
  ["--java-allocator", "pthread-allocator", "pthread-allocator-worker", "java-allocator", 64 * 4, "compiled C/C++ concurrent allocator"],
  ["--java-stdio", "pthread-stdio", "pthread-stdio-worker", "java-stdio", 136 * 4, "compiled C/C++ concurrent stdio"],
  ["--java-exit", "pthread-exit", "pthread-exit-worker", "java-exit", 128 * 4, "compiled C/C++ exit registry"],
  ["--java-exit", "pthread-exit-pin", "pthread-exit-pin-worker", "java-exit-pin", 36 * 4, "process atexit callback code leases/fork repair"],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "exit callback admission/fork schedule", null, "controlled.so.wasm"],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "C++ exit callback admission/fork schedule", null, "controlled.so.wasm", [], false, ["cxa"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "pthread key admission/fork schedule", null, "controlled.so.wasm", [], false, ["key"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "TLS destructor admission/fork schedule", null, "controlled.so.wasm", [], false, ["tls"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "cleanup admission/fork schedule", null, "controlled.so.wasm", [], false, ["cleanup"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "paired first lease admission/fork schedule", null, "controlled.so.wasm", [], false, ["paired-first"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "paired leases admission/fork schedule", null, "controlled.so.wasm", [], false, ["paired"]],
  ["--java-exit", "pthread-exit-admission", null, null, 16, "exit registration admission"],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 204, "foreign exit callback code/home lifetime", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]]],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 112, "overlapping exit finalization and home close", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]], false, ["overlap"]],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 132, "isolated plain/C++ exit callback code ownership", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]], false, ["isolated"]],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 352, "nested exit callback cancellation and pthread_exit", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]], false, ["termination"]],
  ["--java-exit-scope", "finalization-cancel", null, null, 312, "repeated cancellation during cleanup/TLS/key finalization"],
  ["--java-exit-scope", "cancellation-fork", null, null, 624, "fork cancellation state, pending requests and cleanup phase"],
  ["--java-environment", "pthread-environment", "pthread-environment-worker", "java-environment", 440, "compiled C/C++ environment mutation", "/usr/bin/java-environment-exec"],
  ["--java-libc-state", "pthread-libc-state", "pthread-libc-state-worker", "java-libc-state", 512, "compiled C/C++ libc state"],
  ["--java-credentials", "pthread-credentials", "pthread-credentials-worker", "java-credentials", 448, "compiled C/C++ process credentials", "/usr/bin/java-credentials-exec"],
  ["--java-accounts", "pthread-accounts", "pthread-accounts-worker", "java-accounts", 420, "compiled C/C++ account snapshots"],
  ["--java-resource-limits", "pthread-rlimit", "pthread-rlimit-worker", "java-rlimit", 640, "compiled C/C++ descriptor, stack, memory, core and file-size resource limits", "/usr/bin/java-rlimit-exec"]
]) {
  if (!testOptions.has(flag)) continue;
  const directory = testOptions.get(flag);
  if (flag === "--java-zero-lookup") {
    const prefix = legacy ? "legacy-" : "";
    const libraryDir = legacy ? "/usr/lib/" : "/usr/lib/waste/shared-v1/";
    for (const role of ["alpha", "beta"])
      extraFiles.push([`${libraryDir}group-${role}.so.wasm`, `${prefix}group-${role}.wasm`]);
    for (const role of ["declared", "explicit", "failure", "replacement", "nul-needed", "empty-needed"])
      extraFiles.push([`/tmp/${prefix}group-${role}.so.wasm`, `${prefix}group-${role}.wasm`]);
    extraFiles.push([`${libraryDir}reloc-provider.so.wasm`, `${prefix}reloc-provider.wasm`]);
    for (const role of ["rogue", "consumer", "minimal", "breadth", "bad-data", "bad-function", "consumer-later"])
      extraFiles.push([`/tmp/${prefix}reloc-${role}.so.wasm`, `${prefix}reloc-${role === "consumer-later" ? "consumer" : role}.wasm`]);
    for (const role of ["top", "unrelated", "reentrant", "failure"])
      extraFiles.push([`/tmp/${prefix}lookup-scope-${role}.so.wasm`, `${prefix}scope-${role}.wasm`]);
    for (const role of ["top", "left", "right", "deep", "leaf"])
      extraFiles.push([`${libraryDir}lookup-scope-${role}.so.wasm`, `${prefix}scope-${role}.wasm`]);
    if (!legacy) extraFiles.push(
      ["/tmp/java-zero-lookup-dependent.so.wasm", "lookup-dependent.wasm"],
      ["/usr/lib/waste/shared-v1/lookup-base.so.wasm", "lookup-base.wasm"]);
  }
  const argv = ["--vfs-root", "src/vfs"];
  const provider = providerName ? `${directory}/${providerName}` : legacy ? "src/vfs/lib/libc.so.wasm" : "src/vfs/usr/lib/waste/shared-v1/libc.so.wasm";
  if (providerName) for (const path of ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"])
    argv.push("--stage-file", path, "644", provider);
  if (library) argv.push("--stage-file", `/tmp/${guestLibrary}.so.wasm`, "644", `${directory}/${library}.wasm`);
  if (execCopy) argv.push("--stage-file", execCopy, "755", `${directory}/${executable}.wasm`);
  for (const [name, file, mode] of extraFiles) argv.push("--stage-file", name, (mode ?? (name.startsWith("/usr/bin/") ? 0o755 : 0o644)).toString(8), `${directory}/${file}`);
  const args = flag === "--java-zero-spawn" ? ["portable"] : probeArgs;
  const setupArgv = [...argv];
  argv.push(`${directory}/${executable}.wasm`, ...args);
  const native = spawnSync("build/cli-rt/wasm", argv);
  assert.equal(native.status, 0, native.error?.message || decode(native.stderr));
  assert.equal(native.stdout.length, bytes, `${label}: native observation stream shape`);
  let loaderCancelReference = null;
  let loaderDtorCancelReference = null;
  if (flag === "--java-cleanup") {
    const loaderCancel = spawnSync("build/cli-rt/wasm", [
      ...setupArgv, `${directory}/${executable}.wasm`, "loader-cancel"]);
    assert.equal(loaderCancel.status, 0, loaderCancel.error?.message || decode(loaderCancel.stderr));
    assert.equal(loaderCancel.stdout.length, 8, "compiled DSO constructor cancellation observation size");
    loaderCancelReference = new Uint8Array(loaderCancel.stdout);
    const loaderDtorCancel = spawnSync("build/cli-rt/wasm", [
      ...setupArgv, `${directory}/${executable}.wasm`, "loader-dtor-cancel"]);
    assert.equal(loaderDtorCancel.status, 0, loaderDtorCancel.error?.message || decode(loaderDtorCancel.stderr));
    assert.equal(loaderDtorCancel.stdout.length, 12, "compiled DSO destructor cancellation observation size");
    loaderDtorCancelReference = new Uint8Array(loaderDtorCancel.stdout);
  }
  const files = {
    "/usr/bin/thread-probe": await readFile(`${directory}/${executable}.wasm`),
    [legacy ? "/lib/libc.so.wasm" : "/usr/lib/waste/shared-v1/libc.so.wasm"]: await readFile(provider)
  };
  if (library) files[`/tmp/${guestLibrary}.so.wasm`] = await readFile(`${directory}/${library}.wasm`);
  if (execCopy) files[execCopy] = {bytes: files["/usr/bin/thread-probe"], mode: 0o755};
  for (const [name, file, mode] of extraFiles) {
    const bytes = await readFile(`${directory}/${file}`);
    files[name] = mode === undefined ? bytes : {bytes, mode};
  }
  if (flag === "--java-zero-spawn") for (const name of ["/bin/sh", "/usr/bin/bash", "/usr/bin/true"])
    files[name] = {bytes: await readFile(`src/vfs${name}`), mode: 0o755};
  compiledProbes.push({label, args, reference: new Uint8Array(native.stdout), loaderCancelReference, loaderDtorCancelReference, files, once: flag === "--java-once", scalar: flag === "--java-scalar-calls", signals: flag === "--java-signals", zeroSignals: flag === "--java-zero-signals", zeroYield: flag === "--java-zero-yield" && !legacy, zeroPrimitives: flag === "--java-zero-primitives", zeroErrors: flag === "--java-zero-errors" && !legacy, osInit2: flag === "--java-zero-os-init2"});
}
// Exercise the wire boundary directly, independently of the friendly wrapper.
const {exports: abi} = await WebAssembly.instantiate(await WebAssembly.compile(engine), {
  waste_command_host: {monotonic_ns: () => BigInt(Math.floor(performance.now() * 1e6)),
    realtime_ns: () => 0n, random: () => -38}
});
const pointer = abi.waste_command_alloc(64);
const initialMemoryBytes = abi.memory.buffer.byteLength;
let options = new DataView(abi.memory.buffer, pointer, 64);
options.setUint32(0, 64, true); options.setUint32(4, 1024, true);
options.setUint32(8, 1024, true); options.setUint32(16, 1, true);
assert.equal(abi.waste_command_create(2, 0, 0, pointer, 64), 0);
assert.equal(abi.waste_command_create(1, 0, 16, pointer, 64), 0);
assert.equal(abi.waste_command_version(), 0x10002);
assert.equal(abi.waste_command_features(), 63);
assert.equal(abi.waste_command_create(1, 1, 32, pointer, 64), 0);
const parkedABI = abi.waste_command_create(1, 2, 63, pointer, 64);
assert(parkedABI);
assert.equal(abi.waste_command_destroy(parkedABI), 0);
options = new DataView(abi.memory.buffer, pointer, 64);
options.setUint32(40, 1, true);
assert.equal(abi.waste_command_create(1, 0, 7, pointer, 64), 0);
const current = abi.waste_command_create(1, 1, 31, pointer, 64);
assert(current > 0);
const usagePointer = abi.waste_command_alloc(328);
assert.equal(abi.waste_command_inspect(current, usagePointer, 328), 0);
assert.equal(new DataView(abi.memory.buffer, usagePointer, 328).getUint32(316, true), 1);
assert.equal(abi.waste_command_destroy(current), 0);
options = new DataView(abi.memory.buffer, pointer, 64);
options.setUint32(40, 1025, true);
assert.equal(abi.waste_command_create(1, 1, 31, pointer, 64), 0);
options = new DataView(abi.memory.buffer, pointer, 64);
options.setUint32(40, 0, true);
options.setUint32(44, 1, true);
assert.equal(abi.waste_command_create(1, 1, 31, pointer, 64), 0);
options = new DataView(abi.memory.buffer, pointer, 64);
options.setUint32(44, 0, true);
const first = abi.waste_command_create(1, 0, 7, pointer, 64);
assert(first > 0);
assert.equal(abi.waste_command_inspect(first, usagePointer, 328), 0);
assert.equal(new DataView(abi.memory.buffer, usagePointer, 328).getUint32(316, true), 0);
assert.equal(abi.waste_command_free(usagePointer), 0);
assert.equal(abi.waste_command_put_file(first, 0xfffffff0, 100, 0, 0, 0o644), -1);
assert.equal(abi.waste_command_inspect(first, pointer, 304), -1);
assert.equal(abi.waste_command_destroy(first), 0);
assert.equal(abi.waste_command_step(first), -5);
const second = abi.waste_command_create(1, 0, 7, pointer, 64);
assert(second > 0 && second !== first);
assert.equal(abi.waste_command_start(second, pointer, 64), -1);
assert.equal(abi.waste_command_destroy(second), 0);
assert.equal(abi.waste_command_free(pointer + 1), -5);
assert.equal(abi.waste_command_free(pointer), 0);
assert.equal(abi.waste_command_create(1, 0, 7, pointer, 64), 0);
assert(!WebAssembly.Module.exports(await WebAssembly.compile(engine)).some(e => e.name.startsWith("waste_wast_")));
const runtime = await createWaste({engine, files});
assert.deepEqual(runtime.abiVersion, {major: 1, minor: 2});
await parkingProbe(job => runtime.run(job));
console.log("PASS direct synchronization parking: timeout, cancellation and session reuse");
const result = await runtime.run({executable: "/usr/bin/awk", args: ["{print $1}"], stdin: "one two\nthree four\n"});
assert.equal(result.outcome, "exited");
assert.equal(result.exitCode, 0);
assert.equal(decode(result.stdout), "one\nthree\n");
assert.equal(result.stderr.length, 0);
assert.equal(result.resources.threadsPeak, 1);
const legacyPath = testOptions.get("--legacy-engine");
if (legacyPath) {
  const legacyEngine = await readFile(legacyPath);
  const legacyFiles = {...files};
  if (testOptions.has("--legacy-libc"))
    legacyFiles["/lib/libc.so.wasm"] = await readFile(testOptions.get("--legacy-libc"));
  const legacy = await createWaste({engine: legacyEngine, files: legacyFiles});
  assert.deepEqual(legacy.abiVersion, {major: 1, minor: 0});
  const old = await legacy.run({executable: "/usr/bin/awk", args: ['BEGIN {print "legacy"}']});
  assert.equal(decode(old.stdout), "legacy\n");
  assert.equal(old.resources.threadsPeak, undefined);
  await assert.rejects(legacy.run({executable: "/usr/bin/awk", limits: {maxThreads: 1}}), /thread limits/);
  legacy.dispose();
  const legacyWorker = await createWasteWorker({engine: legacyEngine, files: legacyFiles,
    workerFactory: () => new Worker(new URL("./embedding-worker-node.mjs", import.meta.url))});
  assert.deepEqual(legacyWorker.abiVersion, {major: 1, minor: 0});
  const oldWorker = await legacyWorker.run({executable: "/usr/bin/awk", args: ['BEGIN {print "legacy worker"}']});
  assert.equal(decode(oldWorker.stdout), "legacy worker\n");
  assert.equal(oldWorker.resources.threadsPeak, undefined);
  await assert.rejects(legacyWorker.run({executable: "/usr/bin/awk", limits: {maxThreads: 1}}), /thread limits/);
  const afterUnsupported = await legacyWorker.run({executable: "/usr/bin/awk", args: ['BEGIN {print "reused"}']});
  assert.equal(decode(afterUnsupported.stdout), "reused\n");
  await legacyWorker.dispose();
  console.log("PASS retained ABI 1.0 artifact: direct/worker execution, version negotiation and reuse");
}
const raw = await runtime.run({executable: "/usr/bin/awk",
  args: ['BEGIN { printf "a%cB", 0; print "error" > "/dev/stderr"; exit 7 }']});
assert.equal(raw.exitCode, 7);
assert.deepEqual([...raw.stdout], [97, 0, 66]);
assert.equal(decode(raw.stderr), "error\n");
const m4 = await runtime.run({executable: "/usr/bin/m4", stdin: "define(`name', `WASTE')name\n"});
assert.equal(m4.exitCode, 0);
assert.equal(decode(m4.stdout), "WASTE\n");
const dot = await runtime.run({executable: "/usr/bin/dot", args: ["-Tsvg", "-o", "/work/graph.svg"],
  stdin: "digraph { a -> b }", outputPaths: ["/work/graph.svg", "/work/missing"]});
assert.equal(dot.exitCode, 0, dot.message + decode(dot.stderr));
assert.match(decode(dot.outputFiles["/work/graph.svg"]), /<svg[\s>]/);
assert.match(decode(dot.outputFiles["/work/graph.svg"]), /a&#45;&gt;b|a-&gt;b/);
const nativeSVG = process.argv.find(arg => arg.startsWith("--native-svg="))?.slice("--native-svg=".length);
if (nativeSVG) assert.deepEqual(dot.outputFiles["/work/graph.svg"], new Uint8Array(await readFile(nativeSVG)));
assert.equal(dot.outputErrors["/work/missing"].code, 5);
const isolated = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN { print "fresh" }'], outputPaths: ["/work/graph.svg"]});
assert.equal(decode(isolated.stdout), "fresh\n");
assert(!isolated.outputFiles["/work/graph.svg"]);
const stream = await runtime.run({executable: "/usr/bin/awk", args: ["{print $1}"],
  stdin: (async function* () { yield "stream one\n"; await new Promise(r => setTimeout(r, 10)); yield "second two\n"; })()});
assert.equal(stream.exitCode, 0);
assert.equal(decode(stream.stdout), "stream\nsecond\n");
const throwingCleanup = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN {print "cleanup"}'], stdin: {
  [Symbol.asyncIterator]() { return this; }, async next() { return {done: true}; },
  return() { throw Error("cleanup callback failed"); }
}});
assert.equal(decode(throwingCleanup.stdout), "cleanup\n");
const inputStream = new ReadableStream({start(controller) { controller.enqueue(new TextEncoder().encode("readable one\n")); controller.close(); }});
const readable = await runtime.run({executable: "/usr/bin/awk", args: ["{print $1}"], stdin: inputStream});
assert.equal(decode(readable.stdout), "readable\n");
await new Promise(resolve => setTimeout(resolve, 0));
assert.equal(inputStream.locked, false);
const large = await runtime.run({executable: "/usr/bin/awk", args: ["{print $1}"], stdin: "x\n".repeat(5000)});
assert.equal(large.exitCode, 0);
assert.equal(decode(large.stdout), "x\n".repeat(5000));
const abort = new AbortController();
setTimeout(() => abort.abort(), 40);
const cancelled = await runtime.run({executable: "/usr/bin/awk", args: ["BEGIN { while (1) {} }"], signal: abort.signal, limits: {quantumMs: 1}});
assert.equal(cancelled.outcome, "cancelled");
assert.equal(cancelled.exitCode, null);
const timeout = await runtime.run({executable: "/usr/bin/awk", args: ["BEGIN { while (1) {} }"], limits: {timeoutMs: 10, quantumMs: 1}});
assert.equal(timeout.outcome, "timed_out");
const limited = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN { print "overflow" }'], limits: {maxOutputBytes: 2}});
assert.equal(limited.outcome, "limit");
const memoryLimited = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN {print "too much"}'], limits: {maxMemoryPages: 1}});
assert.equal(memoryLimited.outcome, "limit");
assert.match(memoryLimited.message, /memory/);
assert(memoryLimited.resources.memoryPagesPeak <= 1);
const instructionLimited = await runtime.run({executable: "/usr/bin/awk", args: ["BEGIN { while (1) {} }"], limits: {maxInstructions: 1000000n}});
assert.equal(instructionLimited.outcome, "limit");
assert.match(instructionLimited.message, /instruction/);
assert.equal(instructionLimited.resources.instructions, 1000000n);
const maxFilesystemBytes = Object.values(files).reduce((size, value) => size + value.length, 0) + 4096;
const fileLimited = await runtime.run({executable: "/usr/bin/awk",
  args: ['BEGIN { printf "%10000s", "x" > "/work/quota"; close("/work/quota") }'],
  limits: {maxFilesystemBytes}, outputPaths: ["/work/quota"]});
assert.equal(fileLimited.outcome, "limit");
assert.match(fileLimited.message, /filesystem/);
assert(fileLimited.resources.filesystemBytesPeak <= maxFilesystemBytes);
assert(fileLimited.outputFiles["/work/quota"].length <= 4096);
const bashBytes = await readFile("src/vfs/usr/bin/bash");
const signaled = await runtime.run({executable: "/usr/bin/bash", files: {"/usr/bin/bash": bashBytes},
  args: ["--norc", "-c", "kill -TERM $$"]});
assert.equal(signaled.outcome, "signaled");
assert.equal(signaled.signal, 15);
assert.equal(signaled.exitCode, null);
const processLimited = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN { system("printf child") }'],
  files: {"/usr/bin/bash": bashBytes}, limits: {maxProcesses: 1}});
assert.equal(processLimited.outcome, "limit");
assert.match(processLimited.message, /process/);
assert.equal(processLimited.resources.processesPeak, 1);
const threadLimited = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN { system("printf child") }'],
  files: {"/usr/bin/bash": bashBytes}, limits: {maxProcesses: 2, maxThreads: 1}});
assert.equal(threadLimited.outcome, "limit");
assert.match(threadLimited.message, /thread/);
assert.equal(threadLimited.resources.threadsPeak, 1);
assert.equal(threadLimited.resources.processesPeak, 1);
const threadAllowed = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN { system("printf child") }'],
  files: {"/usr/bin/bash": bashBytes}, limits: {maxProcesses: 2, maxThreads: 2}});
assert.equal(threadAllowed.exitCode, 0);
assert.equal(decode(threadAllowed.stdout), "child");
assert.equal(threadAllowed.resources.threadsPeak, 2);
assert.equal(threadAllowed.resources.processesPeak, 2);
await assert.rejects(runtime.run({executable: "/usr/bin/awk", limits: {maxThreads: 0}}), /maxThreads/);
const parameters = await runtime.run({executable: "/usr/bin/awk", cwd: "/tmp",
  env: {VALUE: "with space"}, files: {"/tmp/input": "first second\n"},
  args: ['BEGIN {print ENVIRON["VALUE"]; print ENVIRON["HOME"]} {print $1}', "input"]});
assert.equal(parameters.exitCode, 0);
assert.equal(decode(parameters.stdout), "with space\n\nfirst\n");
for (const withShell of [false, true]) {
  const shellFiles = withShell ? {"/usr/bin/bash": bashBytes} : {};
  const system = await runtime.run({executable: "/usr/bin/awk", files: shellFiles,
    args: ['BEGIN { status=system("printf child"); print ":" status }']});
  assert.equal(system.exitCode, 0);
  assert.equal(decode(system.stdout), withShell ? "child:0\n" : ":127\n");
  const pipe = await runtime.run({executable: "/usr/bin/awk", files: shellFiles,
    args: ['BEGIN { "printf pipe" | getline value; close("printf pipe"); print value }']});
  assert.equal(pipe.exitCode, 0);
  assert.equal(decode(pipe.stdout), withShell ? "pipe\n" : "\n");
  const syscmd = await runtime.run({executable: "/usr/bin/m4", files: shellFiles,
    stdin: "syscmd(`printf child')sysval\n"});
  assert.equal(syscmd.exitCode, 0);
  assert.equal(decode(syscmd.stdout), withShell ? "child0\n" : "127\n");
  const esyscmd = await runtime.run({executable: "/usr/bin/m4", files: shellFiles,
    stdin: "esyscmd(`printf captured') sysval\n"});
  assert.equal(esyscmd.exitCode, 0);
  assert.equal(decode(esyscmd.stdout), withShell ? "captured 0\n" : " 127\n");
}
const withoutProvider = await createWaste({engine, files: {"/usr/bin/awk": files["/usr/bin/awk"]}});
const providerFailure = await withoutProvider.run({executable: "/usr/bin/awk", args: ['BEGIN {print "missing"}']});
assert.equal(providerFailure.outcome, "failed");
withoutProvider.dispose();
const missing = await runtime.run({executable: "/usr/bin/missing"});
assert.equal(missing.outcome, "failed");
const trappingModule = new Uint8Array([0,97,115,109,1,0,0,0, 1,4,1,96,0,0,
  3,2,1,0, 7,10,1,6,95,115,116,97,114,116,0,0, 10,5,1,3,0,0,11]);
const trapped = await runtime.run({executable: "/usr/bin/trap", files: {"/usr/bin/trap": trappingModule}});
assert.equal(trapped.outcome, "trapped");
assert.equal(trapped.exitCode, null);
const after = await runtime.run({executable: "/usr/bin/awk", args: ['BEGIN { print "after" }']});
assert.equal(decode(after.stdout), "after\n");
for (const probe of compiledProbes) {
  if (probe.zeroErrors) await errorReportProbe(job => runtime.run(job), probe.files);
  if (probe.signals) await signalWaitProbe(job => runtime.run(job), probe.files);
  if (probe.zeroSignals) await signalWaitProbe(job => runtime.run(job), probe.files, null, "ZSIG");
  if (probe.zeroYield) await signalWaitProbe(job => runtime.run(job), probe.files, null, "YILD");
  if (probe.zeroPrimitives) await signalWaitProbe(job => runtime.run(job), probe.files, null, "SPIN");
  if (probe.scalar) await scalarCallProbe(job => runtime.run(job), probe.files);
  if (probe.once) await onceRecursionProbe(job => runtime.run(job), probe.files);
  const result = await runtime.run({executable: "/usr/bin/thread-probe", args: probe.args, files: probe.files});
  assert.equal(result.exitCode, 0, result.message + decode(result.stderr));
  assert.deepEqual(result.stdout, probe.reference, `standalone ${probe.label}: native output parity`);
  if (probe.loaderCancelReference) {
    const loaderCancel = await runtime.run({executable: "/tmp/java-cleanup.wasm",
      args: ["loader-cancel"], files: probe.files});
    assert.equal(loaderCancel.exitCode, 0, loaderCancel.message + decode(loaderCancel.stderr));
    assert.deepEqual(loaderCancel.stdout, probe.loaderCancelReference,
      "standalone DSO constructor cancellation: native output parity");
  }
  if (probe.loaderDtorCancelReference) {
    const loaderDtorCancel = await runtime.run({executable: "/tmp/java-cleanup.wasm",
      args: ["loader-dtor-cancel"], files: probe.files});
    assert.equal(loaderDtorCancel.exitCode, 0, loaderDtorCancel.message + decode(loaderDtorCancel.stderr));
    assert.deepEqual(loaderDtorCancel.stdout, probe.loaderDtorCancelReference,
      "standalone DSO destructor cancellation: native output parity");
  }
  if (probe.osInit2) {
    const exiting = await runtime.run({executable: "/usr/bin/thread-probe", args: ["exit"], files: probe.files});
    assert.equal(exiting.exitCode, 0, exiting.message + decode(exiting.stderr));
    assert.equal(decode(exiting.stdout), "STRTDONE");
  }
}
runtime.dispose();
await assert.rejects(runtime.run({executable: "/usr/bin/m4"}), /disposed/);
let nodeWorker;
const workerRuntime = await createWasteWorker({engine, files, workerFactory: () => {
  nodeWorker = new Worker(new URL("./embedding-worker-node.mjs", import.meta.url)); return nodeWorker;
}});
const workerAwk = await workerRuntime.run({executable: "/usr/bin/awk", args: ["{print $1}"], stdin: "one two\nthree four\n"});
assert.equal(workerAwk.exitCode, result.exitCode);
assert.deepEqual(workerAwk.stdout, result.stdout);
const workerDot = await workerRuntime.run({executable: "/usr/bin/dot", args: ["-Tsvg", "-o", "/work/graph.svg"],
  stdin: "digraph { a -> b }", outputPaths: ["/work/graph.svg"]});
assert.deepEqual(workerDot.outputFiles["/work/graph.svg"], dot.outputFiles["/work/graph.svg"]);
const workerStream = await workerRuntime.run({executable: "/usr/bin/awk", args: ["{print $1}"], stdin: (async function* () {
  yield "stream one\n"; await new Promise(r => setTimeout(r, 10)); yield "second two\n";
})()});
assert.deepEqual(workerStream.stdout, stream.stdout);
const workerAbort = new AbortController();
const working = workerRuntime.run({executable: "/usr/bin/awk", args: ["BEGIN { while (1) {} }"], signal: workerAbort.signal, limits: {quantumMs: 1}});
// Late input/cancellation for an old job must not affect the current session.
nodeWorker.postMessage({protocol: 1, type: "cancel", id: 1});
nodeWorker.postMessage({protocol: 1, type: "input", id: 1, sequence: 1, bytes: new Uint8Array([1])});
nodeWorker.emit("message", {protocol: 1, type: "result", id: 1, result: {outcome: "exited"}});
await assert.rejects(workerRuntime.run({executable: "/usr/bin/m4"}), /active run/);
setTimeout(() => workerAbort.abort(), 40);
assert.equal((await working).outcome, "cancelled");
await assert.rejects(workerRuntime.run({executable: "/usr/bin/awk", args: ["{print $1}"],
  limits: {maxInputBytes: 4}, stdin: (async function* () { yield "too long\n"; })()}), /input limit/);
await assert.rejects(workerRuntime.run({executable: "/usr/bin/awk", args: ["{print $1}"],
  stdin: (async function* () { throw Error("source failed"); })()}), /source failed/);
const workerAfter = await workerRuntime.run({executable: "/usr/bin/awk", args: ['BEGIN { print "after" }']});
assert.deepEqual(workerAfter.stdout, after.stdout);
const workerMemory = await workerRuntime.run({executable: "/usr/bin/awk", args: ['BEGIN {print "limit"}'], limits: {maxMemoryPages: 1}});
assert.equal(workerMemory.outcome, memoryLimited.outcome);
assert.deepEqual(workerRuntime.abiVersion, {major: 1, minor: 2});
await parkingProbe(job => workerRuntime.run(job));
console.log("PASS worker synchronization parking: timeout, cancellation and session reuse");
const workerThreads = await workerRuntime.run({executable: "/usr/bin/awk", args: ['BEGIN { system("printf child") }'],
  files: {"/usr/bin/bash": bashBytes}, limits: {maxProcesses: 2, maxThreads: 1}});
assert.equal(workerThreads.outcome, threadLimited.outcome);
assert.equal(workerThreads.resources.threadsPeak, 1);
assert.match(workerThreads.message, /thread/);
const workerInstructions = await workerRuntime.run({executable: "/usr/bin/awk", args: ["BEGIN {while (1) {}}"], limits: {maxInstructions: 1000000n}});
assert.equal(workerInstructions.resources.instructions, 1000000n);
const parallelRuntime = await createWasteWorker({engine, files, workerFactory: () =>
  new Worker(new URL("./embedding-worker-node.mjs", import.meta.url))});
const parallel = await Promise.all([
  workerRuntime.run({executable: "/usr/bin/awk", args: ['BEGIN { print "left" > "/work/shared" }'], outputPaths: ["/work/shared"]}),
  parallelRuntime.run({executable: "/usr/bin/awk", args: ['BEGIN { print "right" > "/work/shared" }'], outputPaths: ["/work/shared"]})
]);
assert.equal(decode(parallel[0].outputFiles["/work/shared"]), "left\n");
assert.equal(decode(parallel[1].outputFiles["/work/shared"]), "right\n");
await parallelRuntime.dispose();
for (const probe of compiledProbes) {
  if (probe.zeroErrors) await errorReportProbe(job => workerRuntime.run(job), probe.files);
  if (probe.signals) await signalWaitProbe(job => workerRuntime.run(job), probe.files);
  if (probe.zeroSignals) await signalWaitProbe(job => workerRuntime.run(job), probe.files, null, "ZSIG");
  if (probe.zeroYield) await signalWaitProbe(job => workerRuntime.run(job), probe.files, null, "YILD");
  if (probe.zeroPrimitives) await signalWaitProbe(job => workerRuntime.run(job), probe.files, null, "SPIN");
  if (probe.scalar) await scalarCallProbe(job => workerRuntime.run(job), probe.files);
  if (probe.once) await onceRecursionProbe(job => workerRuntime.run(job), probe.files);
  const result = await workerRuntime.run({executable: "/usr/bin/thread-probe", args: probe.args, files: probe.files});
  assert.equal(result.exitCode, 0, result.message + decode(result.stderr));
  assert.deepEqual(result.stdout, probe.reference, `worker ${probe.label}: native output parity`);
  if (probe.loaderCancelReference) {
    const loaderCancel = await workerRuntime.run({executable: "/tmp/java-cleanup.wasm",
      args: ["loader-cancel"], files: probe.files});
    assert.equal(loaderCancel.exitCode, 0, loaderCancel.message + decode(loaderCancel.stderr));
    assert.deepEqual(loaderCancel.stdout, probe.loaderCancelReference,
      "Blob worker DSO constructor cancellation: native output parity");
  }
  if (probe.loaderDtorCancelReference) {
    const loaderDtorCancel = await workerRuntime.run({executable: "/tmp/java-cleanup.wasm",
      args: ["loader-dtor-cancel"], files: probe.files});
    assert.equal(loaderDtorCancel.exitCode, 0, loaderDtorCancel.message + decode(loaderDtorCancel.stderr));
    assert.deepEqual(loaderDtorCancel.stdout, probe.loaderDtorCancelReference,
      "Blob worker DSO destructor cancellation: native output parity");
  }
  if (probe.osInit2) {
    const exiting = await workerRuntime.run({executable: "/usr/bin/thread-probe", args: ["exit"], files: probe.files});
    assert.equal(exiting.exitCode, 0, exiting.message + decode(exiting.stderr));
    assert.equal(decode(exiting.stdout), "STRTDONE");
  }
  console.log(`PASS ${probe.label}: native/standalone/worker output parity`);
}
await workerRuntime.dispose();
await workerRuntime.dispose();
if (testOptions.has("--java-libc-state")) {
  const directory = testOptions.get("--java-libc-state");
  const observations = await entropyCapabilityProbe(engine, await readFile(`${directory}/pthread-libc-state.wasm`),
    await readFile("src/vfs/usr/lib/waste/shared-v1/libc.so.wasm"));
  assert.equal(observations.length, 5);
  console.log("PASS entropy capabilities: unavailable/error/invalid abort guest; interrupted/success and session reuse");
}
const gzipBytes = gzipSync(engine).length;
assert(engine.length <= 1024 * 1024, "Command artifact exceeds initial measured 1 MiB budget");
assert(gzipBytes <= 256 * 1024, "Compressed command artifact exceeds initial measured 256 KiB budget");
const exampleMemoryBytes = {awk: result.engineMemoryBytes, m4: m4.engineMemoryBytes, dot: dot.engineMemoryBytes};
assert(Object.values(exampleMemoryBytes).every(size => size <= 128 * 1024 * 1024), "Examples exceed initial measured 128 MiB outer-memory budget");
const imports = WebAssembly.Module.imports(await WebAssembly.compile(engine));
assert.deepEqual(imports.map(value => `${value.module}.${value.name}`).sort(), [
  "waste_command_host.monotonic_ns", "waste_command_host.random", "waste_command_host.realtime_ns"]);
await writeFile("build/engine/logs/embedding-browser-results.json", JSON.stringify({
  passed: true, artifactBytes: engine.length, gzipBytes, initialMemoryBytes, exampleMemoryBytes,
  examples: ["awk", "m4", "dot"], exactNativeSVGParity: Boolean(nativeSVG),
  peakObservedEngineMemoryBytes: Math.max(result.engineMemoryBytes, m4.engineMemoryBytes, dot.engineMemoryBytes),
  imports
}, null, 2) + "\n");
console.log("PASS embedding Wasm and worker: AWK/M4/DOT, raw streams, files, isolation, streaming EOF, cancellation, timeout, limits and stale messages");
