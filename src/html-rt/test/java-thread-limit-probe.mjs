// Shared by direct command and real offline Chromium acceptance.
export async function javaThreadLimitProbe(run, files) {
  const limited = await run({executable: "/usr/bin/java", cwd: "/root", files,
    args: ["-cp", "/tmp", "JavaThreadLimitProbe"],
    limits: {maxThreads: 16, timeoutMs: 180000, maxOutputBytes: 1048576}});
  const summarize = result => ({outcome: result.outcome, exitCode: result.exitCode,
    message: result.message, threadsPeak: result.resources.threadsPeak,
    output: new TextDecoder().decode(result.stderr) + new TextDecoder().decode(result.stdout)});
  const first = summarize(limited);
  if (first.outcome !== "limit" || !/thread.*limit/i.test(first.message) ||
      first.threadsPeak !== 16 || !first.output.includes("before-thread-limit") ||
      first.output.includes("after-thread-limit"))
    throw Error(`Java thread quota: ${JSON.stringify(first)}`);
  const recovered = summarize(await run({executable: "/usr/bin/java", cwd: "/root",
    args: ["-version"], limits: {maxThreads: 16, timeoutMs: 120000, maxOutputBytes: 1048576}}));
  if (recovered.outcome !== "exited" || recovered.exitCode !== 0 ||
      recovered.threadsPeak < 1 || recovered.threadsPeak > 16 ||
      !/openjdk version "21\./i.test(recovered.output))
    throw Error(`Java thread quota recovery: ${JSON.stringify(recovered)}`);
  return {limited: first, recovered};
}
