// Shared with the actual file:// Blob-worker gate. Recursive entry must retain
// an indefinite wait, with host timeout/cancellation and subsequent reuse.
export async function onceRecursionProbe(run, files, cancel) {
  const job = {executable: "/usr/bin/thread-probe", args: ["recursive"], files};
  const timed = await run({...job, limits: {timeoutMs: 500, quantumMs: 1}});
  if (timed.outcome !== "timed_out" || new TextDecoder().decode(timed.stdout) !== "ONCE")
    throw Error(`recursive once timeout: ${timed.outcome}: ${timed.message}`);
  const controller = new AbortController();
  const timer = setTimeout(() => cancel ? cancel() : controller.abort(), 500);
  let cancelled;
  try {
    cancelled = await run({...job, signal: controller.signal, limits: {timeoutMs: 0, quantumMs: 1}});
  } finally { clearTimeout(timer); }
  if (cancelled.outcome !== "cancelled" || new TextDecoder().decode(cancelled.stdout) !== "ONCE")
    throw Error(`recursive once cancellation: ${cancelled.outcome}: ${cancelled.message}`);
  return {timeout: timed.outcome, cancellation: cancelled.outcome};
}
