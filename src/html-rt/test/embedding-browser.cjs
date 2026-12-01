#!/usr/bin/env node
// Real file:// gate for the standalone embedding consumer and Blob worker.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {spawn, spawnSync} = require("node:child_process");
const {pathToFileURL} = require("node:url");
const root = path.resolve(__dirname, "../../..");
const arguments_ = process.argv.slice(2);
const page = path.resolve(arguments_.find(argument => !argument.startsWith("--")) ||
  path.join(root, "build/html-rt/embedding/embedding.html"));
const compiledProbes = [];
for (const [flag, executable, library, guestLibrary, bytes, label, execCopy, providerName, extraFiles = [], legacy = false, probeArgs = []] of [
  ["--java-tls-templates", "tls-template", "tls-template-dso", "java-tls", 121 * 4, "mainTLS"],
  ["--java-pthreads", "pthread-main", "pthread-worker", "java-pthread", 112 * 4, "pthreads"],
  ["--java-mutexes", "pthread-mutex", "pthread-mutex-worker", "java-mutex", 96 * 4, "mutexes"],
  ["--java-callback-pins", "callback-pin", "callback-pin-worker", "java-callback", 304, "callbackPins", "/usr/bin/java-callback-exec"],
  ["--java-thread-finalization", "thread-finalize", "thread-finalize-worker", "java-finalize", 208, "threadFinalization"],
  ["--java-cleanup", "pthread-cleanup", "pthread-cleanup-worker", "java-cleanup", 340, "pthreadCleanup", "/tmp/java-cleanup.wasm", null,
    [["/tmp/java-loader-cancel.so.wasm", "pthread-loader-cancel-dso.wasm"],
      ["/tmp/java-loader-dtor-cancel.so.wasm", "pthread-loader-dtor-cancel-dso.wasm"]]],
  ["--java-signals", "pthread-signals", "pthread-signals-worker", "java-signals", 1028, "threadSignals", "/tmp/java-signals.wasm"],
  ["--java-zero-signals", "signals", null, null, 400, "zeroSignals"],
  ["--java-zero-calendar", "calendar", null, null, 460, "zeroCalendar"],
  ["--java-zero-system", "system", null, null, 268, "zeroSystem"],
  ["--java-zero-yield", "yield", null, null, 144, "zeroYield"],
  ["--java-zero-yield", "legacy", null, null, 36, "zeroYieldLegacy", null, null, [], true],
  ["--java-zero-file", "file", null, null, 512, "zeroFile"],
  ["--java-zero-file", "legacy", null, null, 96, "zeroFileLegacy", null, null, [], true],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 656, "zeroLookup"],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 400, "zeroLookupLegacy", null, null, [], true],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 320, "zeroLookupPromotion", null, null, [], false, ["promotion"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 320, "zeroLookupPromotionLegacy", null, null, [], true, ["promotion"]],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 256, "zeroLookupGlobalOrder", null, null, [], false, ["global-order"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 256, "zeroLookupGlobalOrderLegacy", null, null, [], true, ["global-order"]],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 412, "zeroLookupRelocation", null, null, [], false, ["relocation"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 412, "zeroLookupRelocationLegacy", null, null, [], true, ["relocation"]],
  ["--java-zero-lookup", "lookup", "provider", "java-zero-lookup", 200, "zeroLookupGroup", null, null, [], false, ["group"]],
  ["--java-zero-lookup", "legacy", "legacy-provider", "java-zero-lookup-legacy", 200, "zeroLookupGroupLegacy", null, null, [], true, ["group"]],
  ["--java-zero-forward", "shared", null, null, 24, "javaForwardShared", null, null, [["/usr/lib/waste/shared-v1/forward-leaf.so.wasm", "shared/forward-leaf.so.wasm"], ["/usr/lib/waste/shared-v1/forward-sibling.so.wasm", "shared/forward-sibling.so.wasm"], ["/tmp/forward-root.so.wasm", "shared/forward-root.so.wasm"], ["/tmp/forward-rogue.so.wasm", "shared/forward-rogue.so.wasm"]], false],
  ["--java-zero-forward", "legacy", null, null, 24, "javaForwardLegacy", null, null, [["/usr/lib/forward-leaf.so.wasm", "legacy/forward-leaf.so.wasm"], ["/usr/lib/forward-sibling.so.wasm", "legacy/forward-sibling.so.wasm"], ["/tmp/forward-root.so.wasm", "legacy/forward-root.so.wasm"], ["/tmp/forward-rogue.so.wasm", "legacy/forward-rogue.so.wasm"]], true],
  ["--java-zero-forward", "shared-exec", null, null, 16, "javaExecutableShared", null, null, [["/usr/lib/waste/shared-v1/forward-sibling.so.wasm", "shared/forward-sibling.so.wasm"]], false],
  ["--java-zero-forward", "legacy-exec", null, null, 16, "javaExecutableLegacy", null, null, [["/usr/lib/forward-sibling.so.wasm", "legacy/forward-sibling.so.wasm"]], true],
  ["--java-zero-forward", "shared-startup", null, null, 24, "javaStartupGroupShared", null, null, [["/usr/lib/waste/shared-v1/forward-startup-leaf.so.wasm", "shared/forward-startup-leaf.so.wasm"], ["/usr/lib/waste/shared-v1/forward-sibling.so.wasm", "shared/forward-sibling.so.wasm"], ["/usr/lib/waste/shared-v1/forward-descendant.so.wasm", "shared/forward-descendant.so.wasm"]], false],
  ["--java-zero-forward", "legacy-startup", null, null, 24, "javaStartupGroupLegacy", null, null, [["/usr/lib/forward-startup-leaf.so.wasm", "legacy/forward-startup-leaf.so.wasm"], ["/usr/lib/forward-sibling.so.wasm", "legacy/forward-sibling.so.wasm"], ["/usr/lib/forward-descendant.so.wasm", "legacy/forward-descendant.so.wasm"]], true],
  ["--java-zero-forward", "shared-weak", null, null, 36, "javaWeakImportsShared", null, null, [["/tmp/weak-link-strong.so.wasm", "shared/weak-link-strong.so.wasm"], ["/tmp/weak-link-consumer.so.wasm", "shared/weak-link-consumer.so.wasm"], ["/tmp/weak-link-provider.so.wasm", "shared/weak-link-provider.so.wasm"]], false],
  ["--java-zero-forward", "legacy-weak", null, null, 36, "javaWeakImportsLegacy", null, null, [["/tmp/weak-link-strong.so.wasm", "legacy/weak-link-strong.so.wasm"], ["/tmp/weak-link-consumer.so.wasm", "legacy/weak-link-consumer.so.wasm"], ["/tmp/weak-link-provider.so.wasm", "legacy/weak-link-provider.so.wasm"]], true],
  ["--java-zero-forward", "shared-cycle", null, null, 56, "javaDeclaredCycleShared", null, null, [["/usr/lib/waste/shared-v1/cycle-a.so.wasm", "shared/cycle-a.so.wasm"], ["/usr/lib/waste/shared-v1/cycle-b.so.wasm", "shared/cycle-b.so.wasm"]], false],
  ["--java-zero-forward", "legacy-cycle", null, null, 56, "javaDeclaredCycleLegacy", null, null, [["/usr/lib/cycle-a.so.wasm", "legacy/cycle-a.so.wasm"], ["/usr/lib/cycle-b.so.wasm", "legacy/cycle-b.so.wasm"]], true],
  ["--java-zero-tasks", "tasks", null, null, 356, "zeroTasks", "/tmp/java-zero-tasks.wasm"],
  ["--java-zero-tasks", "legacy", null, null, 96, "zeroTasksLegacy", null, null, [], true],
  ["--java-zero-spawn", "spawn", null, null, 664, "zeroSpawn", "/tmp/java-zero-spawn.wasm", null, [["/tmp/java-spawn-path/probe", "spawn.wasm", 0o755], ["/tmp/java-spawn-input", "spawn-input.txt"], ["/tmp/java-spawn-denied", "spawn-invalid.txt"], ["/tmp/java-spawn-invalid", "spawn-invalid.txt", 0o755], ["/tmp/java-spawn-script", "spawn-script.sh", 0o755]]],
  ["--java-zero-spawn", "legacy", null, null, 96, "zeroSpawnLegacy", null, null, [], true],
  ["--java-zero-primitives", "primitives", null, null, 4164, "zeroPrimitives"],
  ["--java-zero-posix-init", "posix-init", null, null, 40, "zeroPosixInit"],
  ["--java-zero-os-init2", "os-init2", null, null, 264, "zeroOsInit2"],
  ["--java-zero-threads", "threads", null, null, 416, "zeroThreads"],
  ["--java-zero-threads", "legacy", null, null, 8, "zeroThreadsLegacy", null, null, [], true],
  ["--java-zero-errors", "errors", null, null, 392, "zeroErrors"],
  ["--java-zero-errors", "legacy", null, null, 64, "zeroErrorsLegacy", null, null, [], true],
  ["--java-zero-memory", "memory", null, null, 832, "zeroMemory"],
  ["--java-zero-memory", "legacy", null, null, 96, "zeroMemoryLegacy", null, null, [], true],
  ["--java-scalar-calls", "scalar-call", "scalar-call-worker", "java-scalar", 436, "scalarCalls", "/tmp/java-scalar.wasm", null, [["/usr/bin/scalar-oversized", "scalar-oversized.wasm"]]],
  ["--java-once", "pthread-once", "pthread-once-worker", "java-once", 536, "pthreadOnce", "/tmp/java-once.wasm"],
  ["--java-rwlocks", "pthread-rwlock", "pthread-rwlock-worker", "java-rwlock", 1076, "rwlocks", "/tmp/java-rwlock.wasm"],
  ["--java-tls-dtors", "tls-dtor", "tls-dtor-worker", "java-tls-dtor", 324, "tlsDestructors", "/tmp/java-tls-dtor.wasm"],
  ["--java-tls-dtors", "tls-dtor", "tls-dtor-worker", "java-tls-dtor", 8, "tlsTeardownYield", null, null, [], false, ["teardown-yield"]],
  ["--java-constructor-keys", "constructor-key", "constructor-key-worker", "java-ctor", 112, "constructorKeys", null, null,
    [["/tmp/java-ctor-leaf.so.wasm", "constructor-leaf.wasm"]]],
  ["--java-keys", "pthread-key", "pthread-key-worker", "java-keys", 528, "keys", null, null,
    [["/tmp/java-key-import.so.wasm", "pthread-key-import.wasm"]]],
  ["--java-semaphores", "pthread-semaphore", "pthread-semaphore-worker", "java-semaphore", 636, "semaphores"],
  ["--java-semaphore-schedules", "observer", null, null, 268, "semaphoreSchedules", null, "controlled.so.wasm"],
  ["--java-conditions", "pthread-condition", "pthread-condition-worker", "java-condition", 504, "conditions"],
  ["--java-condition-schedules", "observer", null, null, 236, "conditionSchedules", null, "controlled.so.wasm"],
  ["--java-rwlock-schedules", "observer", null, null, 300, "rwlockSchedules", null, "controlled.so.wasm"],
  ["--java-allocator", "pthread-allocator", "pthread-allocator-worker", "java-allocator", 64 * 4, "allocator"],
  ["--java-stdio", "pthread-stdio", "pthread-stdio-worker", "java-stdio", 136 * 4, "stdio"],
  ["--java-exit", "pthread-exit", "pthread-exit-worker", "java-exit", 128 * 4, "exitRegistry"],
  ["--java-exit", "pthread-exit-pin", "pthread-exit-pin-worker", "java-exit-pin", 36 * 4, "exitPins"],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "exitForkSchedule", null, "controlled.so.wasm"],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "exitForkCxxSchedule", null, "controlled.so.wasm", [], false, ["cxa"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "keyForkSchedule", null, "controlled.so.wasm", [], false, ["key"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "tlsForkSchedule", null, "controlled.so.wasm", [], false, ["tls"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "cleanupForkSchedule", null, "controlled.so.wasm", [], false, ["cleanup"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "pairedFirstForkSchedule", null, "controlled.so.wasm", [], false, ["paired-first"]],
  ["--java-exit-fork-schedules", "observer", null, null, 72, "pairedForkSchedule", null, "controlled.so.wasm", [], false, ["paired"]],
  ["--java-exit", "pthread-exit-admission", null, null, 16, "exitAdmission"],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 204, "exitScope", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]]],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 112, "exitScopeOverlap", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]], false, ["overlap"]],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 132, "exitScopeIsolated", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]], false, ["isolated"]],
  ["--java-exit-scope", "main", "home", "exit-scope-home", 352, "exitScopeTermination", null, null,
    [["/tmp/exit-scope-provider.so.wasm", "provider.wasm"]], false, ["termination"]],
  ["--java-exit-scope", "finalization-cancel", null, null, 312, "finalizationRecancel"],
  ["--java-exit-scope", "cancellation-fork", null, null, 624, "forkCancellation"],
  ["--java-environment", "pthread-environment", "pthread-environment-worker", "java-environment", 440, "environment", "/usr/bin/java-environment-exec"],
  ["--java-libc-state", "pthread-libc-state", "pthread-libc-state-worker", "java-libc-state", 512, "libcState"],
  ["--java-credentials", "pthread-credentials", "pthread-credentials-worker", "java-credentials", 448, "credentials", "/usr/bin/java-credentials-exec"],
  ["--java-accounts", "pthread-accounts", "pthread-accounts-worker", "java-accounts", 420, "accounts"],
  ["--java-resource-limits", "pthread-rlimit", "pthread-rlimit-worker", "java-rlimit", 640, "resourceLimits", "/usr/bin/java-rlimit-exec"]
]) {
  const argument = arguments_.find(value => value.startsWith(flag + "="));
  if (!argument) continue;
  const directory = path.resolve(argument.slice(flag.length + 1));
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
  const argv = ["--vfs-root", path.join(root, "src/vfs")];
  const provider = providerName ? path.join(directory, providerName) : path.join(root, legacy ? "src/vfs/lib/libc.so.wasm" : "src/vfs/usr/lib/waste/shared-v1/libc.so.wasm");
  if (providerName) for (const name of ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"])
    argv.push("--stage-file", name, "644", provider);
  if (library) argv.push("--stage-file", `/tmp/${guestLibrary}.so.wasm`, "644", path.join(directory, library + ".wasm"));
  if (execCopy) argv.push("--stage-file", execCopy, "755", path.join(directory, executable + ".wasm"));
  for (const [name, file, mode] of extraFiles) argv.push("--stage-file", name, (mode ?? (name.startsWith("/usr/bin/") ? 0o755 : 0o644)).toString(8), path.join(directory, file));
  const args = flag === "--java-zero-spawn" ? ["portable"] : probeArgs;
  const setupArgv = [...argv];
  argv.push(path.join(directory, executable + ".wasm"), ...args);
  const native = spawnSync(path.join(root, "build/cli-rt/wasm"), argv);
  assert.equal(native.status, 0, native.error?.message || native.stderr.toString());
  assert.equal(native.stdout.length, bytes, `${label}: native observation stream shape`);
  let loaderCancelReference = null;
  let loaderDtorCancelReference = null;
  if (flag === "--java-cleanup") {
    const loaderCancel = spawnSync(path.join(root, "build/cli-rt/wasm"), [
      ...setupArgv, path.join(directory, executable + ".wasm"), "loader-cancel"]);
    assert.equal(loaderCancel.status, 0, loaderCancel.error?.message || loaderCancel.stderr.toString());
    assert.equal(loaderCancel.stdout.length, 8, "compiled DSO constructor cancellation observation size");
    loaderCancelReference = [...loaderCancel.stdout];
    const loaderDtorCancel = spawnSync(path.join(root, "build/cli-rt/wasm"), [
      ...setupArgv, path.join(directory, executable + ".wasm"), "loader-dtor-cancel"]);
    assert.equal(loaderDtorCancel.status, 0, loaderDtorCancel.error?.message || loaderDtorCancel.stderr.toString());
    assert.equal(loaderDtorCancel.stdout.length, 12, "compiled DSO destructor cancellation observation size");
    loaderDtorCancelReference = [...loaderDtorCancel.stdout];
  }
  const resources = [
    ["/usr/bin/thread-probe", path.join(directory, executable + ".wasm")],
    [legacy ? "/lib/libc.so.wasm" : "/usr/lib/waste/shared-v1/libc.so.wasm", provider]
  ];
  if (library) resources.push([`/tmp/${guestLibrary}.so.wasm`, path.join(directory, library + ".wasm")]);
  if (execCopy) resources.push([execCopy, path.join(directory, executable + ".wasm")]);
  for (const [name, file] of extraFiles) resources.push([name, path.join(directory, file)]);
  const fileModes = Object.fromEntries(extraFiles.filter(item => item[2] !== undefined).map(([name, , mode]) => [name, mode]));
  if (flag === "--java-zero-spawn") for (const name of ["/bin/sh", "/usr/bin/bash", "/usr/bin/true"]) {
    resources.push([name, path.join(root, "src/vfs", name)]); fileModes[name] = 0o755;
  }
  const files = Object.fromEntries(resources.map(([name, source]) => [name, fs.readFileSync(source).toString("base64")]));
  compiledProbes.push({label, files, fileModes, args, execCopy, reference: [...native.stdout], loaderCancelReference, loaderDtorCancelReference, once: flag === "--java-once", scalar: flag === "--java-scalar-calls", signals: flag === "--java-signals", zeroSignals: flag === "--java-zero-signals", zeroYield: flag === "--java-zero-yield" && !legacy, zeroPrimitives: flag === "--java-zero-primitives", zeroErrors: flag === "--java-zero-errors" && !legacy, osInit2: flag === "--java-zero-os-init2"});
}
assert(!arguments_.includes("--java-command") || compiledProbes.length === 0,
  "run compiled C/C++ probes separately from --java-command; the Java session uses a separate page workflow");
const logs = path.join(root, "build/engine/logs");
fs.mkdirSync(logs, {recursive: true});
const profile = fs.mkdtempSync(path.join(logs, "embedding-chromium-"));
const browser = spawn(process.env.WASTE_CHROMIUM || "chromium", ["--headless=new", "--remote-debugging-pipe",
  "--no-first-run", "--no-default-browser-check", "--disable-background-networking", "--disable-component-update",
  "--disable-sync", `--user-data-dir=${profile}`], {stdio: ["ignore", "ignore", "pipe", "pipe", "pipe"]});
let sequence = 0, input = Buffer.alloc(0), diagnostics = "";
const pending = new Map(), events = [], workerErrors = [];
function rejectPending(error) { for (const request of pending.values()) { clearTimeout(request.timer); request.reject(error); } pending.clear(); }
browser.on("error", error => rejectPending(Error(`Chromium launch failed: ${error}; ${diagnostics}`)));
browser.on("exit", (code, signal) => rejectPending(Error(
  `Chromium exited ${code} (${signal || "no signal"}): ${diagnostics}`)));
browser.stderr.on("data", bytes => { diagnostics = (diagnostics + bytes).slice(-8000); });
browser.stdio[3].on("error", error => rejectPending(Error(
  `Chromium protocol write pipe failed: ${error}; ${diagnostics}`)));
browser.stdio[4].on("error", error => rejectPending(Error(
  `Chromium protocol read pipe failed: ${error}; ${diagnostics}`)));
browser.stdio[4].on("data", bytes => {
  input = Buffer.concat([input, bytes]);
  for (let at; (at = input.indexOf(0)) >= 0;) {
    const message = JSON.parse(input.subarray(0, at)); input = input.subarray(at + 1);
    if (!message.id) {
      events.push(message);
      if (message.method === "Target.attachedToTarget") {
        const child = message.params.sessionId;
        (async () => {
          await call("Network.enable", {}, child);
          await call("Runtime.enable", {}, child);
          await call("Runtime.runIfWaitingForDebugger", {}, child);
        })().catch(error => { workerErrors.push(error.message); rejectPending(error); });
      }
      continue;
    }
    const request = pending.get(message.id);
    if (!request) continue;
    pending.delete(message.id); clearTimeout(request.timer);
    if (message.error) request.reject(Error(JSON.stringify(message.error))); else request.resolve(message.result);
  }
});
function call(method, params = {}, sessionId) {
  return new Promise((resolve, reject) => {
    const id = ++sequence, deadline = arguments_.some(argument =>
      argument.startsWith("--java-gc-thread=") || argument.startsWith("--java-thread-semantics=") ||
      argument.startsWith("--java-classloader=") || argument.startsWith("--java-external-jni=") ||
      argument.startsWith("--java-jars=") ||
      argument.startsWith("--java-shutdown=") || argument.startsWith("--java-fault-jni=") ||
      argument.startsWith("--java-fault-containment=") ||
      argument.startsWith("--java-timeout=") || argument.startsWith("--java-output-limit=") ||
      argument.startsWith("--java-memory-limit=") || argument.startsWith("--java-thread-limit=") ||
      argument.startsWith("--java-loader-unload=") || argument.startsWith("--java-classloader-unload=") ||
      argument.startsWith("--java-loader-dependency-unload="))
      ? 600000 : arguments_.some(argument => argument.startsWith("--java-processes="))
        ? 1200000 : arguments_.includes("--java-command") ? 180000 : 60000;
    const timer = setTimeout(() => { pending.delete(id); reject(Error(`Chromium timeout: ${method}`)); }, deadline);
    pending.set(id, {resolve, reject, timer});
    browser.stdio[3].write(JSON.stringify({id, method, params, sessionId}) + "\0");
  });
}
async function evaluate(session, expression) {
  const response = await call("Runtime.evaluate", {expression, awaitPromise: true, returnByValue: true}, session);
  if (response.exceptionDetails) throw Error(JSON.stringify(response.exceptionDetails));
  return response.result.value;
}
(async () => {
  const {targetId} = await call("Target.createTarget", {url: "about:blank"});
  const {sessionId} = await call("Target.attachToTarget", {targetId, flatten: true});
  await call("Network.enable", {}, sessionId); await call("Runtime.enable", {}, sessionId);
  await call("Target.setAutoAttach", {autoAttach: true, waitForDebuggerOnStart: true, flatten: true}, sessionId);
  await call("Page.enable", {}, sessionId);
  await call("Page.navigate", {url: pathToFileURL(page).href}, sessionId);
  const javaCommand = arguments_.includes("--java-command");
  const gcThreadFlag = arguments_.find(argument => argument.startsWith("--java-gc-thread="));
  const fileHeapFlag = arguments_.find(argument => argument.startsWith("--java-file-heap="));
  const mappedBuffersFlag = arguments_.find(argument => argument.startsWith("--java-mapped-buffers="));
  const threadSemanticsFlag = arguments_.find(argument => argument.startsWith("--java-thread-semantics="));
  const classLoaderFlag = arguments_.find(argument => argument.startsWith("--java-classloader="));
  const archivesFlag = arguments_.find(argument => argument.startsWith("--java-jars="));
  const streamsFlag = arguments_.find(argument => argument.startsWith("--java-streams="));
  const externalJniFlag = arguments_.find(argument => argument.startsWith("--java-external-jni="));
  const processFlag = arguments_.find(argument => argument.startsWith("--java-processes="));
  const shutdownFlag = arguments_.find(argument => argument.startsWith("--java-shutdown="));
  const faultJniFlag = arguments_.find(argument => argument.startsWith("--java-fault-jni="));
  const faultContainmentFlag = arguments_.find(argument => argument.startsWith("--java-fault-containment="));
  const faultClassFlag = arguments_.find(argument => argument.startsWith("--java-fault-class="));
  const timeoutFlag = arguments_.find(argument => argument.startsWith("--java-timeout="));
  const outputLimitFlag = arguments_.find(argument => argument.startsWith("--java-output-limit="));
  const memoryLimitFlag = arguments_.find(argument => argument.startsWith("--java-memory-limit="));
  const threadLimitFlag = arguments_.find(argument => argument.startsWith("--java-thread-limit="));
  const loaderUnloadFlag = arguments_.find(argument => argument.startsWith("--java-loader-unload="));
  const dependencyUnloadFlag = arguments_.find(argument => argument.startsWith("--java-loader-dependency-unload="));
  const classLoaderUnloadFlag = arguments_.find(argument => argument.startsWith("--java-classloader-unload="));
  const deadline = Date.now() + (mappedBuffersFlag || fileHeapFlag || gcThreadFlag || threadSemanticsFlag || classLoaderFlag || externalJniFlag ?
    600000 : shutdownFlag || faultContainmentFlag || faultJniFlag || timeoutFlag || outputLimitFlag || memoryLimitFlag || threadLimitFlag || loaderUnloadFlag || classLoaderUnloadFlag ? 600000 : processFlag ? 1200000 :
      javaCommand ? 180000 : 30000);
  while (!(await evaluate(sessionId, "Boolean(window.embedding?.ready)"))) {
    const error = await evaluate(sessionId, "window.embedding?.error");
    if (error) throw Error(error);
    if (Date.now() > deadline) throw Error("Embedding page failed to become ready");
    await new Promise(resolve => setTimeout(resolve, 50));
  }
  const lifecycleFlag = arguments_.find(argument => argument.startsWith("--thread-lifecycle="));
  if (lifecycleFlag) {
    const artifact = path.resolve(lifecycleFlag.slice("--thread-lifecycle=".length));
    const encoded = fs.readFileSync(artifact).toString("base64");
    const lifecycle = await evaluate(sessionId, `(async () => {
      let exp;
      const floating = (pointer, length) => Number(new TextDecoder().decode(
        new Uint8Array(exp.memory.buffer, pointer, length)));
      const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
      exp = (await WebAssembly.instantiate(bytes, {
        waste_host: {strtod:floating, strtof:floating}
      })).instance.exports;
      const status = exp.main();
      const memory = new Uint8Array(exp.memory.buffer);
      const start = exp.probe_error();
      let end = start;
      while (end < memory.length && memory[end]) end++;
      return {status, checks:exp.probe_checks(), failures:exp.probe_failures(),
        error:new TextDecoder().decode(memory.subarray(start, end))};
    })()`);
    assert.equal(lifecycle.status, 0, lifecycle.error);
    assert.equal(lifecycle.failures, 0, lifecycle.error);
    assert(lifecycle.checks > 0, "thread lifecycle checks did not execute");
    fs.writeFileSync(path.join(logs, "embedding-thread-lifecycle-browser-results.json"),
      JSON.stringify({page, artifact, ...lifecycle}, null, 2) + "\n");
    console.log(`embedding offline browser: C thread lifecycle passed (${lifecycle.checks} checks)`);
  }
  if (javaCommand) {
    const result = await evaluate(sessionId, `(async () => {
      const run = await embedding.run(embedding.examples.java);
      const decode = bytes => new TextDecoder().decode(bytes);
      return {outcome:run.outcome, exitCode:run.exitCode, output:decode(run.stderr)+decode(run.stdout),
        resources:{...run.resources, instructions:String(run.resources.instructions)},
        engineMemoryBytes:run.engineMemoryBytes};
    })()`);
    assert.equal(result.outcome, "exited", JSON.stringify(result));
    assert.equal(result.exitCode, 0, result.output);
    assert.match(result.output, /openjdk version "21\./i);
    assert(result.resources.threadsPeak >= 1);
    assert(result.resources.memoryPagesPeak >= 1);
    const requests = events.filter(event => event.method === "Network.requestWillBeSent")
      .map(event => event.params.request.url);
    assert(requests.includes(pathToFileURL(page).href));
    assert(requests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")),
      `External requests: ${requests}`);
    assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
    assert.deepEqual(workerErrors, []);
    assert(events.some(event => event.method === "Target.attachedToTarget" && event.params.targetInfo.type === "worker"));
    fs.writeFileSync(path.join(logs, "embedding-java-command-results.json"),
      JSON.stringify({page, ...result}, null, 2) + "\n");
    console.log(`embedding offline browser: Java command session passed (${result.resources.threadsPeak} threads, ` +
      `${result.resources.memoryPagesPeak} guest pages, ${result.engineMemoryBytes} engine bytes)`);
    if (archivesFlag) {
      const {javaArchiveInputs, javaArchiveProbe} = await import("./java-archive-probe.mjs");
      const directory = path.resolve(archivesFlag.slice("--java-jars=".length));
      const encoded = Object.fromEntries(javaArchiveInputs.map(([guest, relative]) =>
        [guest, fs.readFileSync(path.join(directory, relative)).toString("base64")]));
      const files = Object.fromEntries(Object.entries(encoded).map(([name, value]) =>
        [name, {bytes: Buffer.from(value, "base64"), mode: 0o644}]));
      const report = await javaArchiveProbe(async ({files: ignored, ...job}) => {
        const value = await evaluate(sessionId, `(async () => {
          const files = Object.fromEntries(Object.entries(${JSON.stringify(encoded)}).map(
            ([name, value]) => [name, {bytes:Uint8Array.from(atob(value), c => c.charCodeAt(0)), mode:0o644}]));
          const run = await embedding.run({...${JSON.stringify(job)}, files});
          return {outcome:run.outcome,exitCode:run.exitCode,message:run.message,
            stdout:Array.from(run.stdout),stderr:Array.from(run.stderr),elapsedNs:String(run.elapsedNs),
            resources:{threadsPeak:run.resources.threadsPeak,memoryPagesPeak:run.resources.memoryPagesPeak}};
        })()`);
        return {...value, stdout: Uint8Array.from(value.stdout), stderr: Uint8Array.from(value.stderr)};
      }, files);
      const archiveRequests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(archiveRequests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")));
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-jars-browser-results.json"),
        JSON.stringify({page, requests: archiveRequests, ...report}, null, 2) + "\n");
      console.log(`embedding offline browser: Java JAR compatibility passed (${report.pagesPeak} guest pages)`);
    }
    if (streamsFlag) {
      const classes = path.resolve(streamsFlag.slice("--java-streams=".length));
      const encodedFiles = Object.fromEntries(["JavaStreamEncodingProbe.class",
        "JavaStreamEncodingProbe$1.class", "JavaStreamEncodingProbe$2.class"].map(name => [
        `/tmp/${name}`, fs.readFileSync(path.join(classes, name)).toString("base64")]));
      const streams = await evaluate(sessionId, `(async () => {
        const files = Object.fromEntries(Object.entries(${JSON.stringify(encodedFiles)}).map(
          ([name, value]) => [name, Uint8Array.from(atob(value), c => c.charCodeAt(0))]));
        const run = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaStreamEncodingProbe"],
          files,
          limits:{timeoutMs:180000,maxOutputBytes:1048576}});
        return {outcome:run.outcome,exitCode:run.exitCode,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
          message:run.message,pages:run.resources.memoryPagesPeak};
      })()`);
      assert.equal(streams.outcome, "exited", streams.message || streams.output);
      assert.equal(streams.exitCode, 0, streams.output);
      assert.equal(streams.output, "Java streams and encodings: mark/reset, data streams, incremental/stateful streams, " +
        "UTF-8/UTF-16, ASCII, ISO-8859-1/2/15, Windows-1251/1252, KOI8-R, Shift_JIS, GBK/GB18030, " +
        "EUC-JP/EUC-KR, ISO-2022-JP, Big5, IBM037 and charset mappings passed\n");
      const streamRequests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(streamRequests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")));
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-streams-browser-results.json"),
        JSON.stringify({page, requests: streamRequests, ...streams}, null, 2) + "\n");
      console.log(`embedding offline browser: Java stream/charset probe passed (${streams.pages} guest pages)`);
    }
    if (shutdownFlag) {
      const classes = path.resolve(shutdownFlag.slice("--java-shutdown=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaShutdownProbe.class")).toString("base64");
      const shutdown = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const runMode = async mode => {
          const run = await embedding.run({...embedding.examples.java,
            args:["-cp","/tmp","JavaShutdownProbe",mode],
            files:{"/tmp/JavaShutdownProbe.class":{bytes,mode:0o644}},
            limits:{timeoutMs:120000,maxOutputBytes:1048576}});
          return {mode,outcome:run.outcome,exitCode:run.exitCode,
            output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
            message:run.message};
        };
        const results = [];
        for (const mode of ["exit","halt","uncaught"]) results.push(await runMode(mode));
        return results;
      })()`);
      const byMode = Object.fromEntries(shutdown.map(result => [result.mode, result]));
      assert.equal(byMode.exit.outcome, "exited", JSON.stringify(byMode.exit));
      assert.equal(byMode.exit.exitCode, 23, byMode.exit.output);
      assert.equal(byMode.exit.output, "main-before-exit\nshutdown-hook\n");
      assert.equal(byMode.halt.outcome, "exited", JSON.stringify(byMode.halt));
      assert.equal(byMode.halt.exitCode, 29, byMode.halt.output);
      assert.equal(byMode.halt.output, "main-before-halt\n");
      assert.equal(byMode.uncaught.outcome, "exited", JSON.stringify(byMode.uncaught));
      assert.equal(byMode.uncaught.exitCode, 1, byMode.uncaught.output);
      assert.match(byMode.uncaught.output, /expected-uncaught-java-probe/);
      fs.writeFileSync(path.join(logs, "embedding-java-shutdown-browser-results.json"),
        JSON.stringify({page, results:shutdown}, null, 2) + "\n");
      console.log("embedding offline browser: Java System.exit hook/status, Runtime.halt and uncaught exception passed");
    }
    if (externalJniFlag) {
      const directory = path.resolve(externalJniFlag.slice("--java-external-jni=".length));
      const externalFiles = Object.fromEntries([
        ["/tmp/JavaExternalJniProbe.class", "JavaExternalJniProbe.class"],
        ["/tmp/JavaJniBlockedGcProbe.class", "JavaJniBlockedGcProbe.class"],
        ["/tmp/java-external-jni.so.wasm", "java-external-jni.so.wasm"],
        ["/tmp/java-dependent-jni.so.wasm", "java-dependent-jni.so.wasm"],
        ["/tmp/java-scope-jni.so.wasm", "java-scope-jni.so.wasm"],
        ["/usr/lib/waste/shared-v1/java-loader-provider.so.wasm", "java-loader-provider.so.wasm"]
      ].map(([guestPath, name]) => [guestPath,
        fs.readFileSync(path.join(directory, name)).toString("base64")]));
      const external = await evaluate(sessionId, `(async () => {
        const files = Object.fromEntries(Object.entries(${JSON.stringify(externalFiles)}).map(
          ([name, value]) => [name, {bytes:Uint8Array.from(atob(value), c => c.charCodeAt(0)), mode:0o644}]));
        const run = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaExternalJniProbe"], files,
          limits:{timeoutMs:180000,maxOutputBytes:1048576}});
        return {outcome:run.outcome,exitCode:run.exitCode,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
          message:run.message,threadsPeak:run.resources.threadsPeak};
      })()`);
      assert.equal(external.outcome, "exited", external.message || external.output);
      assert.equal(external.exitCode, 0, external.output);
      assert.equal(external.output, "Java concurrent external guest JNI: 73\n");
      fs.writeFileSync(path.join(logs, "embedding-java-external-jni-browser-results.json"),
        JSON.stringify({page, ...external}, null, 2) + "\n");
      console.log(`embedding offline browser: external guest JNI passed (${external.threadsPeak} threads)`);
      for (const [mode, expected] of [
        ["yield", "Java yielding library constructor: peer blocked, initializer once, JNI 73\n"],
        ["dependency-yield", "Java yielding dependency constructor: peer blocked, provider once, parent once, JNI 73\n"],
        ["dependency-scope", "Java dependency-scoped JNI: provider method 73, constructor once\n"]
      ]) {
        const yielding = await evaluate(sessionId, `(async () => {
          const files = Object.fromEntries(Object.entries(${JSON.stringify(externalFiles)}).map(
            ([name, value]) => [name, {bytes:Uint8Array.from(atob(value), c => c.charCodeAt(0)), mode:0o644}]));
          const run = await embedding.run({...embedding.examples.java,
            args:["-cp","/tmp","JavaExternalJniProbe",${JSON.stringify(mode)}], files,
            limits:{timeoutMs:180000,maxOutputBytes:1048576}});
          return {outcome:run.outcome,exitCode:run.exitCode,
            output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
            message:run.message,threadsPeak:run.resources.threadsPeak};
        })()`);
        assert.equal(yielding.outcome, "exited", JSON.stringify(yielding));
        assert.equal(yielding.exitCode, 0, yielding.output);
        assert.equal(yielding.output, expected);
        const loaderRequests = events.filter(event => event.method === "Network.requestWillBeSent")
          .map(event => event.params.request.url);
        assert(loaderRequests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")),
          `External requests: ${loaderRequests}`);
        assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
        assert.deepEqual(workerErrors, []);
        fs.writeFileSync(path.join(logs, `embedding-java-loader-${mode}-browser-results.json`),
          JSON.stringify({page, requests: loaderRequests, ...yielding}, null, 2) + "\n");
        console.log(`embedding offline browser: Java ${mode} passed`);
      }
      const blockedGc = await evaluate(sessionId, `(async () => {
        const files = Object.fromEntries(Object.entries(${JSON.stringify(externalFiles)}).map(
          ([name, value]) => [name, {bytes:Uint8Array.from(atob(value), c => c.charCodeAt(0)), mode:0o644}]));
        const run = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaJniBlockedGcProbe"], files,
          limits:{timeoutMs:180000,maxOutputBytes:1048576}});
        return {outcome:run.outcome,exitCode:run.exitCode,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
          message:run.message,threadsPeak:run.resources.threadsPeak};
      })()`);
      assert.equal(blockedGc.outcome, "exited", JSON.stringify(blockedGc));
      assert.equal(blockedGc.exitCode, 0, blockedGc.output);
      assert.equal(blockedGc.output, "Java JNI blocked-call GC: object retained\n");
      console.log(`embedding offline browser: blocked JNI call survived concurrent GC (${blockedGc.threadsPeak} threads)`);
      const handlesGc = await evaluate(sessionId, `(async () => {
        const files = Object.fromEntries(Object.entries(${JSON.stringify(externalFiles)}).map(
          ([name, value]) => [name, {bytes:Uint8Array.from(atob(value), c => c.charCodeAt(0)), mode:0o644}]));
        const run = await embedding.run({...embedding.examples.java,
          args:["-Xmx16m","-cp","/tmp","JavaJniBlockedGcProbe","handles"], files,
          limits:{timeoutMs:180000,maxOutputBytes:1048576}});
        return {outcome:run.outcome,exitCode:run.exitCode,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
          message:run.message,threadsPeak:run.resources.threadsPeak};
      })()`);
      assert.equal(handlesGc.outcome, "exited", JSON.stringify(handlesGc));
      assert.equal(handlesGc.exitCode, 0, handlesGc.output);
      assert.equal(handlesGc.output, "Java JNI handle-table GC: 3 workers, 576 objects, Java/native safepoints, exceptions and 9 null checks verified\n");
      const handlesRequests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(handlesRequests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")));
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-jni-handles-browser-results.json"),
        JSON.stringify({page, requests: handlesRequests, ...handlesGc}, null, 2) + "\n");
      console.log(`embedding offline browser: JNI handle-table GC passed (${handlesGc.threadsPeak} threads)`);
    }
    if (faultContainmentFlag) {
      const {javaFaultInputs, javaFaultContainmentProbe} = await import("./java-fault-containment-probe.mjs");
      const directory = path.resolve(faultContainmentFlag.slice("--java-fault-containment=".length));
      const encoded = Object.fromEntries(javaFaultInputs.map(([guest, relative]) =>
        [guest, fs.readFileSync(path.join(directory, relative)).toString("base64")]));
      encoded["/usr/bin/echo"] = fs.readFileSync(path.join(root, "src/vfs/usr/bin/echo")).toString("base64");
      const inputs = Object.fromEntries(Object.entries(encoded).map(([name, value]) =>
        [name, {bytes: Buffer.from(value, "base64"), mode: name === "/usr/bin/echo" ? 0o755 : 0o644}]));
      const manifest = JSON.parse(fs.readFileSync(path.join(path.dirname(page), "manifest.json")));
      const report = await javaFaultContainmentProbe(async ({files, ...job}) => {
        const value = await evaluate(sessionId, `(async () => {
          const files = Object.fromEntries(Object.entries(${JSON.stringify(files ? encoded : {})}).map(
            ([name, value]) => [name, {bytes:Uint8Array.from(atob(value), c => c.charCodeAt(0)),
              mode:name === "/usr/bin/echo" ? 0o755 : 0o644}]));
          const run = await embedding.run({...${JSON.stringify(job)}, files});
          return {outcome:run.outcome,exitCode:run.exitCode,signal:run.signal,message:run.message,
            stdout:Array.from(run.stdout),stderr:Array.from(run.stderr),
            resources:{...run.resources,instructions:String(run.resources.instructions)}};
        })()`);
        return {...value, stdout: Uint8Array.from(value.stdout), stderr: Uint8Array.from(value.stderr)};
      }, inputs, manifest.resources.reduce((total, entry) => total + entry.bytes, 0),
      (name, count) => console.log(`embedding offline browser: Java containment ${count}: ${name} and recovery`));
      const requests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(requests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")));
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-fault-containment-browser-results.json"),
        JSON.stringify({page,requests,...report}, null, 2) + "\n");
    }
    if (faultJniFlag) {
      assert(faultClassFlag, "--java-fault-jni requires --java-fault-class");
      const directory = path.resolve(faultJniFlag.slice("--java-fault-jni=".length));
      const classes = path.resolve(faultClassFlag.slice("--java-fault-class=".length));
      const encodedClass = fs.readFileSync(path.join(classes, "JavaExternalJniFaultProbe.class"))
        .toString("base64");
      const encodedDso = fs.readFileSync(path.join(directory, "java-external-jni-fault.so.wasm"))
        .toString("base64");
      const fault = await evaluate(sessionId, `(async () => {
        const decode = value => Uint8Array.from(atob(value), c => c.charCodeAt(0));
        const run = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaExternalJniFaultProbe"],
          files:{"/tmp/JavaExternalJniFaultProbe.class":{bytes:decode(${JSON.stringify(encodedClass)}),mode:0o644},
            "/tmp/java-external-jni-fault.so.wasm":{bytes:decode(${JSON.stringify(encodedDso)}),mode:0o644}},
          limits:{timeoutMs:120000,maxOutputBytes:1048576}});
        return {outcome:run.outcome,exitCode:run.exitCode,message:run.message,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout)};
      })()`);
      assert.equal(fault.outcome, "trapped", JSON.stringify(fault));
      assert(fault.output.includes("before-external-jni-fault"), fault.output);
      assert(!fault.output.includes("after-external-jni-fault"), fault.output);
      const recovered = await evaluate(sessionId, `(async () => {
        const run = await embedding.run(embedding.examples.java);
        return {outcome:run.outcome,exitCode:run.exitCode,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout)};
      })()`);
      assert.equal(recovered.outcome, "exited", JSON.stringify(recovered));
      assert.equal(recovered.exitCode, 0, recovered.output);
      assert.match(recovered.output, /openjdk version "21\./i);
      fs.writeFileSync(path.join(logs, "embedding-java-fault-jni-browser-results.json"),
        JSON.stringify({page, fault, recovered}, null, 2) + "\n");
      console.log("embedding offline browser: external JNI guest trap contained; next Java command passed");
    }
    if (timeoutFlag) {
      const classes = path.resolve(timeoutFlag.slice("--java-timeout=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaTimeoutProbe.class")).toString("base64");
      const timeout = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const limited = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaTimeoutProbe"],
          files:{"/tmp/JavaTimeoutProbe.class":{bytes,mode:0o644}},
          limits:{timeoutMs:60000,maxOutputBytes:1048576}});
        const recovered = await embedding.run(embedding.examples.java);
        const decode = value => new TextDecoder().decode(value);
        return {limited:{outcome:limited.outcome,exitCode:limited.exitCode,message:limited.message,
            output:decode(limited.stderr)+decode(limited.stdout)},
          recovered:{outcome:recovered.outcome,exitCode:recovered.exitCode,
            output:decode(recovered.stderr)+decode(recovered.stdout)}};
      })()`);
      assert.equal(timeout.limited.outcome, "timed_out", JSON.stringify(timeout.limited));
      assert(timeout.limited.output.includes("before-java-timeout"), timeout.limited.output);
      assert(!timeout.limited.output.includes("after-java-timeout"), timeout.limited.output);
      assert.equal(timeout.recovered.outcome, "exited", JSON.stringify(timeout.recovered));
      assert.equal(timeout.recovered.exitCode, 0, timeout.recovered.output);
      assert.match(timeout.recovered.output, /openjdk version "21\./i);
      fs.writeFileSync(path.join(logs, "embedding-java-timeout-browser-results.json"),
        JSON.stringify({page, ...timeout}, null, 2) + "\n");
      console.log("embedding offline browser: Java wait timed out and next Java command passed");
    }
    if (outputLimitFlag) {
      const classes = path.resolve(outputLimitFlag.slice("--java-output-limit=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaOutputLimitProbe.class")).toString("base64");
      const outputLimit = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const limited = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaOutputLimitProbe"],
          files:{"/tmp/JavaOutputLimitProbe.class":{bytes,mode:0o644}},
          limits:{maxOutputBytes:65536}});
        const recovered = await embedding.run(embedding.examples.java);
        const decode = value => new TextDecoder().decode(value);
        return {limited:{outcome:limited.outcome,exitCode:limited.exitCode,message:limited.message,
            output:decode(limited.stderr)+decode(limited.stdout)},
          recovered:{outcome:recovered.outcome,exitCode:recovered.exitCode,
            output:decode(recovered.stderr)+decode(recovered.stdout)}};
      })()`);
      assert.equal(outputLimit.limited.outcome, "limit", JSON.stringify(outputLimit.limited));
      assert.match(outputLimit.limited.message, /output limit exceeded/i);
      assert(outputLimit.limited.output.includes("before-output-limit"), outputLimit.limited.output);
      assert(!outputLimit.limited.output.includes("after-output-limit"), outputLimit.limited.output);
      assert.equal(outputLimit.recovered.outcome, "exited", JSON.stringify(outputLimit.recovered));
      assert.equal(outputLimit.recovered.exitCode, 0, outputLimit.recovered.output);
      assert.match(outputLimit.recovered.output, /openjdk version "21\./i);
      fs.writeFileSync(path.join(logs, "embedding-java-output-limit-browser-results.json"),
        JSON.stringify({page, ...outputLimit}, null, 2) + "\n");
      console.log("embedding offline browser: Java output quota enforced and next Java command passed");
    }
    if (loaderUnloadFlag || classLoaderUnloadFlag || dependencyUnloadFlag) {
      const {javaLoaderUnloadProbe} = await import("./java-loader-unload-probe.mjs");
      const automatic = Boolean(classLoaderUnloadFlag);
      const dependency = Boolean(dependencyUnloadFlag);
      const directory = path.resolve((classLoaderUnloadFlag || dependencyUnloadFlag || loaderUnloadFlag).split("=").slice(1).join("="));
      const names = automatic ? ["JavaClassLoaderUnloadProbe.class", "JavaClassLoaderUnloadProbe$Loader.class",
        "JavaUnloadLibraryOwner.class", "java-unload-target.so.wasm", "java-unload-unadapted.so.wasm"] :
        ["JavaLoaderUnloadProbe.class", "java-jni-unload.so.wasm", "java-unload-target.so.wasm"];
      if (dependency) names.push("java-unload-provider.so.wasm");
      const encoded = Object.fromEntries(names.map(name =>
        [name === "java-unload-provider.so.wasm" ? `/usr/lib/waste/shared-v1/${name}` : `/tmp/${name}`,
          fs.readFileSync(path.join(directory, name)).toString("base64")]));
      const report = await evaluate(sessionId, `(async () => {
        const files = Object.fromEntries(Object.entries(${JSON.stringify(encoded)}).map(
          ([name, value]) => [name, {bytes:Uint8Array.from(atob(value), c => c.charCodeAt(0)), mode:0o644}]));
        return await (${javaLoaderUnloadProbe.toString()})(job => embedding.run(job), files, ${automatic}, ${dependency});
      })()`);
      const unloadRequests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(unloadRequests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")),
        `External requests: ${unloadRequests}`);
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, `embedding-java-${automatic ? "classloader-unload" : dependency ? "loader-dependency-unload" : "loader-unload"}-browser-results.json`),
        JSON.stringify({page, requests: unloadRequests, ...report}, null, 2) + "\n");
      console.log(`embedding offline browser: Java ${automatic ? "automatic class-loader" : "resumable JNI"} unload and subsequent Java command passed`);
    }
    if (threadLimitFlag) {
      const {javaThreadLimitProbe} = await import("./java-thread-limit-probe.mjs");
      const classes = path.resolve(threadLimitFlag.slice("--java-thread-limit=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaThreadLimitProbe.class")).toString("base64");
      const threadLimit = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        return await (${javaThreadLimitProbe.toString()})(job => embedding.run(job), {
          "/tmp/JavaThreadLimitProbe.class": {bytes, mode: 0o644}
        });
      })()`);
      const threadRequests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(threadRequests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")),
        `External requests: ${threadRequests}`);
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-thread-limit-browser-results.json"),
        JSON.stringify({page, requests: threadRequests, ...threadLimit}, null, 2) + "\n");
      console.log("embedding offline browser: Java thread quota and next Java command passed");
    }
    if (memoryLimitFlag) {
      const classes = path.resolve(memoryLimitFlag.slice("--java-memory-limit=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaMemoryLimitProbe.class")).toString("base64");
      const memoryLimit = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const limited = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaMemoryLimitProbe"],
          files:{"/tmp/JavaMemoryLimitProbe.class":{bytes,mode:0o644}},
          limits:{maxMemoryPages:512,maxOutputBytes:1048576}});
        const recovered = await embedding.run(embedding.examples.java);
        const decode = value => new TextDecoder().decode(value);
        return {limited:{outcome:limited.outcome,exitCode:limited.exitCode,message:limited.message,
            output:decode(limited.stderr)+decode(limited.stdout)},
          recovered:{outcome:recovered.outcome,exitCode:recovered.exitCode,
            output:decode(recovered.stderr)+decode(recovered.stdout)}};
      })()`);
      assert.equal(memoryLimit.limited.outcome, "limit", JSON.stringify(memoryLimit.limited));
      assert.match(memoryLimit.limited.message, /memory page limit exceeded/i);
      assert(memoryLimit.limited.output.includes("before-memory-limit"), memoryLimit.limited.output);
      assert.equal(memoryLimit.recovered.outcome, "exited", JSON.stringify(memoryLimit.recovered));
      assert.equal(memoryLimit.recovered.exitCode, 0, memoryLimit.recovered.output);
      assert.match(memoryLimit.recovered.output, /openjdk version "21\./i);
      fs.writeFileSync(path.join(logs, "embedding-java-memory-limit-browser-results.json"),
        JSON.stringify({page, ...memoryLimit}, null, 2) + "\n");
      console.log("embedding offline browser: Java memory quota enforced and next Java command passed");
    }
    if (processFlag) {
      const classes = path.resolve(processFlag.slice("--java-processes=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaProcessBuilderProbe.class"))
        .toString("base64");
      const utilities = Object.fromEntries([
        "/usr/bin/echo", "/usr/bin/cat", "/usr/bin/sleep", "/usr/bin/bash",
      ].map(name => [name,
        fs.readFileSync(path.join(root, "src/vfs", name)).toString("base64")]));
      const processes = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const decodeBase64 = value => Uint8Array.from(atob(value), c => c.charCodeAt(0));
        const files = {"/tmp/JavaProcessBuilderProbe.class":{bytes,mode:0o644}};
        for (const [name, value] of Object.entries(${JSON.stringify(utilities)}))
          files[name] = {bytes:decodeBase64(value),mode:0o755};
        const run = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaProcessBuilderProbe"],
          files,
          limits:{timeoutMs:600000,maxOutputBytes:1048576}});
        const decode = value => new TextDecoder().decode(value);
        return {outcome:run.outcome, exitCode:run.exitCode,
          output:decode(run.stderr)+decode(run.stdout), message:run.message,
          resources:{...run.resources, instructions:String(run.resources.instructions)},
          engineMemoryBytes:run.engineMemoryBytes};
      })()`);
      assert.equal(processes.outcome, "exited", JSON.stringify(processes));
      assert.equal(processes.exitCode, 0, processes.output);
      assert.equal(processes.output, "Java ProcessBuilder and pipe: child output\n");
      fs.writeFileSync(path.join(logs, "embedding-java-processes-browser-results.json"),
        JSON.stringify({page, ...processes}, null, 2) + "\n");
      console.log(`embedding offline browser: Java ProcessBuilder passed (${processes.resources.threadsPeak} threads, ` +
        `${processes.resources.memoryPagesPeak} guest pages, ${processes.engineMemoryBytes} engine bytes)`);

      const cancellation = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const decodeBase64 = value => Uint8Array.from(atob(value), c => c.charCodeAt(0));
        const files = {"/tmp/JavaProcessBuilderProbe.class":{bytes,mode:0o644}};
        for (const [name, value] of Object.entries(${JSON.stringify(utilities)}))
          files[name] = {bytes:decodeBase64(value),mode:0o755};
        const waiting = embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaProcessBuilderProbe","--wait-for-child"], files,
          limits:{timeoutMs:180000,maxOutputBytes:1048576}});
        await new Promise(resolve => setTimeout(resolve, 60000));
        embedding.cancel();
        const cancelled = await waiting;
        const decode = value => new TextDecoder().decode(value);
        const recovered = await embedding.run(embedding.examples.java);
        return {cancelled:{outcome:cancelled.outcome,exitCode:cancelled.exitCode,
            output:decode(cancelled.stdout)+decode(cancelled.stderr),message:cancelled.message,
            processesPeak:cancelled.resources.processesPeak,
            threadsPeak:cancelled.resources.threadsPeak},
          recovered:{outcome:recovered.outcome,exitCode:recovered.exitCode,
            output:decode(recovered.stderr)+decode(recovered.stdout)}};
      })()`);
      assert.equal(cancellation.cancelled.outcome, "cancelled",
        JSON.stringify(cancellation.cancelled));
      assert.match(cancellation.cancelled.output, /Java child is running; parent is waiting/,
        "cancellation should occur after Java started and blocked on the child");
      assert(cancellation.cancelled.processesPeak >= 2,
        "cancelled Java wait did not create a child process");
      assert.equal(cancellation.recovered.outcome, "exited",
        JSON.stringify(cancellation.recovered));
      assert.equal(cancellation.recovered.exitCode, 0, cancellation.recovered.stderr);
      assert.match(cancellation.recovered.output, /openjdk version "21\./i);
      fs.writeFileSync(path.join(logs, "embedding-java-process-cancel-browser-results.json"),
        JSON.stringify({page, ...cancellation}, null, 2) + "\n");
      console.log("embedding offline browser: parent cancellation during Java child wait and subsequent Java run passed");
    }
    if (mappedBuffersFlag) {
      const classes = path.resolve(mappedBuffersFlag.slice("--java-mapped-buffers=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaMappedBufferProbe.class")).toString("base64");
      const buffers = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const run = await embedding.run({...embedding.examples.java,
          args:["-Xms4m","-Xmx16m","-cp","/tmp","JavaMappedBufferProbe"],
          files:{"/tmp/JavaMappedBufferProbe.class":{bytes,mode:0o644}},
          limits:{timeoutMs:180000,maxOutputBytes:1048576}});
        return {outcome:run.outcome,exitCode:run.exitCode,message:run.message,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
          resources:{...run.resources,instructions:String(run.resources.instructions)},
          engineMemoryBytes:run.engineMemoryBytes};
      })()`);
      assert.equal(buffers.outcome, "exited", JSON.stringify(buffers));
      assert.equal(buffers.exitCode, 0, buffers.output);
      assert.equal(buffers.output, "Java mapped buffers: offsets, shared/private/readonly coherence, force/load, " +
        "resize, threads, closed/unlinked lifetime and zero length passed\n");
      const requests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(requests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")));
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-mapped-buffers-results.json"),
        JSON.stringify({page,requests,...buffers}, null, 2) + "\n");
      console.log(`embedding offline browser: Java mapped buffers passed (${buffers.resources.memoryPagesPeak} guest pages)`);
    }
    if (fileHeapFlag) {
      const classes = path.resolve(fileHeapFlag.slice("--java-file-heap=".length));
      const encoded = fs.readFileSync(path.join(classes, "JavaGcPressureProbe.class")).toString("base64");
      const heap = await evaluate(sessionId, `(async () => {
        const bytes = Uint8Array.from(atob(${JSON.stringify(encoded)}), c => c.charCodeAt(0));
        const run = await embedding.run({...embedding.examples.java,
          args:["-Xms4m","-Xmx16m","-XX:AllocateHeapAt=/tmp","-cp","/tmp","JavaGcPressureProbe"],
          files:{"/tmp/JavaGcPressureProbe.class":{bytes,mode:0o644}},
          limits:{timeoutMs:300000,maxOutputBytes:1048576}});
        return {outcome:run.outcome,exitCode:run.exitCode,message:run.message,
          output:new TextDecoder().decode(run.stderr)+new TextDecoder().decode(run.stdout),
          resources:{...run.resources,instructions:String(run.resources.instructions)},
          engineMemoryBytes:run.engineMemoryBytes};
      })()`);
      assert.equal(heap.outcome, "exited", JSON.stringify(heap));
      assert.equal(heap.exitCode, 0, heap.output);
      assert.equal(heap.output, "Java GC pressure: weak reference cleared, 16 live roots preserved, " +
        "83886080 bytes allocated\n");
      const requests = events.filter(event => event.method === "Network.requestWillBeSent")
        .map(event => event.params.request.url);
      assert(requests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")));
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-file-heap-results.json"),
        JSON.stringify({page,requests,...heap}, null, 2) + "\n");
      console.log(`embedding offline browser: Java file-backed heap passed (${heap.resources.memoryPagesPeak} guest pages)`);
    }
    if (gcThreadFlag) {
      const classes = path.resolve(gcThreadFlag.slice("--java-gc-thread=".length));
      const files = {};
      for (const name of ["JavaGcThreadProbe.class", "JavaGcThreadProbe$Worker.class",
        "JavaGcThreadProbe$SleepWorker.class", "JavaGcThreadProbe$RunnableWorker.class"]) {
        const encoded = fs.readFileSync(path.join(classes, name)).toString("base64");
        files[`/tmp/${name}`] =
          `Uint8Array.from(atob(${JSON.stringify(encoded)}), character => character.charCodeAt(0))`;
      }
      const gc = await evaluate(sessionId, `(async () => {
        const files = {${Object.entries(files).map(([name, bytes]) => `${JSON.stringify(name)}:${bytes}`).join(",")}};
        const run = await embedding.run({...embedding.examples.java,
          args:["-Xms4m","-Xmx16m","-cp","/tmp","JavaGcThreadProbe"], files,
          limits:{timeoutMs:600000,maxOutputBytes:1048576}});
        const decode = bytes => new TextDecoder().decode(bytes);
        return {outcome:run.outcome, exitCode:run.exitCode,
          output:decode(run.stderr)+decode(run.stdout), message:run.message,
          resources:{...run.resources, instructions:String(run.resources.instructions)},
          engineMemoryBytes:run.engineMemoryBytes};
      })()`);
      assert.equal(gc.outcome, "exited", JSON.stringify(gc));
      assert.equal(gc.exitCode, 0, gc.output);
      assert.equal(gc.output,
        "Java GC safepoint: 4 parked roots, runnable root and sleeping VM-transition root preserved, " +
        "83886080 bytes allocated\n");
      assert(gc.resources.threadsPeak >= 7, "GC test did not enroll all six workers");
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-gc-results.json"),
        JSON.stringify({page, ...gc}, null, 2) + "\n");
      console.log(`embedding offline browser: Java GC safepoint passed (${gc.resources.threadsPeak} threads, ` +
        `${gc.resources.memoryPagesPeak} guest pages, ${gc.engineMemoryBytes} engine bytes)`);
    }
    if (threadSemanticsFlag) {
      const classes = path.resolve(threadSemanticsFlag.slice("--java-thread-semantics=".length));
      const files = {};
      for (const name of ["JavaThreadSemanticsProbe.class", "JavaThreadSemanticsProbe$MonitorWorker.class",
        "JavaThreadSemanticsProbe$Parker.class", "JavaThreadSemanticsProbe$InterruptibleSleeper.class"]) {
        const encoded = fs.readFileSync(path.join(classes, name)).toString("base64");
        files[`/tmp/${name}`] =
          `Uint8Array.from(atob(${JSON.stringify(encoded)}), character => character.charCodeAt(0))`;
      }
      const semantics = await evaluate(sessionId, `(async () => {
        const files = {${Object.entries(files).map(([name, bytes]) => `${JSON.stringify(name)}:${bytes}`).join(",")}};
        const run = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaThreadSemanticsProbe"], files,
          limits:{timeoutMs:180000,maxOutputBytes:1048576}});
        const decode = bytes => new TextDecoder().decode(bytes);
        return {outcome:run.outcome, exitCode:run.exitCode,
          output:decode(run.stderr)+decode(run.stdout), message:run.message,
          resources:{...run.resources, instructions:String(run.resources.instructions)},
          engineMemoryBytes:run.engineMemoryBytes};
      })()`);
      assert.equal(semantics.outcome, "exited", JSON.stringify(semantics));
      assert.equal(semantics.exitCode, 0, semantics.output);
      assert.equal(semantics.output,
        "Java thread semantics: wait/notify, volatile/atomic publication, park/unpark, " +
        "interruption, interpreted stack walking, stack overflow, exceptions and reflection passed\n");
      assert(semantics.resources.threadsPeak >= 4, "Java semantics probe did not enroll its workers");
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-thread-semantics-browser-results.json"),
        JSON.stringify({page, ...semantics}, null, 2) + "\n");
      console.log(`embedding offline browser: Java thread semantics passed (` +
        `${semantics.resources.threadsPeak} threads, ${semantics.resources.memoryPagesPeak} guest pages, ` +
        `${semantics.engineMemoryBytes} engine bytes)`);
    }
    if (classLoaderFlag) {
      const classes = path.resolve(classLoaderFlag.slice("--java-classloader=".length));
      const files = {};
      for (const name of ["JavaClassLoaderRaceProbe.class", "JavaClassLoaderRaceProbe$Loader.class",
        "JavaClassLoaderRaceTarget.class"]) {
        const encoded = fs.readFileSync(path.join(classes, name)).toString("base64");
        files[`/tmp/${name}`] =
          `Uint8Array.from(atob(${JSON.stringify(encoded)}), character => character.charCodeAt(0))`;
      }
      const race = await evaluate(sessionId, `(async () => {
        const files = {${Object.entries(files).map(([name, bytes]) => `${JSON.stringify(name)}:${bytes}`).join(",")}};
        const run = await embedding.run({...embedding.examples.java,
          args:["-cp","/tmp","JavaClassLoaderRaceProbe"], files,
          limits:{timeoutMs:300000,maxOutputBytes:1048576}});
        const decode = bytes => new TextDecoder().decode(bytes);
        return {outcome:run.outcome, exitCode:run.exitCode,
          output:decode(run.stderr)+decode(run.stdout), message:run.message,
          resources:{...run.resources, instructions:String(run.resources.instructions)},
          engineMemoryBytes:run.engineMemoryBytes};
      })()`);
      assert.equal(race.outcome, "exited", JSON.stringify(race));
      assert.equal(race.exitCode, 0, race.output);
      assert.equal(race.output, "Java class-loader race: 12 threads, initializer once\n");
      assert(race.resources.threadsPeak >= 13, "class-loader probe did not enroll all workers");
      assert.equal(events.filter(event => event.method === "Runtime.exceptionThrown").length, 0);
      assert.deepEqual(workerErrors, []);
      fs.writeFileSync(path.join(logs, "embedding-java-classloader-browser-results.json"),
        JSON.stringify({page, ...race}, null, 2) + "\n");
      console.log(`embedding offline browser: Java class-loader race passed (` +
        `${race.resources.threadsPeak} threads, ${race.resources.memoryPagesPeak} guest pages, ` +
        `${race.engineMemoryBytes} engine bytes)`);
    }
    return;
  }
  const result = await evaluate(sessionId, `(async () => {
    const text = bytes => new TextDecoder().decode(bytes);
    const awk = await embedding.run(embedding.examples.awk);
    const streamed = await embedding.run({...embedding.examples.awk, stdin:(async function* () {
      yield 'stream one\\n'; await new Promise(resolve => setTimeout(resolve, 10)); yield 'second two\\n';
    })()});
    const raw = await embedding.run({executable:'/usr/bin/awk',
      args:['BEGIN { printf "a%cB", 0; print "error" > "/dev/stderr"; exit 7 }']});
    const m4 = await embedding.run({...embedding.examples.m4, stdin:"include(\u0060/work/input')", files:{'/work/input':'included\\n'}});
    const dot = await embedding.run(embedding.examples.dot);
    const svg = text(dot.outputFiles['/work/graph.svg']);
    const downloadVisible = !document.querySelector('#download').hidden;
    const looping = embedding.run({executable:'/usr/bin/awk', args:['BEGIN { while (1) {} }'], limits:{quantumMs:1}});
    setTimeout(() => embedding.cancel(), 50);
    const cancelled = await looping;
    const after = await embedding.run({...embedding.examples.awk, stdin:'fresh run\\n'});
    return {awk:{status:awk.exitCode,stdout:text(awk.stdout)}, streamed:text(streamed.stdout), raw:{status:raw.exitCode,stdout:Array.from(raw.stdout),stderr:text(raw.stderr)},
      m4:{status:m4.exitCode,stdout:text(m4.stdout)}, dot:{status:dot.exitCode,svg},
      cancelled:cancelled.outcome, after:text(after.stdout), downloadVisible,
      isolated:crossOriginIsolated, status:document.querySelector('#status').textContent};
  })()`);
  const {parkingProbe} = await import("./parking-probe.mjs");
  result.parking = await evaluate(sessionId, `(${parkingProbe.toString()})(job => embedding.run(job), () => embedding.cancel())`);
  assert.deepEqual(result.awk, {status: 0, stdout: "one\nthree\n"});
  assert.equal(result.streamed, "stream\nsecond\n");
  assert.deepEqual(result.raw, {status: 7, stdout: [97, 0, 66], stderr: "error\n"});
  assert.deepEqual(result.m4, {status: 0, stdout: "included\n"});
  assert.equal(result.dot.status, 0); assert.match(result.dot.svg, /<svg[\s>]/);
  assert.match(result.dot.svg, /<g id="edge1"/);
  const nativeSVG = path.join(logs, "embedding-native.svg");
  assert.equal(result.dot.svg, fs.readFileSync(nativeSVG, "utf8"), "native/browser file bytes");
  assert.equal(result.downloadVisible, true); assert.equal(result.cancelled, "cancelled");
  assert.equal(result.after, "fresh\n"); assert.equal(result.isolated, false);
  assert.equal(result.status, "Exited with status 0");
  for (const probe of compiledProbes) {
    const {signalWaitProbe} = await import("./signal-wait-probe.mjs");
    const {scalarCallProbe} = await import("./scalar-call-probe.mjs");
    const {onceRecursionProbe} = await import("./once-probe.mjs");
    const {errorReportProbe} = await import("./error-report-probe.mjs");
    const tls = await evaluate(sessionId, `(async () => {
      const files = Object.fromEntries(Object.entries(${JSON.stringify(probe.files)}).map(([name, value]) =>
        [name, Uint8Array.from(atob(value), character => character.charCodeAt(0))]));
      const executableCopy = ${JSON.stringify(probe.execCopy ?? null)};
      if (executableCopy) files[executableCopy] = {bytes: files[executableCopy], mode: 0o755};
      for (const [name, mode] of Object.entries(${JSON.stringify(probe.fileModes)}))
        files[name] = {bytes: files[name], mode};
      if (${probe.zeroErrors}) await (${errorReportProbe.toString()})(job => embedding.run(job), files, () => embedding.cancel());
      if (${probe.signals}) await (${signalWaitProbe.toString()})(job => embedding.run(job), files, () => embedding.cancel());
      if (${probe.zeroSignals}) await (${signalWaitProbe.toString()})(job => embedding.run(job), files, () => embedding.cancel(), "ZSIG");
      if (${probe.zeroYield}) await (${signalWaitProbe.toString()})(job => embedding.run(job), files, () => embedding.cancel(), "YILD");
      if (${probe.zeroPrimitives}) await (${signalWaitProbe.toString()})(job => embedding.run(job), files, () => embedding.cancel(), "SPIN");
      if (${probe.scalar}) await (${scalarCallProbe.toString()})(job => embedding.run(job), files, () => embedding.cancel());
      if (${probe.once}) await (${onceRecursionProbe.toString()})(job => embedding.run(job), files, () => embedding.cancel());
      const result = await embedding.run({executable:'/usr/bin/thread-probe', args:${JSON.stringify(probe.args)}, files});
      const loaderCancel = ${probe.loaderCancelReference ? "await embedding.run({executable:'/tmp/java-cleanup.wasm', args:['loader-cancel'], files})" : "null"};
      const loaderDtorCancel = ${probe.loaderDtorCancelReference ? "await embedding.run({executable:'/tmp/java-cleanup.wasm', args:['loader-dtor-cancel'], files})" : "null"};
      const streamPoints = ${probe.label === "pthreadCleanup" ? "await embedding.run({executable:'/tmp/java-cleanup.wasm', args:['stdio-points'], files})" : "null"};
      const exiting = ${probe.osInit2} ? await embedding.run({executable:'/usr/bin/thread-probe', args:['exit'], files}) : null;
      return {status:result.exitCode, outcome:result.outcome, message:result.message,
        stdout:Array.from(result.stdout), stderr:new TextDecoder().decode(result.stderr),
        loaderCancel:loaderCancel ? {status:loaderCancel.exitCode, outcome:loaderCancel.outcome,
          message:loaderCancel.message, stdout:Array.from(loaderCancel.stdout)} : null,
        loaderDtorCancel:loaderDtorCancel ? {status:loaderDtorCancel.exitCode, outcome:loaderDtorCancel.outcome,
          message:loaderDtorCancel.message, stdout:Array.from(loaderDtorCancel.stdout)} : null,
        streamPoints:streamPoints ? {status:streamPoints.exitCode, outcome:streamPoints.outcome,
          message:streamPoints.message, stdout:Array.from(streamPoints.stdout)} : null,
        exitStatus:exiting?.exitCode, exitOutput:exiting ? new TextDecoder().decode(exiting.stdout) : null};
    })()`);
    assert.equal(tls.status, 0, `${probe.label}: ${tls.outcome}: ${tls.message}; ${tls.stderr}`);
    assert.deepEqual(tls.stdout, probe.reference, `offline Blob worker ${probe.label}: native output parity`);
    if (probe.label === "pthreadCleanup") {
      assert.equal(tls.streamPoints.status, 0, `stdio cancellation: ${tls.streamPoints.message}`);
      assert.equal(tls.streamPoints.outcome, "exited");
      const streamBytes = Buffer.from(tls.streamPoints.stdout);
      assert.equal(streamBytes.length, 64);
      assert.deepEqual(Array.from({length: 16}, (_, i) => streamBytes.readUInt32LE(i * 4)),
        Array.from({length: 4}, () => [1, 1, 0, 1]).flat(),
        "stdio fseek/ftell/fflush/fclose cancellation and lock recovery");
    }
    if (probe.loaderCancelReference) {
      assert.equal(tls.loaderCancel.status, 0,
        `${probe.label} constructor cancellation: ${tls.loaderCancel.message}`);
      assert.deepEqual(tls.loaderCancel.stdout, probe.loaderCancelReference,
        `${probe.label} constructor cancellation: native/Blob worker output parity`);
    }
    if (probe.loaderDtorCancelReference) {
      assert.equal(tls.loaderDtorCancel.status, 0,
        `${probe.label} destructor cancellation: ${tls.loaderDtorCancel.message}`);
      assert.deepEqual(tls.loaderDtorCancel.stdout, probe.loaderDtorCancelReference,
        `${probe.label} destructor cancellation: native/Blob worker output parity`);
    }
    if (probe.osInit2) {
      assert.equal(tls.exitStatus, 0);
      assert.equal(tls.exitOutput, "STRTDONE");
    }
    result[probe.label] = {status: tls.status, bytes: tls.stdout.length,
      ...(tls.streamPoints ? {stdioPointBytes: tls.streamPoints.stdout} : {})};
  }
  const javaHomeFlag = arguments_.find(value => value.startsWith("--java-home-probe="));
  if (javaHomeFlag) {
    const directory = path.resolve(javaHomeFlag.slice("--java-home-probe=".length));
    const binary = [path.join(directory, "java-home.wasm"), path.join(directory, "java-properties.wasm"), path.join(directory, "java-boot.wasm"),
      path.join(root, "src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")].map(file => fs.readFileSync(file).toString("base64"));
    const runs = await evaluate(sessionId, `(async () => {
      const decode = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
      const files = {'/tmp/java-home.wasm': {bytes:decode(${JSON.stringify(binary[0])}),mode:0o755},
        '/tmp/java-props.wasm': {bytes:decode(${JSON.stringify(binary[1])}),mode:0o755},
        '/tmp/java-boot.wasm': {bytes:decode(${JSON.stringify(binary[2])}),mode:0o755},
        '/usr/lib/waste/shared-v1/libc.so.wasm': decode(${JSON.stringify(binary[3])})};
      const output = [];
      for (const executable of ['/tmp/java-home.wasm', '/tmp/java-props.wasm', '/tmp/java-boot.wasm']) {
        const run = await embedding.run({executable, files});
        output.push({status:run.exitCode, message:run.message, stdout:Array.from(run.stdout)});
      }
      return output;
    })()`);
    const expected = [
      [-1,2,1,0,71,1,0,71,1,-1,22,1,-1,22,1,-1,20,1,-1,2,1,-1,34,1,-1,14,-1,36,1,0,71,1,0,71,1,0,0,71,1,0,71,1,0,71,1],
      [1,0,1,1,1,1,1,1,1,1,1,2,1,1,1,1,2,2,1,1,2,3,1,3,4,1,3,5,1,1,1,0,0,1,1792],
      [0,1,0,1,0,1,1,1,0,0,0,1,1,1]
    ];
    for (const [index, run] of runs.entries()) {
      assert.equal(run.status, 0, run.message);
      const bytes = Buffer.from(run.stdout), words = expected[index];
      assert.equal(bytes.length, words.length * 4);
      assert.deepEqual(Array.from({length: words.length}, (_, i) => bytes.readInt32LE(i * 4)), words);
    }
    result.javaHome = {sessions: runs.length};
  }
  const jvmPathFlag = arguments_.find(value => value.startsWith("--java-jvm-path="));
  if (jvmPathFlag) {
    const executable = fs.readFileSync(path.resolve(jvmPathFlag.slice("--java-jvm-path=".length))).toString("base64");
    const provider = fs.readFileSync(path.join(root, "src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")).toString("base64");
    const run = await evaluate(sessionId, `(async () => {
      const decode = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
      const files = {'/tmp/java-jvm-path.wasm': {bytes:decode(${JSON.stringify(executable)}),mode:0o755},
        '/usr/lib/waste/shared-v1/libc.so.wasm': decode(${JSON.stringify(provider)})};
      const result = await embedding.run({executable:'/tmp/java-jvm-path.wasm', files});
      return {status:result.exitCode, message:result.message, stdout:Array.from(result.stdout)};
    })()`);
    assert.equal(run.status, 0, run.message);
    const bytes = Buffer.from(run.stdout);
    assert.equal(bytes.length, 68);
    assert.deepEqual(Array.from({length: 17}, (_, index) => bytes.readUInt32LE(index * 4)),
      [1, 71, 0, 1, 34, 1, 1, 1, 0, 1, 0, 1, 1, 1, 1792, 1, 23]);
    result.jvmPath = {bytes: bytes.length};
  }
  const budgetFlag = arguments_.find(value => value.startsWith("--java-memory-budget="));
  if (budgetFlag) {
    const executable = fs.readFileSync(path.resolve(budgetFlag.slice("--java-memory-budget=".length))).toString("base64");
    const provider = fs.readFileSync(path.join(root, "src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")).toString("base64");
    const runs = await evaluate(sessionId, `(async () => {
      const decode = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
      const files = {'/usr/bin/budget-probe': decode(${JSON.stringify(executable)}),
        '/usr/lib/waste/shared-v1/libc.so.wasm': decode(${JSON.stringify(provider)})};
      const output = [];
      for (const pages of [128, 256]) {
        const run = await embedding.run({executable:'/usr/bin/budget-probe', files, limits:{maxMemoryPages:pages}});
        output.push({status:run.exitCode, message:run.message, stdout:Array.from(run.stdout), peak:run.resources.memoryPagesPeak});
      }
      return output;
    })()`);
    for (const [index, run] of runs.entries()) {
      const limit = [128, 256][index], bytes = Buffer.from(run.stdout);
      assert.equal(run.status, 0, run.message);
      assert.equal(bytes.length, 80);
      for (const offset of [0, 32]) {
        assert.equal(bytes.readUInt32LE(offset), 1);
        assert.equal(bytes.readUInt32LE(offset + 4), 1);
        assert.equal(bytes.readBigUInt64LE(offset + 8), BigInt(limit));
        const used = bytes.readBigUInt64LE(offset + 16), peak = bytes.readBigUInt64LE(offset + 24);
        assert(used > 0n && used <= peak && peak <= BigInt(limit) && peak <= BigInt(run.peak));
      }
      assert.equal(bytes.readUInt32LE(64), 0);
      assert.equal(bytes.readUInt32LE(68), 71);
      assert.equal(bytes.readInt32LE(72), -1);
      assert.equal(bytes.readUInt32LE(76), 14);
    }
    result.memoryBudget = {sessions: runs.length};
  }
  const memoryInfoFlag = arguments_.find(value => value.startsWith("--java-memory-info="));
  if (memoryInfoFlag) {
    const directory = path.resolve(memoryInfoFlag.slice("--java-memory-info=".length));
    const [info, failure, provider] = ["memory-info.wasm", "memory-info-failure.wasm"].map(file =>
      fs.readFileSync(path.join(directory, file)).toString("base64")).concat(
      fs.readFileSync(path.join(root, "src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")).toString("base64"));
    const runs = await evaluate(sessionId, `(async () => {
      const decode = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
      const files = {'/tmp/memory-info.wasm':{bytes:decode(${JSON.stringify(info)}),mode:0o755},
        '/tmp/memory-info-failure.wasm':{bytes:decode(${JSON.stringify(failure)}),mode:0o755},
        '/usr/lib/waste/shared-v1/libc.so.wasm':decode(${JSON.stringify(provider)})};
      const output = [];
      for (const pages of [128, 256]) {
        const run = await embedding.run({executable:'/tmp/memory-info.wasm', files, limits:{maxMemoryPages:pages}});
        output.push({status:run.exitCode,message:run.message,stdout:Array.from(run.stdout)});
      }
      const failed = await embedding.run({executable:'/tmp/memory-info-failure.wasm', files});
      output.push({status:failed.exitCode,message:failed.message,stdout:Array.from(failed.stdout)});
      return output;
    })()`);
    for (const [index, run] of runs.slice(0, 2).entries()) {
      const bytes = Buffer.from(run.stdout);
      assert.equal(run.status, 0, run.message);
      assert.equal(bytes.length, 72);
      assert.deepEqual(Array.from({length:16}, (_, i) => bytes.readUInt32LE(i * 4)), Array(16).fill(1));
      assert.equal(bytes.readUInt32LE(64), [128, 256][index]);
      assert.equal(bytes.readUInt32LE(68), 0);
    }
    assert.equal(runs[2].status, 0, runs[2].message);
    assert.deepEqual(Array.from(Buffer.from(runs[2].stdout).values()), [1,1,1,1,1,1,1,1,2,1,1,1].flatMap(value => [value,0,0,0]));
    result.memoryInfo = {configuredSessions: 2, unknownBudgetErrors: 1};
  }
  const stateFlag = arguments_.find(value => value.startsWith("--java-libc-state="));
  if (stateFlag) {
    const {entropyCapabilityProbe} = await import("./entropy-capability.mjs");
    const directory = path.resolve(stateFlag.slice("--java-libc-state=".length));
    const payload = [path.join(root, "build/html-rt/wasm.wasm"), path.join(directory, "pthread-libc-state.wasm"),
      path.join(root, "src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")].map(file => fs.readFileSync(file).toString("base64"));
    const source = `const probe = ${entropyCapabilityProbe.toString()}; self.onmessage = async event => {
      try { self.postMessage({result: await probe(...event.data)}); }
      catch (error) { self.postMessage({error:String(error.stack || error)}); }
    };`;
    result.entropyCapabilities = await evaluate(sessionId, `new Promise((resolve, reject) => {
      const url = URL.createObjectURL(new Blob([${JSON.stringify(source)}], {type:'application/javascript'}));
      const worker = new Worker(url);
      const timer = setTimeout(() => {worker.terminate();URL.revokeObjectURL(url);reject(Error('entropy worker deadline'));}, 15000);
      worker.onmessage = event => {clearTimeout(timer);worker.terminate();URL.revokeObjectURL(url);
        event.data.error ? reject(Error(event.data.error)) : resolve(event.data.result);};
      worker.onerror = event => {clearTimeout(timer);worker.terminate();URL.revokeObjectURL(url);reject(Error(event.message));};
      worker.postMessage(${JSON.stringify(payload)}.map(value => Uint8Array.from(atob(value), c => c.charCodeAt(0))));
    })`);
    assert.equal(result.entropyCapabilities.length, 5);
  }
  const requests = events.filter(event => event.method === "Network.requestWillBeSent").map(event => event.params.request.url);
  assert(requests.includes(pathToFileURL(page).href));
  assert(requests.every(url => url === pathToFileURL(page).href || url.startsWith("blob:")), `External requests: ${requests}`);
  const exceptions = events.filter(event => event.method === "Runtime.exceptionThrown");
  assert.equal(exceptions.length, 0, JSON.stringify(exceptions));
  assert.deepEqual(workerErrors, []);
  assert(events.some(event => event.method === "Target.attachedToTarget" && event.params.targetInfo.type === "worker"));
  fs.writeFileSync(path.join(logs, "embedding-offline-results.json"), JSON.stringify({page, requests, ...result}, null, 2) + "\n");
  if (arguments_.some(argument => argument.startsWith("--java-exit-fork-schedules=")))
    fs.writeFileSync(path.join(logs, "embedding-exit-fork-schedule-browser-results.json"),
      JSON.stringify({page, requests, ...result}, null, 2) + "\n");
  if (arguments_.some(argument => argument.startsWith("--java-exit-scope=")))
    fs.writeFileSync(path.join(logs, "embedding-exit-scope-browser-results.json"),
      JSON.stringify({page, requests, ...result}, null, 2) + "\n");
  console.log("embedding offline browser: AWK/M4/DOT, exact SVG parity, Blob worker cancellation/reuse and no external requests passed");
})().catch(error => { console.error(error); process.exitCode = 1; }).finally(async () => {
  try { await call("Browser.close"); } catch {}
  browser.kill();
});
