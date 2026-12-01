// Serializable boundary probe, also executed inside the actual file:// page.
export async function parkingProbe(run, cancel) {
  // (module (memory 1 1 shared) (func (export "_start")
  //   i32.const 0 i32.const 0 i64.const -1 memory.atomic.wait32 drop))
  const bytes = Uint8Array.from([
    0,97,115,109,1,0,0,0, 1,4,1,96,0,0, 3,2,1,0, 5,4,1,3,1,1,
    7,10,1,6,95,115,116,97,114,116,0,0,
    10,15,1,13,0,65,0,65,0,66,127,254,1,2,0,26,11
  ]);
  const job = {executable: "/work/park", files: {"/work/park": {bytes, mode: 0o755}}, stdin: "queued"};
  const timed = await run({...job, limits: {timeoutMs: 40, quantumMs: 1}});
  if (timed.outcome !== "timed_out") throw Error(`park timeout: ${timed.outcome}: ${timed.message}`);
  const controller = new AbortController();
  const timer = setTimeout(() => cancel ? cancel() : controller.abort(), 40);
  let cancelled;
  try {
    cancelled = await run({...job, signal: controller.signal, limits: {timeoutMs: 0, quantumMs: 1}});
  } finally { clearTimeout(timer); }
  if (cancelled.outcome !== "cancelled") throw Error(`park cancel: ${cancelled.outcome}: ${cancelled.message}`);
  const reused = await run({executable: "/usr/bin/awk", args: ['BEGIN {print "after park"}']});
  if (reused.exitCode !== 0 || new TextDecoder().decode(reused.stdout) !== "after park\n")
    throw Error(`session reuse after synchronization parking failed: ${JSON.stringify({
      outcome: reused.outcome, exitCode: reused.exitCode, message: reused.message,
      stdout: new TextDecoder().decode(reused.stdout), stderr: new TextDecoder().decode(reused.stderr)
    })}`);
  return {timeout: timed.outcome, cancellation: cancelled.outcome, reused: reused.exitCode};
}
