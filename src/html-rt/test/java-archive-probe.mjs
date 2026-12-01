export const javaArchiveInputs = [
  ["/tmp/JavaArchiveProbe.class", "classes/JavaArchiveProbe.class"],
  ["/tmp/JavaArchiveProbe.jar", "JavaArchiveProbe.jar"],
  ["/tmp/JavaArchiveDescriptorProbe.jar", "JavaArchiveDescriptorProbe.jar"],
  ["/tmp/JavaArchiveSignedProbe.jar", "JavaArchiveSignedProbe.jar"],
  ["/tmp/JavaArchiveCp437Probe.zip", "JavaArchiveCp437Probe.zip"],
  ["/tmp/JavaArchiveZip64Probe.jar", "JavaArchiveZip64Probe.jar"],
  ["/tmp/JavaArchiveCorruptCrcProbe.jar", "JavaArchiveCorruptCrcProbe.jar"],
  ["/tmp/JavaArchiveCorruptDescriptorProbe.jar", "JavaArchiveCorruptDescriptorProbe.jar"],
  ["/tmp/JavaArchiveUnicodeExtraProbe.zip", "JavaArchiveUnicodeExtraProbe.zip"],
  ["/tmp/JavaArchiveBadUnicodeExtraProbe.zip", "JavaArchiveBadUnicodeExtraProbe.zip"],
  ["/tmp/JavaArchiveBadSignatureProbe.jar", "JavaArchiveBadSignatureProbe.jar"]
];

export async function javaArchiveProbe(run, files) {
  const archives = Object.keys(files).filter(name => !name.endsWith(".class"));
  if (archives.length !== 10) throw Error("Java archive corpus needs ten fixtures");
  const sections = [];
  for (const section of ["archives", "signed-file", "signed-stream", "tampered"]) {
    const result = await run({executable: "/usr/bin/java", cwd: "/root", files,
      args: ["-cp", "/tmp", "JavaArchiveProbe", ...archives, section],
      limits: {timeoutMs: 360000, maxOutputBytes: 1048576}});
    const output = new TextDecoder().decode(result.stderr) + new TextDecoder().decode(result.stdout);
    if (result.outcome !== "exited" || result.exitCode !== 0 ||
        output !== `Java JAR section: ${section} passed\n`)
      throw Error(`Java archive compatibility: ${JSON.stringify({section, outcome: result.outcome,
        exitCode: result.exitCode, message: result.message, output})}`);
    sections.push({section, outcome: result.outcome, exitCode: result.exitCode, output,
      threadsPeak: result.resources.threadsPeak, pagesPeak: result.resources.memoryPagesPeak,
      elapsedNs: String(result.elapsedNs)});
    console.log(`PASS Java archive section ${section}: ${Number(result.elapsedNs) / 1e9}s`);
  }
  return {outcome: "exited", exitCode: 0, sections,
    threadsPeak: Math.max(...sections.map(row => row.threadsPeak)),
    pagesPeak: Math.max(...sections.map(row => row.pagesPeak)),
    elapsedNs: String(sections.reduce((total, row) => total + BigInt(row.elapsedNs), 0n))};
}
