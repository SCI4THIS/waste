// Production Java commands, shared by the direct consumer and offline browser.
export const javaFaultInputs = [
  ["/tmp/JavaExternalJniFaultProbe.class", "runtime-tests/classes/JavaExternalJniFaultProbe.class"],
  ["/tmp/java-external-jni-fault.so.wasm", "external-jni/java-external-jni-fault.so.wasm"],
  ...["JavaHostFailureProbe", "JavaMemoryLimitProbe", "JavaOutputLimitProbe",
    "JavaThreadLimitProbe", "JavaTimeoutProbe"].map(name =>
    [`/tmp/${name}.class`, `runtime-tests/classes/${name}.class`])
];

const nativeFaults = [
  ["unreachable", /unreachable/, null],
  ["protected-read", /memory protection violation/, null],
  ["protected-write", /memory protection violation/, null],
  ["unmapped-read", /unmapped memory access/, null],
  ["truncated-file", /past end of file mapping/, 7],
  ["stack-guard", /thread C stack guard access/, 11],
  ["stack-bounds", /thread C stack bounds exceeded/, 11],
  ["integer-divide", /divide by zero|division by zero/, null],
  ["indirect-call", /undefined element|out of bounds table access/, null],
  ["abort", null, 6],
  ["jni-fatal-error", null, 6]
];

export async function javaFaultContainmentProbe(run, files, assetBytes, progress = () => {}) {
  const summarize = result => ({outcome: result.outcome, exitCode: result.exitCode,
    signal: result.signal ?? null, message: result.message ?? "",
    output: new TextDecoder().decode(result.stdout) + new TextDecoder().decode(result.stderr),
    resources: {...result.resources, instructions: String(result.resources.instructions)}});
  const reports = [];
  async function check(name, job, verify) {
    const result = summarize(await run({executable: "/usr/bin/java", cwd: "/root", files,
      limits: {timeoutMs: 120000, maxOutputBytes: 1048576}, ...job}));
    verify(result);
    const recovered = summarize(await run({executable: "/usr/bin/java", cwd: "/root",
      args: ["-version"], limits: {timeoutMs: 120000, maxOutputBytes: 1048576,
        maxThreads: 9, maxMemoryPages: 1024}}));
    if (recovered.outcome !== "exited" || recovered.exitCode !== 0 ||
        recovered.resources.threadsPeak !== 9 || !/openjdk version "21\./i.test(recovered.output))
      throw Error(`${name} recovery: ${JSON.stringify(recovered)}`);
    reports.push({name, result, recovered});
    progress(name, reports.length);
  }
  for (const [mode, [name, message, signal]] of nativeFaults.entries()) {
    await check(name, {args: ["-cp", "/tmp", "JavaExternalJniFaultProbe", String(mode)]}, result => {
      if (result.outcome !== (mode >= 9 ? "signaled" : "trapped") || result.signal !== signal ||
          (message && !message.test(result.message)) || result.resources.threadsPeak < 11 ||
          !result.output.includes(`before-external-jni-fault ${mode}\n`) ||
          result.output.includes("after-external-jni-fault") ||
          result.output.includes("unexpected-fatal-shutdown-hook") ||
          (mode === 10 && !result.output.includes("WASTE injected JNI FatalError")))
        throw Error(`${name}: ${JSON.stringify(result)}`);
    });
  }
  const limits = [
    ["filesystem", ["-cp", "/tmp", "JavaHostFailureProbe", "filesystem"],
      {maxFilesystemBytes: assetBytes + 2 * 1024 * 1024}, /filesystem byte limit/, "before-host-failure filesystem"],
    ["instructions", ["-cp", "/tmp", "JavaHostFailureProbe", "instructions"],
      {maxInstructions: 2000000000}, /instruction limit/, "before-host-failure instructions"],
    ["processes", ["-cp", "/tmp", "JavaHostFailureProbe", "processes"],
      {maxProcesses: 1}, /process slot limit/, "before-host-failure processes"],
    ["memory", ["-cp", "/tmp", "JavaMemoryLimitProbe"],
      {maxMemoryPages: 512}, /resident memory page limit/, "before-memory-limit"],
    ["threads", ["-cp", "/tmp", "JavaThreadLimitProbe"],
      {maxThreads: 16}, /thread slot limit/, "before-thread-limit"],
    ["output", ["-cp", "/tmp", "JavaOutputLimitProbe"],
      {maxOutputBytes: 65536}, /output.*limit/, "before-output-limit"]
  ];
  for (const [name, args, overrides, message, marker] of limits) {
    await check(name, {args, limits: {timeoutMs: 180000, maxOutputBytes: 1048576, ...overrides}}, result => {
      if (result.outcome !== "limit" || !message.test(result.message) ||
          !result.output.includes(marker) || /after-(?:host-failure|memory-limit|thread-limit|output-limit)/.test(result.output) ||
          (name === "threads" && result.resources.threadsPeak !== 16) ||
          (name === "processes" && result.resources.processesPeak !== 1))
        throw Error(`${name}: ${JSON.stringify(result)}`);
    });
  }
  await check("java-heap-oom", {args: ["-Xms4m", "-Xmx8m", "-cp", "/tmp", "JavaHostFailureProbe", "heap-oom"]}, result => {
    if (result.outcome !== "exited" || result.exitCode !== 0 ||
        result.output !== "before-host-failure heap-oom\nrecovered-java-heap\nafter-host-failure heap-oom\n")
      throw Error(`Java heap recovery: ${JSON.stringify(result)}`);
  });
  await check("heap-file-initialization", {args: ["-XX:AllocateHeapAt=/missing-java-heap-directory", "-version"]}, result => {
    if (result.outcome !== "exited" || result.exitCode !== 1 ||
        !result.output.includes("Could not create file for Heap at location /missing-java-heap-directory"))
      throw Error(`File heap initialization: ${JSON.stringify(result)}`);
  });
  await check("deadline", {args: ["-cp", "/tmp", "JavaTimeoutProbe"],
    limits: {timeoutMs: 60000, maxOutputBytes: 1048576}}, result => {
    if (result.outcome !== "timed_out" || !/deadline exceeded/.test(result.message) ||
        !result.output.includes("before-java-timeout") || result.output.includes("after-java-timeout"))
      throw Error(`Java deadline: ${JSON.stringify(result)}`);
  });
  return {cases: reports.length, reports};
}
