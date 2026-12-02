"use strict";

let worker = null;
let cancelClipboard = null;
let startedAt = null;
let startedEpoch = null;
let statusTimer = null;
let starting = false;
const terminal = document.querySelector("#terminal-canvas");
const transcript = document.querySelector("#terminal-transcript");
const status = document.querySelector("#status");
const controls = ["#pause","#resume","#signal","#send-signal","#stop"];
const model = new WasteTerminalModel(80, 24);
const renderer = new WasteTerminalRenderer(terminal, model);
const transcriptLimit = 65536;
const evidenceStatus = document.querySelector("#evidence-status");
const evidenceMarkers = [
  ["WAT explicit", "__WASTE_EVIDENCE_WAT_EXPLICIT_0__"],
  ["WAT direct", "__WASTE_EVIDENCE_WAT_DIRECT_0__"],
  ["WAT shebang", "__WASTE_EVIDENCE_WAT_SHEBANG_0__"],
  ["WAST explicit", "__WASTE_EVIDENCE_WAST_EXPLICIT_0__"],
  ["WAST direct", "__WASTE_EVIDENCE_WAST_DIRECT_0__"],
  ["WAST shebang", "__WASTE_EVIDENCE_WAST_SHEBANG_0__"],
];
let evidenceStartedAt = null;
let evidenceFinishedAt = null;
let evidenceOutput = "";
let evidenceStep = 0;
let evidenceWaitOffset = 0;
let evidenceWorkerReady = false;
const evidenceSteps = [
  {marker: "__WASTE_EVIDENCE_BEGIN__", command: "/bin/wat /tmp/waste-evidence.wat; printf '__WASTE_EVIDENCE_WAT_EXPLICIT_%s__\\n' \"$?\""},
  {marker: "__WASTE_EVIDENCE_WAT_EXPLICIT_0__", command: "/tmp/waste-evidence.wat; printf '__WASTE_EVIDENCE_WAT_DIRECT_%s__\\n' \"$?\""},
  {marker: "__WASTE_EVIDENCE_WAT_DIRECT_0__", command: "/tmp/waste-evidence-shebang.wat; printf '__WASTE_EVIDENCE_WAT_SHEBANG_%s__\\n' \"$?\""},
  {marker: "__WASTE_EVIDENCE_WAT_SHEBANG_0__", command: "/bin/wast /tmp/waste-evidence.wast"},
  {prompt: true, command: "printf '__WASTE_EVIDENCE_WAST_EXPLICIT_%s__\\n' \"$?\""},
  {marker: "__WASTE_EVIDENCE_WAST_EXPLICIT_0__", command: "/tmp/waste-evidence.wast"},
  {prompt: true, command: "printf '__WASTE_EVIDENCE_WAST_DIRECT_%s__\\n' \"$?\""},
  {marker: "__WASTE_EVIDENCE_WAST_DIRECT_0__", command: "/tmp/waste-evidence-shebang.wast"},
  {prompt: true, command: "printf '__WASTE_EVIDENCE_WAST_SHEBANG_%s__\\n' \"$?\""},
  {marker: "__WASTE_EVIDENCE_WAST_SHEBANG_0__", command: "printf '__WASTE_EVIDENCE_END__\\n'"}
];

function evidenceFiles() {
  const wat = new TextEncoder().encode('(module (memory 1) (func (export "_start")))\n');
  const watShebang = new TextEncoder().encode('#!/bin/wat\n(module (memory 1) (func (export "_start")))\n');
  const wast = new TextEncoder().encode('(module)\n');
  const wastShebang = new TextEncoder().encode('#!/bin/wast\n(module)\n');
  return [
    {path: "/tmp/waste-evidence.wat", bytes: wat, kind: 1, mode: 0o755},
    {path: "/tmp/waste-evidence-shebang.wat", bytes: watShebang, kind: 1, mode: 0o755},
    {path: "/tmp/waste-evidence.wast", bytes: wast, kind: 1, mode: 0o755},
    {path: "/tmp/waste-evidence-shebang.wast", bytes: wastShebang, kind: 1, mode: 0o755},
  ];
}

function sendTerminalResize() {
  if (worker) worker.postMessage({type: "resize", columns: model.columns, rows: model.rows});
}

function setRunning(running) {
  for (const selector of controls) document.querySelector(selector).disabled = !running;
  document.querySelector("#run-evidence").disabled = !running;
  if (!running) {
    document.querySelector("#terminal-input").disabled = true;
    document.querySelector("#send-input").disabled = true;
  }
}

function append(line) {
  appendRaw(line + "\n");
}

function evidencePassed() {
  return evidenceOutput.includes("__WASTE_EVIDENCE_END__") &&
    evidenceMarkers.every(([, marker]) => evidenceOutput.includes(marker));
}

function completeEvidence() {
  if (evidenceFinishedAt || !evidencePassed()) return;
  evidenceFinishedAt = new Date().toISOString();
  evidenceStatus.textContent = "Loader evidence complete: all expected markers observed.";
  evidenceStatus.style.color = "#9de6a8";
}

function appendRaw(text) {
  model.write(text);
  renderer.markDirty();
  transcript.textContent = (transcript.textContent + text).slice(-transcriptLimit);
  transcript.scrollTop = transcript.scrollHeight;
  if (evidenceStartedAt) {
    evidenceOutput += text;
    if (evidenceStep < evidenceSteps.length) {
      const step = evidenceSteps[evidenceStep];
      const outputAfterSend = evidenceOutput.slice(evidenceWaitOffset);
      const markerIndex = step.marker ?
        outputAfterSend.indexOf(step.marker) : -1;
      const ready = step.prompt
        ? /# /.test(outputAfterSend)
        : markerIndex >= 0 &&
          /# /.test(outputAfterSend.slice(
            markerIndex + step.marker.length));
      if (ready && evidenceWorkerReady) {
        evidenceStep++;
        evidenceWaitOffset = evidenceOutput.length;
        evidenceWorkerReady = false;
        setTimeout(() => sendInputBytes(
          new TextEncoder().encode(step.command + "\n")), 10);
      }
    }
    /* A worker message may contain output assembled across several terminal
       writes.  Test the accumulated transcript so completion cannot be lost
       when the END marker shares a message with the final prompt. */
    completeEvidence();
  }
}

function finish(message) {
  cancelClipboard?.();
  const elapsed = startedEpoch ? ((Date.now() - startedEpoch) / 1000).toFixed(3) : "0.000";
  status.textContent = `${message} \u00b7 ${elapsed}s by Date`;
  clearInterval(statusTimer);
  starting = false;
  setRunning(false);
  if (worker) { worker.postMessage({type: "stop"}); }
  worker?.terminate();
  worker = null;
}

function requestHostUpload(requester, data) {
  let replied = false;
  const reply = result => {
    if (replied) return;
    replied = true;
    if (worker === requester)
      requester.postMessage({type: "host-upload-response", ...result});
  };
  const cancel = () => reply({cancelled: true});
  if (data.verbose) console.log("[upload] open file picker, destPath=" + data.destPath);
  const input = document.createElement("input");
  input.type = "file";
  input.onchange = () => {
    const file = input.files[0];
    if (!file) { cancel(); return; }
    try {
      const reader = new FileReader();
      reader.onload = () => reply({bytes: new Uint8Array(reader.result)});
      reader.onerror = reader.onabort = cancel;
      reader.readAsArrayBuffer(file);
    } catch (error) {
      if (data.verbose) console.log("[upload] file read failed", error);
      cancel();
    }
  };
  input.addEventListener("cancel", cancel);
  input.click();
}

async function requestHostClipboard(requester, data) {
  cancelClipboard?.();
  let replied = false;
  const reply = ok => {
    if (replied) return;
    replied = true;
    cancelClipboard = null;
    if (worker === requester)
      requester.postMessage({type: "host-clipboard-response", id: data.id, ok});
  };
  cancelClipboard = () => reply(false);
  try {
    // The command's Enter key supplies recent user activation where required.
    // This is text: malformed UTF-8 becomes U+FFFD; Base64 preserves binary.
    const text = new TextDecoder("utf-8", {ignoreBOM: true}).decode(data.bytes);
    try {
      await navigator.clipboard.writeText(text);
      reply(true);
      return;
    } catch (_) { /* Try the offline compatibility path below. */ }
    if (replied || worker !== requester) { reply(false); return; }
    const previousFocus = document.activeElement;
    const field = document.createElement("textarea");
    field.className = "clipboard-buffer";
    field.readOnly = true;
    field.tabIndex = -1;
    field.setAttribute("aria-hidden", "true");
    field.value = text;
    try {
      // A display:none/hidden node cannot be selected for execCommand copy.
      document.body.appendChild(field);
      field.focus({preventScroll: true});
      field.select();
      reply(document.execCommand("copy") === true);
    } finally {
      field.value = "";
      field.remove();
      previousFocus?.focus({preventScroll: true});
    }
  } catch (_) { reply(false); }
}

async function startShell(event) {
  event?.preventDefault();
  try {
    cancelClipboard?.();
    if (worker) { worker.postMessage({type: "stop"}); }
    worker?.terminate();

    const wasmBytes = await loadBinary("waste-wast.wasm");
    const inventory = await loadBinary("vfs-manifest.json");
    const vfsManifest = JSON.parse(new TextDecoder().decode(inventory));
    const vfsFiles = evidenceFiles();

    /* Remove loading overlay — everything is inflated and ready */
    var overlay = document.getElementById("loading-overlay");
    if (overlay) overlay.remove();

    model.fullReset();
    renderer.markDirty();
    transcript.textContent = "";
    status.textContent = "Starting C engine (0.0 s)";
    setRunning(true);
    document.querySelector("#terminal-input").disabled = true;
    document.querySelector("#send-input").disabled = true;
    startedAt = performance.now();
    startedEpoch = Date.now();
    starting = true;
    clearInterval(statusTimer);
    statusTimer = setInterval(() => {
      if (starting) status.textContent = `Starting C engine (${((Date.now() - startedEpoch) / 1000).toFixed(1)} s by Date)`;
    }, 100);

    worker = await createWorker(g.is_staging ? "worker.js" : "root/app/worker.js");
    const shellWorker = worker;
    let guestSuiteId = 0;
    let vfsAckResolve = null, vfsAckReject = null;
    const waitVfsAck = () => new Promise((resolve, reject) => {
      vfsAckResolve = resolve;
      vfsAckReject = reject;
    });
    worker.onmessage = ({data}) => {
      if (data.type === "vfs-ack") {
        const resolve = vfsAckResolve;
        vfsAckResolve = vfsAckReject = null;
        if (resolve) resolve();
      }
      else if (data.type === "output") {
        appendRaw(data.text);
        /* Full-screen programs use the alternate terminal buffer and may
           cause a browser to leave focus on the document when they return.
           Reclaim keyboard input when a new Bash prompt appears, unless the
           user deliberately selected a diagnostics control. */
        if (!cancelClipboard && /# /.test(data.text) &&
            !document.activeElement?.closest?.(".diagnostics")) {
          terminal.focus({preventScroll: true});
        }
        if (starting && /# /.test(data.text)) {
          starting = false;
          clearInterval(statusTimer);
          const wallSeconds = (Date.now() - startedEpoch) / 1000;
          const monotonicSeconds = (performance.now() - startedAt) / 1000;
          status.textContent = `Bash running after ${wallSeconds.toFixed(3)} s by Date (${monotonicSeconds.toFixed(3)} s monotonic)`;
          document.querySelector("#terminal-input").disabled = false;
          document.querySelector("#send-input").disabled = false;
          terminal.focus();
        }
      }
      else if (data.type === "started") {
        evidenceWorkerReady = true;
        if (starting)
          status.textContent = `C engine loaded; running Bash (${((Date.now() - startedEpoch) / 1000).toFixed(1)} s by Date)`;
        sendTerminalResize();
      }
      else if (data.type === "io-ready") {
        evidenceWorkerReady = true;
        if (evidenceStartedAt) appendRaw("");
      }
      else if (data.type === "guest-suite-request") {
        const requester = worker;
        guestSuiteId = data.id;
        installedBrowserSuite().then(suite => suite.guestCommand(data.request)).then(bytes => {
          if (worker === requester) requester.postMessage({type: "guest-suite-response", id: data.id, bytes}, [bytes.buffer]);
        }).catch(error => {
          if (worker === requester) {
            const bytes = WasteTestSuite.guestReply(2, "waste-test: " + error.message + "\n");
            requester.postMessage({type: "guest-suite-response", id: data.id, bytes}, [bytes.buffer]);
          }
        }).finally(() => { if (guestSuiteId === data.id) guestSuiteId = 0; });
      }
      else if (data.type === "guest-suite-cancel" && guestSuiteId === data.id) {
        installedBrowserSuite().then(suite => { if (guestSuiteId === data.id) suite.cancel(); });
      }
      else if (data.type === "render-test-request") {
        const requester = worker;
        let report;
        try { report = WasteTerminalRenderTest(renderer); }
        catch (error) { report = {ok: false, error: String(error.stack || error)}; }
        const json = new TextEncoder().encode(JSON.stringify(report, null, 2) + "\n");
        const bytes = new Uint8Array(4 + json.length);
        new DataView(bytes.buffer).setUint32(0, report.ok ? 1 : 0, true);
        bytes.set(json, 4);
        if (worker === requester)
          requester.postMessage({type: "render-test-response", id: data.id, bytes}, [bytes.buffer]);
      }
      else if (data.type === "host-download") {
        if (data.verbose) console.log("[download] trigger browser save, name=" +
          data.name + " size=" + data.bytes.length);
        const blob = new Blob([data.bytes], {type: "application/octet-stream"});
        const url = URL.createObjectURL(blob);
        const link = document.createElement("a");
        link.href = url;
        link.download = data.name;
        document.body.appendChild(link);
        link.click();
        link.remove();
        setTimeout(() => URL.revokeObjectURL(url), 1000);
      }
      else if (data.type === "host-upload-request") {
        requestHostUpload(worker, data);
      }
      else if (data.type === "host-clipboard-request") {
        requestHostClipboard(worker, data);
      }
      else if (data.type === "done") {
        if (vfsAckReject) {
          const reject = vfsAckReject;
          vfsAckResolve = vfsAckReject = null;
          reject(new Error(data.error || "Worker exited during VFS staging"));
        }
        if (data.error) append(data.error);
        finish(data.ok ? "completed" : `failed${data.exitCode === undefined ? "" : ` (exit ${data.exitCode})`}`);
      }
    };
    worker.onerror = event => {
      if (vfsAckReject) {
        const reject = vfsAckReject;
        vfsAckResolve = vfsAckReject = null;
        reject(new Error(event.message || "worker error"));
      }
      append(event.message || "worker error");
      finish("failed");
    };
    const transfer = [wasmBytes, inventory, ...vfsFiles.map(file => file.bytes.buffer)];
    const vfsPaths = vfsManifest.entries.map(entry => entry.path);
    const compressedChunks = typeof g !== "undefined" ? g.compressed_chunks : null;
    if (compressedChunks && compressedChunks.length && typeof XZAUX_URL !== "undefined") {
      const xzauxBytes = await fetch(XZAUX_URL).then(response => {
        if (!response.ok) throw new Error("unable to load xz-embedded");
        return response.arrayBuffer();
      });
      if (worker !== shellWorker) return;
      transfer.push(xzauxBytes);
      const manifestEntries = vfsManifest.entries.map((entry, index) => ({
        index, path: entry.path, role: entry.role,
      }));
      shellWorker.postMessage({
        type: "start", shell: true, wasmBytes, vfsFiles, vfsPaths,
        vfsXz: {inventory, manifestEntries, chunks: compressedChunks, xzauxBytes},
      }, transfer);
    } else if (typeof readInstalledVfsEntry === "function") {
      const ackPromise = waitVfsAck();
      shellWorker.postMessage({
        type: "start", shell: true, wasmBytes, vfs: {inventory, files: []},
        vfsStream: true, vfsFiles, vfsPaths,
      }, transfer);
      await ackPromise;
      const maxBatchBytes = 16 * 1024 * 1024;
      const maxBatchCount = 64;
      let batch = [], batchBytes = 0, batchTransfer = [];
      for (const [index, entry] of vfsManifest.entries.entries()) {
        if (worker !== shellWorker) return;
        if (entry.role === "directory" || entry.role === "interpreter") continue;
        if (!entry.path.startsWith("/") || entry.path.split("/").includes(".."))
          throw new Error("Unsafe installed VFS path");
        const bytes = await readInstalledVfsEntry(entry.path.slice(1), !g.is_staging);
        batch.push({index, bytes});
        batchTransfer.push(bytes);
        batchBytes += bytes.byteLength;
        if (batchBytes >= maxBatchBytes || batch.length >= maxBatchCount) {
          if (worker !== shellWorker) return;
          const nextAck = waitVfsAck();
          shellWorker.postMessage({type: "vfs-batch", files: batch}, batchTransfer);
          batch = []; batchTransfer = []; batchBytes = 0;
          await nextAck;
        }
      }
      if (worker !== shellWorker) return;
      if (batch.length) {
        const nextAck = waitVfsAck();
        shellWorker.postMessage({type: "vfs-batch", files: batch}, batchTransfer);
        await nextAck;
      }
      if (worker === shellWorker) shellWorker.postMessage({type: "vfs-done"});
    } else {
      const vfs = await loadInstalledVfs();
      shellWorker.postMessage({type: "start", shell: true, wasmBytes, vfs, vfsFiles, vfsPaths},
        [...transfer, ...vfs.files.map(file => file.bytes)]);
    }
  } catch (error) { status.textContent = error.message || String(error); }
}

function runLoaderEvidence() {
  if (!worker) return;
  evidenceStartedAt = new Date().toISOString();
  evidenceFinishedAt = null;
  evidenceOutput = "";
  evidenceStep = 0;
  evidenceWaitOffset = 0;
  evidenceWorkerReady = true;
  evidenceStatus.textContent = "Running loader evidence in the browser VFS...";
  evidenceStatus.style.color = "";
  /* Consume the current ready token just like every subsequent evidence
     command.  Otherwise each command is released by the previous resume's
     io-ready message and the sequence runs one handshake ahead. */
  evidenceWorkerReady = false;
  sendInputBytes(new TextEncoder().encode(
    "printf '__WASTE_EVIDENCE_BEGIN__\\n'\n"));
}

function downloadEvidence() {
  completeEvidence();
  const lines = [
    "WASTE browser loader evidence",
    `generated_at=${new Date().toISOString()}`,
    `page_url=${location.href}`,
    `user_agent=${navigator.userAgent}`,
    `evidence_started_at=${evidenceStartedAt || "not-run"}`,
    `evidence_finished_at=${evidenceFinishedAt || "not-finished"}`,
    `evidence_complete=${evidenceFinishedAt && evidencePassed() ? "yes" : "no"}`,
    "expected_markers:",
    ...evidenceMarkers.map(([label, marker]) => `${label}: ${marker}`),
    "observed_markers:",
    ...evidenceMarkers.map(([label, marker]) => `${label}: ${evidenceOutput.includes(marker) ? "yes" : "no"}`),
    "--- terminal transcript ---",
    transcript.textContent,
  ];
  const blob = new Blob([lines.join("\n") + "\n"], {type: "text/plain;charset=utf-8"});
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = `waste-browser-loader-evidence-${new Date().toISOString().replace(/[:.]/g, "-")}.log`;
  document.body.appendChild(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

document.querySelector("#run-evidence").addEventListener("click", runLoaderEvidence);
document.querySelector("#download-evidence").addEventListener("click", downloadEvidence);
document.querySelector("#start-form").addEventListener("submit", startShell);

document.querySelector("#terminal-form").addEventListener("submit", event => {
  event.preventDefault();
  const input = document.querySelector("#terminal-input");
  const bytes = new TextEncoder().encode(input.value + "\n");
  if (worker) worker.postMessage({type: "input", bytes: Array.from(bytes)});
  input.value = "";
  status.textContent = "Bash running";
  terminal.focus();
});

function sendInputBytes(bytes) {
  if (worker) worker.postMessage({type: "input", bytes: Array.from(bytes)});
}

document.querySelector("#pause").onclick = () => status.textContent = "paused (C engine executes synchronously)";
document.querySelector("#resume").onclick = () => status.textContent = "running";
document.querySelector("#send-signal").onclick = () => {
  const select = document.querySelector("#signal");
  const signal = Number(select.value);
  if (worker) worker.postMessage({type: "signal", signal});
  status.textContent = `${select.selectedOptions[0].textContent} queued`;
};
document.querySelector("#stop").onclick = () => finish("stopped");

/* The engine owns canonical editing and echo. The canvas only translates
 * browser events into terminal bytes; visible output still comes exclusively
 * from the guest terminal path. */
function handleTerminalKeydown(event) {
  if (event.metaKey) return;
  const keySequence = model.keySequence(event.key);
  if (keySequence) {
    sendInputBytes(new TextEncoder().encode(keySequence));
    event.preventDefault();
    return;
  }
  if (event.key === "Enter") { sendInputBytes(new Uint8Array([10])); event.preventDefault(); return; }
  if (event.key === "Backspace") { sendInputBytes(new Uint8Array([127])); event.preventDefault(); return; }
  if (event.key === "Tab") { sendInputBytes(new Uint8Array([9])); event.preventDefault(); return; }
  if (event.ctrlKey && event.key.length === 1) {
    const code = event.key.toUpperCase().charCodeAt(0) - 64;
    if (code > 0 && code < 32) sendInputBytes(new Uint8Array([code]));
    event.preventDefault(); return;
  }
  if (event.key.length === 1) { sendInputBytes(new TextEncoder().encode(event.key)); event.preventDefault(); }
}

terminal.addEventListener("keydown", handleTerminalKeydown);
/* Keep the full-screen terminal usable if focus falls back to the document
   during an alternate-screen teardown.  Events targeted at the canvas have
   already been handled above, and diagnostics controls retain normal browser
   keyboard behavior. */
window.addEventListener("keydown", event => {
  if (event.target === terminal || event.target?.closest?.(".diagnostics, .clipboard-buffer")) return;
  handleTerminalKeydown(event);
});
terminal.addEventListener("pointerdown", () => terminal.focus());
document.querySelector(".terminal-shell").addEventListener("pointerdown", event => {
  if (!event.target.closest(".diagnostics")) terminal.focus();
});
terminal.addEventListener("paste", event => {
  sendInputBytes(new TextEncoder().encode(event.clipboardData?.getData("text") || ""));
  event.preventDefault();
});

window.addEventListener("resize", sendTerminalResize);

/* Headless/offline browser acceptance hook.  It is inert unless explicitly
   requested by the page URL and uses the same button path as manual evidence. */
if (new URLSearchParams(location.search).has("auto-evidence")) {
  const autoEvidenceTimer = setInterval(() => {
    if (worker && !starting && !evidenceStartedAt) {
      clearInterval(autoEvidenceTimer);
      runLoaderEvidence();
    }
  }, 25);
}
