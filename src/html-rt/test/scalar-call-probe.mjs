// Run against both the direct API and its real file:// Blob-worker consumer.
// The following ordinary run verifies reuse after each terminal session.
export async function scalarCallProbe(run, files, cancel) {
  const job = {executable: "/usr/bin/thread-probe", files};
  const decode = bytes => new TextDecoder().decode(bytes);
  const timed = await run({...job, args: ["park"], limits: {timeoutMs: 2000, quantumMs: 1}});
  if (timed.outcome !== "timed_out" || decode(timed.stdout) !== "SCAL")
    throw Error(`scalar call timeout: ${timed.outcome}: ${timed.message}`);
  const controller = new AbortController();
  const timer = setTimeout(() => cancel ? cancel() : controller.abort(), 2000);
  let cancelled;
  try {
    cancelled = await run({...job, args: ["park"], signal: controller.signal,
      limits: {timeoutMs: 0, quantumMs: 1}});
  } finally { clearTimeout(timer); }
  if (cancelled.outcome !== "cancelled" || decode(cancelled.stdout) !== "SCAL")
    throw Error(`scalar call cancellation: ${cancelled.outcome}: ${cancelled.message}`);
  const trapped = await run({...job, args: ["trap"]});
  if (trapped.outcome !== "trapped" || decode(trapped.stdout) !== "SCAL")
    throw Error(`scalar call trap: ${trapped.outcome}: ${trapped.message}`);
  const oversized = await run({...job, executable: "/usr/bin/scalar-oversized"});
  if (oversized.outcome !== "failed" || !/call argument limit exceeded|unsupported validation.*instruction/.test(oversized.message) || oversized.stdout.length)
    throw Error(`scalar arity rejection: ${oversized.outcome}: ${oversized.message}`);
  return {timeout: timed.outcome, cancellation: cancelled.outcome, trap: trapped.outcome,
    oversized: oversized.outcome};
}
