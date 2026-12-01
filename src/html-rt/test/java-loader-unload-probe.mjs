export async function javaLoaderUnloadProbe(run, files, automaticClassLoader = false, dependency = false) {
  const mainClass = automaticClassLoader ? "JavaClassLoaderUnloadProbe" : "JavaLoaderUnloadProbe";
  const expected = automaticClassLoader ?
    "Java class-loader unload: unadapted rejected, two loaders collected, JNI_OnUnload twice, yielding destructors twice, reload value 73\n" :
    `Java resumable ${dependency ? "dependency " : ""}native unload: destructor once, concurrent reopen, stale handle rejected, fresh value 73\n`;
  const result = await run({executable: "/usr/bin/java", cwd: "/root", files,
    args: ["-cp", "/tmp", mainClass, ...(automaticClassLoader ? ["--reject-unadapted"] :
      dependency ? ["dependency"] : [])],
    limits: {timeoutMs: 180000, maxOutputBytes: 1048576}});
  const summarize = value => ({outcome: value.outcome, exitCode: value.exitCode,
    message: value.message, threadsPeak: value.resources.threadsPeak,
    output: new TextDecoder().decode(value.stderr) + new TextDecoder().decode(value.stdout)});
  const unloaded = summarize(result);
  if (unloaded.outcome !== "exited" || unloaded.exitCode !== 0 || unloaded.threadsPeak < 3 ||
      unloaded.output !== expected)
    throw Error(`Java JNI unload: ${JSON.stringify(unloaded)}`);
  const recovered = summarize(await run({executable: "/usr/bin/java", args: ["-version"],
    cwd: "/root", limits: {timeoutMs: 120000, maxOutputBytes: 1048576}}));
  if (recovered.outcome !== "exited" || recovered.exitCode !== 0 ||
      !/openjdk version "21\./i.test(recovered.output))
    throw Error(`Java JNI unload recovery: ${JSON.stringify(recovered)}`);
  return {unloaded, recovered};
}
