// Shared by direct/Node workers and the actual file:// Blob-worker consumer.
export async function signalWaitProbe(run, files, cancel, marker = "SIGW") {
  const job={executable:"/usr/bin/thread-probe",args:["park"],files};
  const timed=await run({...job,limits:{timeoutMs:2000,quantumMs:1}});
  if(timed.outcome!=="timed_out" || new TextDecoder().decode(timed.stdout)!==marker)
    throw Error(`sigwait timeout: ${timed.outcome}: ${timed.message}`);
  const controller=new AbortController();
  const timer=setTimeout(()=>cancel?cancel():controller.abort(),2000);
  let cancelled;
  try { cancelled=await run({...job,signal:controller.signal,limits:{timeoutMs:0,quantumMs:1}}); }
  finally {clearTimeout(timer);}
  if(cancelled.outcome!=="cancelled" || new TextDecoder().decode(cancelled.stdout)!==marker)
    throw Error(`sigwait cancellation: ${cancelled.outcome}: ${cancelled.message}`);
  return {timeout:timed.outcome,cancellation:cancelled.outcome};
}
