// Identical terminal-boundary checks in direct, Node and offline Blob workers.
export async function errorReportProbe(run, files, cancel) {
  const check = (condition, message) => { if (!condition) throw Error(message); };
  const decode = bytes => new TextDecoder().decode(bytes);
  const executable = "/usr/bin/thread-probe";
  const fault = await run({executable, files, args: ["fault"]});
  check(fault.outcome === "trapped" && fault.exitCode === null && decode(fault.stdout) === "FALT" &&
    fault.message.includes("unmapped memory access"), "an evaluator memory fault must retain its original trap classification");
  const sameCode = await run({executable, files, args: ["exit127"]});
  check(sameCode.outcome === "exited" && sameCode.exitCode === 127 && decode(sameCode.stdout) === "EXIT",
    "an explicit exit 127 remains distinct from an evaluator trap");
  const exited = await run({executable, files, args: ["exit"]});
  check(exited.outcome === "exited" && exited.exitCode === 70 && decode(exited.stdout) === "SIGE",
    "an explicit exit from an ordinary signal callback must retain the guest exit status");
  const timed = await run({executable, files, args: ["park"], limits: {timeoutMs: 2000, quantumMs: 1}});
  check(timed.outcome === "timed_out" && decode(timed.stdout) === "ERRW", "reporter park remains subject to host timeout");
  const controller = new AbortController();
  const timer = setTimeout(() => cancel ? cancel() : controller.abort(), 2000);
  let cancelled;
  try {
    cancelled = await run({executable, files, args: ["park"], signal: controller.signal,
      limits: {timeoutMs: 0, quantumMs: 1}});
  } finally { clearTimeout(timer); }
  check(cancelled.outcome === "cancelled" && decode(cancelled.stdout) === "ERRW", "reporter park remains cancellable");
  return {fault: fault.outcome, exit: exited.exitCode, timeout: timed.outcome, cancellation: cancelled.outcome};
}
