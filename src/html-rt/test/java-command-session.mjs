import assert from "node:assert/strict";
import {mkdir, readFile, writeFile} from "node:fs/promises";
import path from "node:path";
import {createWaste} from "../command/waste.mjs";

const packageDir = path.resolve(process.argv[2] || "build/html-rt/embedding-java");
const manifest = JSON.parse(await readFile(path.join(packageDir, "manifest.json"), "utf8"));
assert(manifest.tools.includes("java"), "Java resource profile is absent");
assert(manifest.resources.reduce((total, resource) => total + resource.bytes, 0) <=
  manifest.limits.maxFilesystemBytes, "Java assets exceed the package filesystem limit");
assert(manifest.limits.maxThreads >= 32, "Java package does not declare thread capacity");

const files = Object.fromEntries(await Promise.all(manifest.resources.map(async resource => [
  resource.guestPath,
  {bytes: await readFile(path.join(packageDir, "resources", resource.guestPath)), mode: resource.mode}
])));
const engine = await readFile(path.join(packageDir, "wasm.wasm"));
const runtime = await createWaste({engine, files, limits: manifest.limits});
try {
  const result = await runtime.run({executable: "/usr/bin/java", args: ["-version"], cwd: "/root",
    limits: {timeoutMs: 120_000, maxOutputBytes: 1024 * 1024}});
  const output = new TextDecoder().decode(result.stderr) + new TextDecoder().decode(result.stdout);
  assert.equal(result.outcome, "exited", result.message);
  assert.equal(result.exitCode, 0, output);
  assert.match(output, /openjdk version "21\./i);
  assert(result.resources.threadsPeak >= 1, "command API omitted thread resource accounting");
  console.log(`PASS Java command session: OpenJDK 21, ${result.resources.threadsPeak} peak threads, ` +
    `${result.resources.memoryPagesPeak} peak guest pages, ${result.engineMemoryBytes} engine bytes, ` +
    `${Number(result.elapsedNs) / 1e9}s`);
  const faultFlag = process.argv.find(argument => argument.startsWith("--java-fault-containment="));
  if (faultFlag) {
    const {javaFaultInputs, javaFaultContainmentProbe} = await import("./java-fault-containment-probe.mjs");
    const directory = path.resolve(faultFlag.slice("--java-fault-containment=".length));
    const inputs = Object.fromEntries(await Promise.all(javaFaultInputs.map(async ([guest, relative]) =>
      [guest, await readFile(path.join(directory, relative))])));
    inputs["/usr/bin/echo"] = {bytes: await readFile(path.resolve("src/vfs/usr/bin/echo")), mode: 0o755};
    const report = await javaFaultContainmentProbe(job => runtime.run(job), inputs,
      manifest.resources.reduce((total, entry) => total + entry.bytes, 0),
      (name, count) => console.log(`PASS Java containment ${count}: ${name} and recovery`));
    const logs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(logs, {recursive: true});
    await writeFile(path.join(logs, "embedding-java-fault-containment-command-results.json"),
      JSON.stringify(report, null, 2) + "\n");
  }
  const threadLimitFlag = process.argv.find(argument => argument.startsWith("--java-thread-limit="));
  if (threadLimitFlag) {
    const {javaThreadLimitProbe} = await import("./java-thread-limit-probe.mjs");
    const classes = path.resolve(threadLimitFlag.slice("--java-thread-limit=".length));
    const report = await javaThreadLimitProbe(job => runtime.run(job), {
      "/tmp/JavaThreadLimitProbe.class": await readFile(path.join(classes, "JavaThreadLimitProbe.class"))
    });
    const logs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(logs, {recursive: true});
    await writeFile(path.join(logs, "embedding-java-thread-limit-command-results.json"),
      JSON.stringify(report, null, 2) + "\n");
    console.log("PASS Java thread quota and subsequent Java command recovery");
  }
  const unloadFlag = process.argv.find(argument => argument.startsWith("--java-loader-unload="));
  const classUnloadFlag = process.argv.find(argument => argument.startsWith("--java-classloader-unload="));
  const dependencyUnloadFlag = process.argv.find(argument => argument.startsWith("--java-loader-dependency-unload="));
  if (unloadFlag || classUnloadFlag || dependencyUnloadFlag) {
    const {javaLoaderUnloadProbe} = await import("./java-loader-unload-probe.mjs");
    const automatic = Boolean(classUnloadFlag);
    const dependency = Boolean(dependencyUnloadFlag);
    const directory = path.resolve((classUnloadFlag || dependencyUnloadFlag || unloadFlag).split("=").slice(1).join("="));
    const names = automatic ? ["JavaClassLoaderUnloadProbe.class", "JavaClassLoaderUnloadProbe$Loader.class",
      "JavaUnloadLibraryOwner.class", "java-unload-target.so.wasm", "java-unload-unadapted.so.wasm"] :
      ["JavaLoaderUnloadProbe.class", "java-jni-unload.so.wasm", "java-unload-target.so.wasm"];
    if (dependency) names.push("java-unload-provider.so.wasm");
    const files = Object.fromEntries(await Promise.all(names.map(async name =>
      [name === "java-unload-provider.so.wasm" ? `/usr/lib/waste/shared-v1/${name}` : `/tmp/${name}`,
        {bytes: await readFile(path.join(directory, name)), mode: 0o644}])));
    const report = await javaLoaderUnloadProbe(job => runtime.run(job), files, automatic, dependency);
    const logs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(logs, {recursive: true});
    await writeFile(path.join(logs, `embedding-java-${automatic ? "classloader-unload" : dependency ? "loader-dependency-unload" : "loader-unload"}-command-results.json`),
      JSON.stringify(report, null, 2) + "\n");
    console.log(`PASS Java ${automatic ? "automatic class-loader" : "resumable JNI"} unload and subsequent Java command`);
  }
  const gcFlag = process.argv.find(argument => argument.startsWith("--java-gc-thread="));
  if (gcFlag) {
    const classes = path.resolve(gcFlag.slice("--java-gc-thread=".length));
    const files = Object.fromEntries(await Promise.all([
      "JavaGcThreadProbe.class", "JavaGcThreadProbe$Worker.class",
      "JavaGcThreadProbe$SleepWorker.class", "JavaGcThreadProbe$RunnableWorker.class"
    ].map(async name => [`/tmp/${name}`, await readFile(path.join(classes, name))])));
    const gc = await runtime.run({executable: "/usr/bin/java",
      args: ["-Xms4m", "-Xmx16m", "-cp", "/tmp", "JavaGcThreadProbe"], cwd: "/root", files,
      limits: {timeoutMs: 600_000, maxOutputBytes: 1024 * 1024}});
    const gcOutput = new TextDecoder().decode(gc.stderr) + new TextDecoder().decode(gc.stdout);
    assert.equal(gc.outcome, "exited", gc.message || gcOutput);
    assert.equal(gc.exitCode, 0, gcOutput);
    assert.equal(gcOutput,
      "Java GC safepoint: 4 parked roots, runnable root and sleeping VM-transition root preserved, " +
      "83886080 bytes allocated\n");
    assert(gc.resources.threadsPeak >= 7, "GC test did not enroll all six workers");
    const report = {outcome: gc.outcome, exitCode: gc.exitCode, output: gcOutput,
      resources: {...gc.resources, instructions: String(gc.resources.instructions)},
      engineMemoryBytes: gc.engineMemoryBytes, elapsedNs: String(gc.elapsedNs)};
    const logs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(logs, {recursive: true});
    await writeFile(path.join(logs, "embedding-java-gc-command-results.json"),
      JSON.stringify(report, null, 2) + "\n");
    console.log(`PASS Java command GC safepoint: ${gc.resources.threadsPeak} peak threads, ` +
      `${gc.resources.memoryPagesPeak} peak guest pages, ${gc.resources.filesystemBytesPeak} peak filesystem bytes, ` +
      `${gc.resources.instructions} instructions, ${gc.engineMemoryBytes} engine bytes, ` +
      `${Number(gc.elapsedNs) / 1e9}s`);
  }
  const threadFlag = process.argv.find(argument => argument.startsWith("--java-thread-semantics="));
  if (threadFlag) {
    const classes = path.resolve(threadFlag.slice("--java-thread-semantics=".length));
    const names = ["JavaThreadSemanticsProbe.class", "JavaThreadSemanticsProbe$MonitorWorker.class",
      "JavaThreadSemanticsProbe$Parker.class", "JavaThreadSemanticsProbe$InterruptibleSleeper.class"];
    const files = Object.fromEntries(await Promise.all(names.map(async name =>
      [`/tmp/${name}`, await readFile(path.join(classes, name))])));
    const run = await runtime.run({executable: "/usr/bin/java",
      args: ["-cp", "/tmp", "JavaThreadSemanticsProbe"], cwd: "/root", files,
      limits: {timeoutMs: 180_000, maxOutputBytes: 1024 * 1024}});
    const output = new TextDecoder().decode(run.stderr) + new TextDecoder().decode(run.stdout);
    assert.equal(run.outcome, "exited", run.message || output);
    assert.equal(run.exitCode, 0, output);
    assert.equal(output,
      "Java thread semantics: wait/notify, volatile/atomic publication, park/unpark, " +
      "interruption, interpreted stack walking, stack overflow, exceptions and reflection passed\n");
    assert(run.resources.threadsPeak >= 4, "Java semantics probe did not enroll its workers");
    const report = {outcome: run.outcome, exitCode: run.exitCode, output,
      resources: {...run.resources, instructions: String(run.resources.instructions)},
      engineMemoryBytes: run.engineMemoryBytes, elapsedNs: String(run.elapsedNs)};
    const logs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(logs, {recursive: true});
    await writeFile(path.join(logs, "embedding-java-thread-semantics-command-results.json"),
      JSON.stringify(report, null, 2) + "\n");
    console.log(`PASS Java command thread semantics: ${run.resources.threadsPeak} peak threads, ` +
      `${run.resources.memoryPagesPeak} peak guest pages, ${Number(run.elapsedNs) / 1e9}s`);
  }
  const classLoaderFlag = process.argv.find(argument => argument.startsWith("--java-classloader="));
  if (classLoaderFlag) {
    const classes = path.resolve(classLoaderFlag.slice("--java-classloader=".length));
    const names = ["JavaClassLoaderRaceProbe.class", "JavaClassLoaderRaceProbe$Loader.class",
      "JavaClassLoaderRaceTarget.class"];
    const files = Object.fromEntries(await Promise.all(names.map(async name =>
      [`/tmp/${name}`, await readFile(path.join(classes, name))])));
    const race = await runtime.run({executable: "/usr/bin/java",
      args: ["-cp", "/tmp", "JavaClassLoaderRaceProbe"], cwd: "/root", files,
      limits: {timeoutMs: 300_000, maxOutputBytes: 1024 * 1024}});
    const output = new TextDecoder().decode(race.stderr) + new TextDecoder().decode(race.stdout);
    assert.equal(race.outcome, "exited", race.message || output);
    assert.equal(race.exitCode, 0, output);
    assert.equal(output, "Java class-loader race: 12 threads, initializer once\n");
    assert(race.resources.threadsPeak >= 13, "class-loader probe did not enroll all workers");
    const report = {outcome: race.outcome, exitCode: race.exitCode, output,
      resources: {...race.resources, instructions: String(race.resources.instructions)},
      engineMemoryBytes: race.engineMemoryBytes, elapsedNs: String(race.elapsedNs)};
    const logs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(logs, {recursive: true});
    await writeFile(path.join(logs, "embedding-java-classloader-command-results.json"),
      JSON.stringify(report, null, 2) + "\n");
    console.log(`PASS Java class-loader race: ${race.resources.threadsPeak} peak threads, ` +
      `${race.resources.memoryPagesPeak} peak guest pages, ${Number(race.elapsedNs) / 1e9}s`);
  }
  const archivesFlag = process.argv.find(argument => argument.startsWith("--java-jars="));
  if (archivesFlag) {
    const {javaArchiveInputs, javaArchiveProbe} = await import("./java-archive-probe.mjs");
    const directory = path.resolve(archivesFlag.slice("--java-jars=".length));
    const files = Object.fromEntries(await Promise.all(javaArchiveInputs.map(async ([guest, relative]) =>
      [guest, {bytes: await readFile(path.join(directory, relative)), mode: 0o644}])));
    const report = await javaArchiveProbe(job => runtime.run(job), files);
    const logs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(logs, {recursive: true});
    await writeFile(path.join(logs, "embedding-java-jars-command-results.json"), JSON.stringify(report, null, 2) + "\n");
    console.log(`PASS Java JAR compatibility in command API: ${report.pagesPeak} guest pages`);
  }
  const streamsFlag = process.argv.find(argument => argument.startsWith("--java-streams="));
  if (streamsFlag) {
    const classes = path.resolve(streamsFlag.slice("--java-streams=".length));
    const files = Object.fromEntries(await Promise.all(
      ["JavaStreamEncodingProbe.class", "JavaStreamEncodingProbe$1.class", "JavaStreamEncodingProbe$2.class"].map(async name =>
        [`/tmp/${name}`, await readFile(path.join(classes, name))])));
    const streams = await runtime.run({executable: "/usr/bin/java",
      args: ["-cp", "/tmp", "JavaStreamEncodingProbe"], cwd: "/root", files,
      limits: {timeoutMs: 180_000, maxOutputBytes: 1024 * 1024}});
    const output = new TextDecoder().decode(streams.stderr) + new TextDecoder().decode(streams.stdout);
    assert.equal(streams.outcome, "exited", streams.message || output);
    assert.equal(streams.exitCode, 0, output);
    assert.equal(output, "Java streams and encodings: mark/reset, data streams, incremental/stateful streams, " +
      "UTF-8/UTF-16, ASCII, ISO-8859-1/2/15, Windows-1251/1252, KOI8-R, Shift_JIS, GBK/GB18030, " +
      "EUC-JP/EUC-KR, ISO-2022-JP, Big5, IBM037 and charset mappings passed\n");
    const streamLogs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(streamLogs, {recursive: true});
    await writeFile(path.join(streamLogs, "embedding-java-streams-command-results.json"),
      JSON.stringify({outcome: streams.outcome, exitCode: streams.exitCode, output,
        pages: streams.resources.memoryPagesPeak, elapsedNs: String(streams.elapsedNs)}, null, 2) + "\n");
    console.log(`PASS Java stream/charset command test: ${streams.resources.memoryPagesPeak} peak guest pages, ` +
      `${Number(streams.elapsedNs) / 1e9}s`);
  }
  const externalJniFlag = process.argv.find(argument => argument.startsWith("--java-external-jni="));
  if (externalJniFlag) {
    const directory = path.resolve(externalJniFlag.slice("--java-external-jni=".length));
    const files = Object.fromEntries(await Promise.all([
      ["/tmp/JavaExternalJniProbe.class", "JavaExternalJniProbe.class"],
      ["/tmp/JavaJniBlockedGcProbe.class", "JavaJniBlockedGcProbe.class"],
      ["/tmp/java-external-jni.so.wasm", "java-external-jni.so.wasm"],
      ["/tmp/java-dependent-jni.so.wasm", "java-dependent-jni.so.wasm"],
      ["/tmp/java-scope-jni.so.wasm", "java-scope-jni.so.wasm"],
      ["/usr/lib/waste/shared-v1/java-loader-provider.so.wasm", "java-loader-provider.so.wasm"]
    ].map(async ([guestPath, name]) => [guestPath,
      {bytes: await readFile(path.join(directory, name)), mode: 0o644}])));
    const native = await runtime.run({executable: "/usr/bin/java",
      args: ["-cp", "/tmp", "JavaExternalJniProbe"], cwd: "/root", files,
      limits: {timeoutMs: 180_000, maxOutputBytes: 1024 * 1024}});
    const output = new TextDecoder().decode(native.stderr) + new TextDecoder().decode(native.stdout);
    assert.equal(native.outcome, "exited", native.message || output);
    assert.equal(native.exitCode, 0, output);
    assert.equal(output, "Java concurrent external guest JNI: 73\n");
    console.log(`PASS Java external guest JNI in command API: ${native.resources.threadsPeak} peak threads, ` +
      `${Number(native.elapsedNs) / 1e9}s`);
    for (const [mode, expected] of [
      ["yield", "Java yielding library constructor: peer blocked, initializer once, JNI 73\n"],
      ["dependency-yield", "Java yielding dependency constructor: peer blocked, provider once, parent once, JNI 73\n"],
      ["dependency-scope", "Java dependency-scoped JNI: provider method 73, constructor once\n"]
    ]) {
      const yielding = await runtime.run({executable: "/usr/bin/java",
        args: ["-cp", "/tmp", "JavaExternalJniProbe", mode], cwd: "/root", files,
        limits: {timeoutMs: 180000, maxOutputBytes: 1048576}});
      const yieldingOutput = new TextDecoder().decode(yielding.stderr) + new TextDecoder().decode(yielding.stdout);
      assert.equal(yielding.outcome, "exited", yielding.message || yieldingOutput);
      assert.equal(yielding.exitCode, 0, yieldingOutput);
      assert.equal(yieldingOutput, expected);
      const yieldLogs = path.resolve(packageDir, "../../../build/engine/logs");
      await mkdir(yieldLogs, {recursive: true});
      await writeFile(path.join(yieldLogs, `embedding-java-loader-${mode}-command-results.json`),
        JSON.stringify({outcome: yielding.outcome, exitCode: yielding.exitCode, output: yieldingOutput,
          threadsPeak: yielding.resources.threadsPeak}, null, 2) + "\n");
      console.log(`PASS Java ${mode} and initialized JNI call in command API`);
    }
    const blockedGc = await runtime.run({executable: "/usr/bin/java",
      args: ["-cp", "/tmp", "JavaJniBlockedGcProbe"], cwd: "/root", files,
      limits: {timeoutMs: 180_000, maxOutputBytes: 1024 * 1024}});
    const blockedOutput = new TextDecoder().decode(blockedGc.stderr) +
      new TextDecoder().decode(blockedGc.stdout);
    assert.equal(blockedGc.outcome, "exited", blockedGc.message || blockedOutput);
    assert.equal(blockedGc.exitCode, 0, blockedOutput);
    assert.equal(blockedOutput, "Java JNI blocked-call GC: object retained\n");
    console.log(`PASS Java JNI blocked-call GC in command API: ${blockedGc.resources.threadsPeak} peak threads`);
    const handlesGc = await runtime.run({executable: "/usr/bin/java",
      args: ["-Xmx16m", "-cp", "/tmp", "JavaJniBlockedGcProbe", "handles"], cwd: "/root", files,
      limits: {timeoutMs: 180_000, maxOutputBytes: 1024 * 1024}});
    const handlesOutput = new TextDecoder().decode(handlesGc.stderr) + new TextDecoder().decode(handlesGc.stdout);
    assert.equal(handlesGc.outcome, "exited", handlesGc.message || handlesOutput);
    assert.equal(handlesGc.exitCode, 0, handlesOutput);
    assert.equal(handlesOutput, "Java JNI handle-table GC: 3 workers, 576 objects, Java/native safepoints, exceptions and 9 null checks verified\n");
    const handlesLogs = path.resolve(packageDir, "../../../build/engine/logs");
    await mkdir(handlesLogs, {recursive: true});
    await writeFile(path.join(handlesLogs, "embedding-java-jni-handles-command-results.json"),
      JSON.stringify({outcome: handlesGc.outcome, exitCode: handlesGc.exitCode, output: handlesOutput,
        threadsPeak: handlesGc.resources.threadsPeak}, null, 2) + "\n");
    console.log(`PASS Java JNI handle-table GC in command API: ${handlesGc.resources.threadsPeak} peak threads`);
  }
} finally {
  runtime.dispose();
}
