#!/usr/bin/env node
"use strict";

/* Real file:// acceptance gate for the single Bash/test page, using Chromium's
 * pipe protocol (no web server, external driver, or exposed debugging socket). */
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {pathToFileURL} = require("node:url");
const {spawn} = require("node:child_process");
const {readOfflinePackage} = require("./offline-html-package.cjs");

// Select one real page for a focused DOM rerun; default checks both.
const pageFlag = process.argv.find(arg => arg.startsWith("--page="));
const selectedPage = pageFlag ? pageFlag.slice("--page=".length) : null;
assert(selectedPage === null || selectedPage === "bash", "only the bash.html page remains");
const plantumlClassProbe = process.argv.includes("--plantuml-class");
const plantumlGraphvizClassProbe = process.argv.includes("--plantuml-graphviz-class");
const plantumlActivityProbe = process.argv.includes("--plantuml-activity");
const javaRuntimeProbe = process.argv.includes("--java-runtime");
const javaJavacProbe = process.argv.includes("--java-javac");
const focusedSessionFlag = process.argv.find(arg => arg.startsWith("--guest-session-only="));
const root = path.resolve(__dirname, "../../..");
const artifacts = path.join(root, "build/html-rt/offline-browser-check");
fs.mkdirSync(artifacts, {recursive: true});
const profile = fs.mkdtempSync(path.join(artifacts, "chromium-"));
const browser = spawn(process.env.WASTE_CHROMIUM || "chromium", [
  "--headless=new", "--remote-debugging-pipe", "--no-first-run",
  "--no-default-browser-check", "--disable-background-networking",
  "--disable-component-update", "--disable-sync", "--window-size=1280,800",
  "--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader",
  "--user-data-dir=" + profile,
], {stdio: ["ignore", "ignore", "pipe", "pipe", "pipe"]});
const browserMemoryReportPath = path.join(artifacts, "plantuml-graphviz-browser-memory.json");
const browserMemoryStarted = Date.now();
const browserMemory = plantumlGraphvizClassProbe ? {
  sampleIntervalMs: 1000,
  pssSampleIntervalMs: 5000,
  samples: 0,
  peakTreeRssKiB: 0,
  peakTreePssKiB: 0,
  peakProcessCount: 0,
  lastTreeRssKiB: null,
  lastTreePssKiB: null,
} : null;
let plantumlGraphvizClassPassed = false;
function sampleBrowserMemory() {
  if (!browserMemory || !browser.pid) return;
  try {
    const entries = fs.readdirSync("/proc").filter(name => /^\d+$/.test(name));
    const processes = new Map();
    for (const name of entries) {
      try {
        const pid = Number(name);
        const stat = fs.readFileSync(`/proc/${name}/stat`, "utf8");
        const fields = stat.slice(stat.lastIndexOf(")") + 2).trim().split(/\s+/);
        const status = fs.readFileSync(`/proc/${name}/status`, "utf8");
        const rss = /^VmRSS:\s+(\d+)\s+kB/m.exec(status);
        processes.set(pid, {parent: Number(fields[1]), rssKiB: rss ? Number(rss[1]) : 0});
      } catch {}
    }
    const tree = new Set([browser.pid]);
    let changed = true;
    while (changed) {
      changed = false;
      for (const [pid, process] of processes) {
        if (!tree.has(pid) && tree.has(process.parent)) {
          tree.add(pid);
          changed = true;
        }
      }
    }
    let total = 0;
    for (const pid of tree) total += processes.get(pid)?.rssKiB || 0;
    browserMemory.samples++;
    if (browserMemory.samples % (browserMemory.pssSampleIntervalMs /
        browserMemory.sampleIntervalMs) === 1) {
      let totalPss = 0;
      let havePss = true;
      for (const pid of tree) {
        try {
          const smaps = fs.readFileSync(`/proc/${pid}/smaps_rollup`, "utf8");
          const pss = /^Pss:\s+(\d+)\s+kB/m.exec(smaps);
          if (pss) totalPss += Number(pss[1]);
          else havePss = false;
        } catch {
          havePss = false;
        }
      }
      browserMemory.lastTreePssKiB = havePss ? totalPss : null;
      if (havePss && totalPss > browserMemory.peakTreePssKiB) {
        browserMemory.peakTreePssKiB = totalPss;
      }
    }
    browserMemory.lastTreeRssKiB = total;
    if (total > browserMemory.peakTreeRssKiB) {
      browserMemory.peakTreeRssKiB = total;
      browserMemory.peakProcessCount = tree.size;
    }
  } catch {}
}
sampleBrowserMemory();
const browserMemoryTimer = browserMemory ? setInterval(sampleBrowserMemory,
  browserMemory.sampleIntervalMs) : null;
let sequence = 0;
let input = Buffer.alloc(0);
let diagnostics = "";
const pending = new Map();
const events = [];
browser.stderr.on("data", chunk => { diagnostics = (diagnostics + chunk).slice(-8000); });
function rejectPending(error) {
  if (diagnostics) error = new Error(`${error.message}; Chromium stderr: ${diagnostics}`);
  for (const request of pending.values()) { clearTimeout(request.timer); request.reject(error); }
  pending.clear();
}
browser.on("error", rejectPending);
browser.on("exit", code => rejectPending(new Error(`Chromium exited (${code}): ${diagnostics}`)));
browser.stdio[3].on("error", rejectPending);
browser.stdio[4].on("data", chunk => {
  input = Buffer.concat([input, chunk]);
  for (let boundary; (boundary = input.indexOf(0)) >= 0;) {
    const message = JSON.parse(input.subarray(0, boundary).toString("utf8"));
    input = input.subarray(boundary + 1);
    if (!message.id) { events.push(message); continue; }
    const request = pending.get(message.id);
    if (!request) continue;
    pending.delete(message.id);
    clearTimeout(request.timer);
    if (message.error) request.reject(new Error(JSON.stringify(message.error)));
    else request.resolve(message.result);
  }
});
function call(method, params = {}, sessionId) {
  return new Promise((resolve, reject) => {
    const id = ++sequence;
    const timer = setTimeout(() => {
      pending.delete(id);
      reject(new Error(`Chromium protocol timed out: ${method}; ${diagnostics}`));
    }, 20000);
    pending.set(id, {resolve, reject, timer});
    browser.stdio[3].write(JSON.stringify({id, method, params, sessionId}) + "\0");
  });
}
async function evaluate(session, expression) {
  const response = await call("Runtime.evaluate", {
    expression, returnByValue: true, awaitPromise: true,
  }, session);
  if (response.exceptionDetails) throw new Error(JSON.stringify(response.exceptionDetails));
  return response.result.value;
}
async function until(session, expression, timeoutMs = 25000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (await evaluate(session, expression)) return;
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  const status = await evaluate(session, `JSON.stringify({
    body:document.body.innerText,
    status:document.querySelector('#status')?.textContent,
    transcript:document.querySelector('#terminal-transcript')?.textContent
  })`);
  const exceptions = events.filter(event => event.sessionId === session &&
    event.method === "Runtime.exceptionThrown").map(event => event.params.exceptionDetails);
  const loadingFailures = events.filter(event => event.sessionId === session &&
    event.method === "Network.loadingFailed").map(event => event.params);
  throw new Error(`offline page timed out: ${expression}\n${status}\n${JSON.stringify({exceptions, loadingFailures})}`);
}

async function runPlantUmlClass(session) {
  const classCommand = "cat /root/test/aux/plantuml/ClassSmetanaProbe.puml " +
    "| /usr/bin/plantuml -pipe -tsvg; " +
    "printf \"__PLANTUML_CLASS_BROWSER_STATUS_%s__\\n\" \"$?\"";
  await evaluate(session, `document.querySelector('#terminal-input').value =
    ${JSON.stringify(classCommand)};
    document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
  await until(session, `document.querySelector('#terminal-transcript').textContent
    .match(/__PLANTUML_CLASS_BROWSER_STATUS_[0-9]+__/)!==null`, 1800000);
  const transcript = await evaluate(session,
    "document.querySelector('#terminal-transcript').textContent");
  assert(transcript.includes("__PLANTUML_CLASS_BROWSER_STATUS_0__"),
    "Smetana class command should return status zero");
  assert(transcript.includes("Café Book") && transcript.includes("render SVG"),
    "Smetana class SVG should retain Unicode class and member labels in browser Bash");
  console.log("PASS offline browser PlantUML command: Smetana class SVG with Unicode labels and status 0");
}

async function runPlantUmlGraphvizClass(session) {
  const classCommand = "cat /root/test/aux/plantuml/ClassGraphvizProbe.puml " +
    "| /usr/bin/plantuml -pipe -tsvg; " +
    "printf \"__PLANTUML_GRAPHVIZ_CLASS_BROWSER_STATUS_%s__\\n\" \"$?\"";
  await evaluate(session, `document.querySelector('#terminal-input').value =
    ${JSON.stringify(classCommand)};
    document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
  await until(session, `document.querySelector('#terminal-transcript').textContent
    .match(/__PLANTUML_GRAPHVIZ_CLASS_BROWSER_STATUS_[0-9]+__/)!==null`, 1800000);
  const transcript = await evaluate(session,
    "document.querySelector('#terminal-transcript').textContent");
  fs.writeFileSync(path.join(artifacts, "plantuml-graphviz-browser-transcript.txt"), transcript);
  assert(transcript.includes("__PLANTUML_GRAPHVIZ_CLASS_BROWSER_STATUS_0__"),
    "Graphviz class command should return status zero");
  assert(transcript.includes("Café Book") && transcript.includes("render SVG"),
    "Graphviz class SVG should retain Unicode class and member labels in browser Bash");
  console.log("PASS offline browser PlantUML command: Graphviz class SVG with Unicode labels and status 0");
}

async function runPlantUmlActivity(session) {
  const command = "ls -l /usr/bin/java /usr/bin/plantuml /usr/share/plantuml/plantuml.jar; " +
    "cat /root/test/aux/plantuml/PlantUmlActivityProbe.puml " +
    "| /usr/bin/plantuml -pipe -tsvg 2>&1; " +
    "printf \"__PLANTUML_ACTIVITY_BROWSER_STATUS_%s__\\n\" \"$?\"";
  await evaluate(session, `document.querySelector('#terminal-input').value =
    ${JSON.stringify(command)};
    document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
  await until(session, `document.querySelector('#terminal-transcript').textContent
    .match(/__PLANTUML_ACTIVITY_BROWSER_STATUS_[0-9]+__/)!==null`, 1800000);
  const result = await evaluate(session, `(() => {
    const transcript = document.querySelector('#terminal-transcript').textContent;
    const start = transcript.lastIndexOf('<svg');
    const close = transcript.indexOf('</svg>', start);
    if (start < 0 || close < start) return {svg:'', transcript, labels:[], viewBox:'', shapes:0,
      parseError:'missing SVG'};
    const svg = transcript.slice(start, close + '</svg>'.length);
    const svgDocument = new DOMParser().parseFromString(svg, 'image/svg+xml');
    return {svg, transcript, labels:[...svgDocument.querySelectorAll('text')].map(node => node.textContent),
      viewBox:svgDocument.documentElement.getAttribute('viewBox'),
      shapes:svgDocument.querySelectorAll('path,rect,polygon').length,
      parseError:svgDocument.querySelector('parsererror')?.textContent || ''};
  })()`);
  fs.writeFileSync(path.join(artifacts, "plantuml-activity-browser-transcript.txt"),
    result.transcript);
  assert(result.svg, "browser activity command should produce a complete SVG");
  assert.equal(result.parseError, "", result.parseError);
  assert(result.svg.includes("&amp;") && result.svg.includes("&lt;input>"),
    "browser activity SVG should escape XML-sensitive label characters");
  const metricsPath = path.join(root, "build/aux/plantuml/test/activity-render-metrics.json");
  const metrics = JSON.parse(fs.readFileSync(metricsPath, "utf8"));
  assert.deepEqual(result.labels, metrics.labels, "browser and native activity labels");
  assert.equal(result.shapes, metrics.waste.shapes, "browser/native activity control-flow shapes");
  const browserViewBox = result.viewBox.split(/\s+/).map(Number);
  const nativeViewBox = metrics.waste.viewBox;
  assert.equal(browserViewBox.length, 4);
  for (const index of [2, 3]) {
    assert(Math.abs(browserViewBox[index] - nativeViewBox[index]) /
      Math.max(browserViewBox[index], nativeViewBox[index]) <= 0.1,
    `browser/native activity geometry differs: ${result.viewBox} vs ${nativeViewBox}`);
  }
  fs.writeFileSync(path.join(artifacts, "plantuml-activity.svg"), result.svg + "\n");
  console.log("PASS offline browser PlantUML command: activity SVG, Unicode, escaping and native geometry");
}

async function waitSession(session, name = "waits", contractPath) {
  const contract = JSON.parse(fs.readFileSync(path.resolve(root,
    contractPath || `src/vfs/root/test/guest-session/${name}.json`)));
  const source = fs.readFileSync(path.join(root, contract.fixture), "utf8");
  const files = (contract.files || []).map(file => ({path:file.path, mode:file.mode,
    bytes:Array.from(fs.readFileSync(file.source))}));
  let clock = null;
  if (contract.clockRealtimeNs !== undefined || contract.clockMonotonicNs !== undefined) {
    const realtime = BigInt(contract.clockRealtimeNs ?? 0);
    const monotonic = BigInt(contract.clockMonotonicNs ?? 0);
    clock = {type:"set-clock", realtimeLow:Number(realtime & 0xffffffffn),
      realtimeHigh:Number(realtime >> 32n), monotonicLow:Number(monotonic & 0xffffffffn),
      monotonicHigh:Number(monotonic >> 32n)};
  }
  const wait = expression => until(session, expression, contract.hostTimeoutMs);
  await evaluate(session, `(async () => {
    window.waitProbe = {ready:0, output:'', errors:[], done:null};
    window.waitProbeWorker = await createWorker('worker.js');
    waitProbeWorker.onmessage = ({data}) => {
      if (data.type === 'output' && !data.text.startsWith('WASTE_')) waitProbe.output += data.text;
      if (data.type === 'control-error') waitProbe.errors.push(data);
      if (data.type === 'started' || data.type === 'io-ready') {
        waitProbe.ready++; waitProbe.pid = data.pid; waitProbe.kind = data.waitKind;
      }
      if (data.type === 'done') waitProbe.done = data;
    };
    waitProbeWorker.onerror = event => { waitProbe.error = event.message; };
    if (${Boolean(clock)}) waitProbeWorker.postMessage(${JSON.stringify(clock)});
    waitProbeWorker.postMessage({type:'start', wasmBytes:await loadBinary('waste-wast.wasm'),
      source:${JSON.stringify(source)}, vfs:await loadInstalledVfs(),
      vfsFiles:${JSON.stringify(files)}.map(file => ({...file,
        bytes:new Uint8Array(file.bytes).buffer, mtimeSec:0, mtimeNsec:0}))});
  })()`);
  try {
    let previous = 0, consumed = 0, rejected = 0;
    for (const event of contract.events) {
      await wait(`waitProbe.ready > ${previous} &&
        waitProbe.output.indexOf(${JSON.stringify(event.after || "")}, ${consumed}) >= 0`);
      const before = await evaluate(session, "waitProbe");
      if (event.pid !== undefined) assert.equal(before.pid, event.pid);
      if (event.waitKind !== undefined) assert.equal(before.kind, event.waitKind);
      assert.equal(before.error, undefined);
      previous = before.ready; consumed = before.output.length;
      for (const value of event.rejectMonotonicNs || []) {
        const n = BigInt(value);
        await evaluate(session, `waitProbeWorker.postMessage({type:'advance-clock',
          low:${Number(n & 0xffffffffn)}, high:${Number(n >> 32n)}})`);
        await wait(`waitProbe.errors.length === ${++rejected}`);
      }
      let message;
      if (event.monotonicNs !== undefined) {
        const n = BigInt(event.monotonicNs);
        message = {type:"advance-clock", low:Number(n & 0xffffffffn), high:Number(n >> 32n)};
      } else if (event.signal !== undefined) message = {type:"signal", signal:event.signal};
      else message = {type:"input", bytes:event.text === undefined ? event.bytes :
        Array.from(Buffer.from(event.text))};
      await evaluate(session, `waitProbeWorker.postMessage(${JSON.stringify(message)})`);
      if (event.stillWaiting) {
        await wait(`waitProbe.ready > ${previous}`);
        assert.equal(await evaluate(session, "waitProbe.output"), before.output,
          "guest advanced before its wait was satisfied");
      }
    }
    await wait("waitProbe.done !== null");
    const result = await evaluate(session, "waitProbe");
    const filename = name === "waits" ? "wait-session" : `${name}-session`;
    fs.writeFileSync(path.join(artifacts, `${filename}-results.json`), JSON.stringify(result, null, 2) + "\n");
    if (contract.output !== undefined) assert.equal(result.output, contract.output);
    for (const marker of contract.contains || []) assert(result.output.includes(marker), result.output);
    assert.equal(result.errors.length, rejected);
    assert(result.errors.every(error => error.operation === "advance-clock"));
    assert(result.done.ok, JSON.stringify(result.done.results.filter(check => !check.pass)));
    assert.equal(result.done.exited, contract.exited ?? true);
    assert.equal(result.done.passed, contract.assertions);
    assert.equal(result.done.total, contract.assertions);
    assert.equal(result.done.exitStatus, contract.exitStatus);
    console.log(name === "waits" ?
      "PASS offline wait session: 24 checks, input/signal wakeups, exact frozen deadline and clock rejection" :
      `PASS offline ${name} session: ${contract.assertions} checks, shared transcript and post-yield events`);
  } finally {
    await evaluate(session, "waitProbeWorker.terminate()");
  }
}

(async () => {
  await call("Browser.getVersion");
  for (const [target, filename] of [["bash", "bash.html"]]) {
    if (selectedPage && selectedPage !== target) continue;
    const pagePath = path.resolve(process.argv.slice(2).find(arg => arg.endsWith(".html")) ||
      path.join(root, "build/html-rt", filename));
    const installedTests = JSON.parse(readOfflinePackage(pagePath).read("root/test/manifest.json")).tests;
    const coreGroup = installedTests.find(test => test.id.endsWith("/address.wast"))?.group;
    assert(coreGroup, "installed core test group");
    const url = pathToFileURL(pagePath).href;
    const {targetId} = await call("Target.createTarget", {url: "about:blank"});
    const {sessionId} = await call("Target.attachToTarget", {targetId, flatten: true});
    await call("Page.enable", {}, sessionId);
    await call("Runtime.enable", {}, sessionId);
    await call("Network.enable", {}, sessionId);
    await call("Page.navigate", {url}, sessionId);
    await until(sessionId, `location.href === ${JSON.stringify(url)} &&
      document.readyState === 'complete' && typeof g !== 'undefined' &&
      !document.querySelector('#loading-overlay')`);
    assert.equal(await evaluate(sessionId, "g.is_staging"), false);
    if (target === "bash" && focusedSessionFlag) {
      await until(sessionId, "!document.querySelector('#terminal-input').disabled");
      const contract = path.resolve(focusedSessionFlag.slice("--guest-session-only=".length));
      await waitSession(sessionId, path.basename(contract, ".json"), contract);
    } else if (target === "bash") {
      await until(sessionId, "!document.querySelector('#terminal-input').disabled");
      assert.equal(await evaluate(sessionId, "renderer.useWebGL && !renderer.gl.isContextLost()"), true);
      await evaluate(sessionId, `document.querySelector('#terminal-input').value =
        "echo __OFFLINE_LAYOUT_OK__";
        document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
      await until(sessionId, `document.querySelector('#terminal-transcript').textContent
        .includes(String.fromCharCode(13) + '__OFFLINE_LAYOUT_OK__')`);
      if (javaRuntimeProbe) {
        await evaluate(sessionId, `document.querySelector('#terminal-input').value =
          '/usr/bin/java -version 2>&1; printf "__JAVA_BROWSER_STATUS_%s__\\n" "$?"';
          document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
        await until(sessionId, `document.querySelector('#terminal-transcript').textContent
          .includes('__JAVA_BROWSER_STATUS_0__')`, 120000);
        const transcript = await evaluate(sessionId,
          "document.querySelector('#terminal-transcript').textContent");
        assert.match(transcript, /openjdk version "21\./i,
          "browser Bash should run the installed OpenJDK 21 command");
        assert.match(transcript, /OpenJDK Zero VM .*interpreted mode/i,
          "browser Java should report the interpreter-only Zero VM");
        assert(transcript.includes("__JAVA_BROWSER_STATUS_0__"),
          "browser Java should return status zero");
        const plantumlCommand = "printf '@startuml\\nAlice -> Bob : browser command\\n@enduml\\n' " +
          "| /usr/bin/plantuml -pipe -tsvg; printf \"__PLANTUML_BROWSER_STATUS_%s__\\n\" \"$?\"";
        await evaluate(sessionId, `document.querySelector('#terminal-input').value =
          ${JSON.stringify(plantumlCommand)};
          document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
        await until(sessionId, `document.querySelector('#terminal-transcript').textContent
          .includes('__PLANTUML_BROWSER_STATUS_0__')`, 1200000);
        const plantumlTranscript = await evaluate(sessionId,
          "document.querySelector('#terminal-transcript').textContent");
        assert(plantumlTranscript.includes("<svg") &&
          plantumlTranscript.includes("Alice") && plantumlTranscript.includes("Bob") &&
          plantumlTranscript.includes("browser command"),
          "installed PlantUML command should render the expected sequence SVG in browser Bash");
        console.log("PASS offline browser Java: OpenJDK 21 Zero version and status 0");
        console.log("PASS offline browser PlantUML command: sequence SVG and status 0");
        if (plantumlClassProbe) await runPlantUmlClass(sessionId);
        const pageEvents = events.filter(event => event.sessionId === sessionId);
        const requests = pageEvents.filter(event => event.method === "Network.requestWillBeSent")
          .map(event => event.params.request.url);
        assert(requests.includes(url), "Java check must run in the actual file:// page");
        assert(requests.every(request => request === url || /^(data:|blob:)/.test(request)),
          "offline Java page requested an external runtime resource");
        const screenshot = await call("Page.captureScreenshot", {format: "png"}, sessionId);
        fs.writeFileSync(path.join(artifacts, "bash-java.png"),
          Buffer.from(screenshot.data, "base64"));
        await call("Target.closeTarget", {targetId});
        console.log("PASS offline browser Java: file:// page, no external requests, screenshot saved");
        continue;
      }
      if (javaJavacProbe) {
        const javacCommand = "/usr/bin/javac -J-Xmx64m -version && " +
          "/usr/bin/javac -J-Xmx64m -d /tmp /root/test/aux/java/HelloSimple.java && " +
          "/usr/bin/java -cp /tmp HelloSimple; printf \"__JAVAC_BROWSER_STATUS_%s__\\n\" \"$?\"";
        await evaluate(sessionId, `document.querySelector('#terminal-input').value =
          ${JSON.stringify(javacCommand)};
          document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
        await until(sessionId, `document.querySelector('#terminal-transcript').textContent
          .includes('__JAVAC_BROWSER_STATUS_0__')`, 1800000);
        const javacTranscript = await evaluate(sessionId,
          "document.querySelector('#terminal-transcript').textContent");
        assert.match(javacTranscript, /javac 21\./,
          "browser javac should report Java 21");
        assert(javacTranscript.includes("hello from Java"),
          "browser javac-compiled class should execute and print hello from Java");
        const pageEvents = events.filter(event => event.sessionId === sessionId);
        const requests = pageEvents.filter(event => event.method === "Network.requestWillBeSent")
          .map(event => event.params.request.url);
        assert(requests.includes(url), "javac check must run in the actual file:// page");
        assert(requests.every(request => request === url || /^(data:|blob:)/.test(request)),
          "offline javac page requested an external runtime resource");
        await call("Target.closeTarget", {targetId});
        console.log("PASS offline browser javac: version, compile, execution and no external requests");
        continue;
      }
      if (plantumlClassProbe) {
        await runPlantUmlClass(sessionId);
        const pageEvents = events.filter(event => event.sessionId === sessionId);
        const requests = pageEvents.filter(event => event.method === "Network.requestWillBeSent")
          .map(event => event.params.request.url);
        assert(requests.includes(url), "class rendering must run in the actual file:// page");
        assert(requests.every(request => request === url || /^(data:|blob:)/.test(request)),
          "offline class-render page requested an external runtime resource");
        const screenshot = await call("Page.captureScreenshot", {format: "png"}, sessionId);
        fs.writeFileSync(path.join(artifacts, "bash-plantuml-class.png"),
          Buffer.from(screenshot.data, "base64"));
        await call("Target.closeTarget", {targetId});
        console.log("PASS offline browser PlantUML class: file:// page, screenshot saved");
        continue;
      }
      if (plantumlGraphvizClassProbe) {
        await runPlantUmlGraphvizClass(sessionId);
        const pageEvents = events.filter(event => event.sessionId === sessionId);
        const requests = pageEvents.filter(event => event.method === "Network.requestWillBeSent")
          .map(event => event.params.request.url);
        assert(requests.includes(url), "Graphviz class rendering must run in the actual file:// page");
        assert(requests.every(request => request === url || /^(data:|blob:)/.test(request)),
          "offline Graphviz class-render page requested an external runtime resource");
        const screenshot = await call("Page.captureScreenshot", {format: "png"}, sessionId);
        fs.writeFileSync(path.join(artifacts, "bash-plantuml-graphviz-class.png"),
          Buffer.from(screenshot.data, "base64"));
        plantumlGraphvizClassPassed = true;
        await call("Target.closeTarget", {targetId});
        console.log("PASS offline browser PlantUML Graphviz class: file:// page, screenshot saved");
        continue;
      }
      if (plantumlActivityProbe) {
        await runPlantUmlActivity(sessionId);
        const pageEvents = events.filter(event => event.sessionId === sessionId);
        const requests = pageEvents.filter(event => event.method === "Network.requestWillBeSent")
          .map(event => event.params.request.url);
        assert(requests.includes(url), "activity rendering must run in the actual file:// page");
        assert(requests.every(request => request === url || /^(data:|blob:)/.test(request)),
          "offline activity-render page requested an external runtime resource");
        await call("Target.closeTarget", {targetId});
        console.log("PASS offline browser PlantUML activity: file:// page, no external requests");
        continue;
      }
      await evaluate(sessionId, `document.querySelector('#terminal-input').value =
        'waste-test --group=${coreGroup} --results=/tmp/early-cancel.json >/tmp/early-cancel.txt; printf "__EARLY_CANCEL__%s\\n" "$?"';
        document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
      await until(sessionId, `browserTestSuite !== null && browserTestSuite.guestPending !== null`);
      await evaluate(sessionId, `worker.postMessage({type:'input', bytes:[3]})`);
      await until(sessionId, `document.querySelector('#terminal-transcript').textContent.includes('__EARLY_CANCEL__130')`);
      await evaluate(sessionId, `document.querySelector('.diagnostics').open = true;
        document.querySelector('#installed-tests').open = true;
        document.querySelector('#suite-list').click();`);
      await until(sessionId, `document.querySelector('#suite-status').textContent === '${installedTests.length} installed tests'`);
      assert.deepEqual(await evaluate(sessionId, "browserTestSuite.catalogue.map(test => test.identity)"), installedTests.map(test => test.id));
      const expectedSkips = installedTests.filter(test => test.unsupported ||
        (test.executionSpec.mode !== "wast-stream" && !(test.executionSpec.mode === "browser-native" &&
          test.executionSpec.modules?.length > 0 && Array.isArray(test.executionSpec.steps))));
      assert.deepEqual(await evaluate(sessionId, "browserTestSuite.catalogue.filter(test => test.skipReason).map(test => test.identity)"), expectedSkips.map(test => test.id));
      await evaluate(sessionId, `document.querySelector('#suite-files').value = 'address.wast setjmp-buffer-copy.wast';
        document.querySelector('#suite-run').click();`);
      await until(sessionId, `browserTestResults !== null && !document.querySelector('#suite-run').disabled`);
      assert.equal(await evaluate(sessionId, "browserTestResults.summary.pass"), 2);
      assert.equal(await evaluate(sessionId, "browserTestResults.exitCode"), 0);
      assert(await evaluate(sessionId, "browserTestResults.tests.every(record => record.browserReport.results.length > 0)"));
      // Migrated executor checks run through the installed production workers.
      await evaluate(sessionId, `document.querySelector('#suite-files').value = '';
        document.querySelector('#suite-group').value = 'engine-regressions';
        document.querySelector('#suite-run').click();`);
      await until(sessionId, `browserTestResults !== null && !document.querySelector('#suite-run').disabled`, 120000);
      const regressions = await evaluate(sessionId, "browserTestResults");
      fs.writeFileSync(path.join(artifacts, "engine-regressions-results.json"), JSON.stringify(regressions, null, 2) + "\n");
      assert.equal(regressions.exitCode, 0);
      const expectedRegressions = installedTests.filter(test => test.group === "engine-regressions");
      assert.equal(regressions.summary.pass, expectedRegressions.length);
      assert.deepEqual(regressions.tests.map(test => test.identity), expectedRegressions.map(test => test.id));
      assert(regressions.tests.every(test => test.status === "PASS" && test.total > 0 && test.passed === test.total));
      const nativeFlag = process.argv.find(arg => arg.startsWith("--native-regressions="));
      if (nativeFlag) {
        const native = JSON.parse(fs.readFileSync(nativeFlag.slice("--native-regressions=".length)));
        assert.equal(native.exitCode, 0);
        assert.deepEqual(regressions.tests.map(test => [test.identity, test.passed, test.total]),
          native.tests.map(test => [test.identity, test.passed, test.total]));
      }
      console.log(`PASS production browser executor regressions: ${regressions.tests.length} installed WAST files, ${regressions.tests.reduce((n, test) => n + test.total, 0)} assertions`);
      await waitSession(sessionId);
      await waitSession(sessionId, "parking");
      await waitSession(sessionId, "terminal-readiness");
      await waitSession(sessionId, "terminal-timing");
      await waitSession(sessionId, "process-groups");
      await waitSession(sessionId, "terminal-descriptors");
      await waitSession(sessionId, "diy-control");
      await waitSession(sessionId, "word-waits", "src/vfs/root/test/system/word-waits/browser.json");
      const profileFlag = process.argv.find(arg => arg.startsWith("--java-memory-profiles="));
      if (profileFlag) {
        const directory = profileFlag.slice("--java-memory-profiles=".length);
        for (const profile of ["legacy", "shared"])
          await waitSession(sessionId, `profile-${profile}`,
            path.resolve(directory, `profile-${profile}-browser.json`));
      }
      for (const argument of process.argv.filter(arg => arg.startsWith("--guest-session="))) {
        const contractPath = path.resolve(argument.slice("--guest-session=".length));
        const name = path.basename(contractPath, ".json").replace(/[^a-zA-Z0-9_-]/g, "-");
        await waitSession(sessionId, name, contractPath);
      }
      const tlsFlag = process.argv.find(arg => arg.startsWith("--java-tls-templates="));
      if (tlsFlag) {
        const directory = tlsFlag.slice("--java-tls-templates=".length);
        await waitSession(sessionId, "tls-template",
          path.resolve(directory, "tls-template-browser.json"));
      }
      const threadFlag = process.argv.find(arg => arg.startsWith("--java-pthreads="));
      if (threadFlag) {
        const directory = threadFlag.slice("--java-pthreads=".length);
        await waitSession(sessionId, "pthreads", path.resolve(directory, "pthread-browser.json"));
      }
      const mutexFlag = process.argv.find(arg => arg.startsWith("--java-mutexes="));
      if (mutexFlag) {
        const directory = mutexFlag.slice("--java-mutexes=".length);
        await waitSession(sessionId, "pthread-mutexes", path.resolve(directory, "pthread-mutex-browser.json"));
      }
      const allocatorFlag = process.argv.find(arg => arg.startsWith("--java-allocator="));
      const conditionFlag = process.argv.find(arg => arg.startsWith("--java-conditions="));
      const semaphoreFlag = process.argv.find(arg => arg.startsWith("--java-semaphores="));
      const callbackPinFlag = process.argv.find(arg => arg.startsWith("--java-callback-pins="));
      const finalizationFlag = process.argv.find(arg => arg.startsWith("--java-thread-finalization="));
      const cleanupFlag = process.argv.find(arg => arg.startsWith("--java-cleanup="));
      if (cleanupFlag) {
        const directory = cleanupFlag.slice("--java-cleanup=".length);
        await waitSession(sessionId, "pthread-cleanup", path.resolve(directory, "pthread-cleanup-browser.json"));
      }
      const signalsFlag = process.argv.find(arg => arg.startsWith("--java-signals="));
      if (signalsFlag) {
        const directory = signalsFlag.slice("--java-signals=".length);
        await waitSession(sessionId, "thread-signals", path.resolve(directory, "pthread-signals-browser.json"));
      }
      const zeroFlag = process.argv.find(arg => arg.startsWith("--java-zero-bootstrap="));
      if (zeroFlag) {
        const directory = zeroFlag.slice("--java-zero-bootstrap=".length);
        await waitSession(sessionId, "zero-bootstrap", path.resolve(directory, "zero-bootstrap-browser.json"));
      }
      const zeroSignalsFlag = process.argv.find(arg => arg.startsWith("--java-zero-signals="));
      if (zeroSignalsFlag) {
        const directory = zeroSignalsFlag.slice("--java-zero-signals=".length);
        await waitSession(sessionId, "zero-signals", path.resolve(directory, "zero-signals-browser.json"));
      }
      const zeroCalendarFlag = process.argv.find(arg => arg.startsWith("--java-zero-calendar="));
      if (zeroCalendarFlag) {
        const directory = zeroCalendarFlag.slice("--java-zero-calendar=".length);
        await waitSession(sessionId, "zero-calendar", path.resolve(directory, "zero-calendar-browser.json"));
      }
      const zeroSystemFlag = process.argv.find(arg => arg.startsWith("--java-zero-system="));
      if (zeroSystemFlag) {
        const directory = zeroSystemFlag.slice("--java-zero-system=".length);
        await waitSession(sessionId, "zero-system", path.resolve(directory, "zero-system-browser.json"));
      }
      const zeroFileFlag = process.argv.find(arg => arg.startsWith("--java-zero-file="));
      if (zeroFileFlag) {
        const directory = zeroFileFlag.slice("--java-zero-file=".length);
        await waitSession(sessionId, "zero-file", path.resolve(directory, "zero-file-browser.json"));
      }
      const zeroYieldFlag = process.argv.find(arg => arg.startsWith("--java-zero-yield="));
      const zeroLookupFlag = process.argv.find(arg => arg.startsWith("--java-zero-lookup="));
      const zeroTasksFlag = process.argv.find(arg => arg.startsWith("--java-zero-tasks="));
      const zeroMemoryFlag = process.argv.find(arg => arg.startsWith("--java-zero-memory="));
      const cxxAbiFlag = process.argv.find(arg => arg.startsWith("--java-cxx-abi="));
      if (cxxAbiFlag) {
        await waitSession(sessionId, "zero-cxx-abi", path.resolve(cxxAbiFlag.slice("--java-cxx-abi=".length)));
      }
      const cxxGuardFlag = process.argv.find(arg => arg.startsWith("--java-cxx-guard="));
      if (cxxGuardFlag) {
        await waitSession(sessionId, "zero-cxx-guard", path.resolve(cxxGuardFlag.slice("--java-cxx-guard=".length)));
      }
      const zeroEnvironFlag = process.argv.find(arg => arg.startsWith("--java-zero-environ="));
      if (zeroEnvironFlag) {
        await waitSession(sessionId, "zero-environ", path.resolve(zeroEnvironFlag.slice("--java-zero-environ=".length)));
      }
      const zeroTempFlag = process.argv.find(arg => arg.startsWith("--java-zero-temp="));
      if (zeroTempFlag) {
        await waitSession(sessionId, "zero-temp", path.resolve(zeroTempFlag.slice("--java-zero-temp=".length)));
      }
      const zeroCpuFlag = process.argv.find(arg => arg.startsWith("--java-zero-cpu="));
      if (zeroCpuFlag) {
        await waitSession(sessionId, "zero-cpu", path.resolve(zeroCpuFlag.slice("--java-zero-cpu=".length)));
      }
      const zeroBudgetFlag = process.argv.find(arg => arg.startsWith("--java-zero-budget="));
      if (zeroBudgetFlag) {
        await waitSession(sessionId, "zero-budget", path.resolve(zeroBudgetFlag.slice("--java-zero-budget=".length)));
      }
      const budgetLegacyFlag = process.argv.find(arg => arg.startsWith("--java-budget-legacy="));
      if (budgetLegacyFlag) {
        await waitSession(sessionId, "budget-legacy", path.resolve(budgetLegacyFlag.slice("--java-budget-legacy=".length)));
      }
      const zeroOsInitFlag = process.argv.find(arg => arg.startsWith("--java-zero-os-init="));
      if (zeroOsInitFlag) {
        await waitSession(sessionId, "zero-os-init", path.resolve(zeroOsInitFlag.slice("--java-zero-os-init=".length)));
      }
      const zeroOsInit2Flag = process.argv.find(arg => arg.startsWith("--java-zero-os-init2="));
      if (zeroOsInit2Flag) {
        await waitSession(sessionId, "zero-os-init2", path.resolve(zeroOsInit2Flag.slice("--java-zero-os-init2=".length)));
      }
      const zeroJvmPathFlag = process.argv.find(arg => arg.startsWith("--java-zero-jvm-path="));
      if (zeroJvmPathFlag) {
        await waitSession(sessionId, "zero-jvm-path", path.resolve(zeroJvmPathFlag.slice("--java-zero-jvm-path=".length)));
      }
      const zeroJavaHomeFlag = process.argv.find(arg => arg.startsWith("--java-zero-java-home="));
      if (zeroJavaHomeFlag) {
        await waitSession(sessionId, "zero-java-home", path.resolve(zeroJavaHomeFlag.slice("--java-zero-java-home=".length)));
      }
      const zeroMemoryInfoFlag = process.argv.find(arg => arg.startsWith("--java-zero-memory-info="));
      if (zeroMemoryInfoFlag) {
        await waitSession(sessionId, "zero-memory-info", path.resolve(zeroMemoryInfoFlag.slice("--java-zero-memory-info=".length)));
      }
      const osLibraryFlag = process.argv.find(arg => arg.startsWith("--java-os-library="));
      if (osLibraryFlag) {
        await waitSession(sessionId, "zero-os-library", path.resolve(osLibraryFlag.slice("--java-os-library=".length)));
      }
      const osFilesFlag = process.argv.find(arg => arg.startsWith("--java-os-files="));
      if (osFilesFlag) {
        await waitSession(sessionId, "zero-os-files", path.resolve(osFilesFlag.slice("--java-os-files=".length)));
      }
      const frameFlag = process.argv.find(arg => arg.startsWith("--java-frame="));
      if (frameFlag) {
        await waitSession(sessionId, "zero-frame", path.resolve(frameFlag.slice("--java-frame=".length)));
      }
      const fmodfFlag = process.argv.find(arg => arg.startsWith("--java-fmodf="));
      if (fmodfFlag) {
        await waitSession(sessionId, "fmodf", path.resolve(fmodfFlag.slice("--java-fmodf=".length)));
      }
      const zeroPrimitivesFlag = process.argv.find(arg => arg.startsWith("--java-zero-primitives="));
      if (zeroPrimitivesFlag) {
        const directory = zeroPrimitivesFlag.slice("--java-zero-primitives=".length);
        await waitSession(sessionId, "zero-primitives", path.resolve(directory, "zero-primitives-browser.json"));
      }
      const zeroThreadsFlag = process.argv.find(arg => arg.startsWith("--java-zero-threads="));
      const zeroErrorsFlag = process.argv.find(arg => arg.startsWith("--java-zero-errors="));
      if (zeroThreadsFlag) {
        const directory = zeroThreadsFlag.slice("--java-zero-threads=".length);
        await waitSession(sessionId, "zero-threads", path.resolve(directory, "zero-threads-browser.json"));
      }
      if (zeroErrorsFlag) {
        const directory = zeroErrorsFlag.slice("--java-zero-errors=".length);
        await waitSession(sessionId, "zero-errors", path.resolve(directory, "zero-errors-browser.json"));
      }
      const zeroSpawnFlag = process.argv.find(arg => arg.startsWith("--java-zero-spawn="));
      if (zeroSpawnFlag) {
        const directory = zeroSpawnFlag.slice("--java-zero-spawn=".length);
        await waitSession(sessionId, "zero-spawn", path.resolve(directory, "zero-spawn-browser.json"));
      }
      if (zeroMemoryFlag) {
        const directory = zeroMemoryFlag.slice("--java-zero-memory=".length);
        await waitSession(sessionId, "zero-memory", path.resolve(directory, "zero-memory-browser.json"));
      }
      if (zeroTasksFlag) {
        const directory = zeroTasksFlag.slice("--java-zero-tasks=".length);
        await waitSession(sessionId, "zero-tasks", path.resolve(directory, "zero-tasks-browser.json"));
      }
      if (zeroLookupFlag) {
        const directory = zeroLookupFlag.slice("--java-zero-lookup=".length);
        await waitSession(sessionId, "zero-lookup", path.resolve(directory, "zero-lookup-browser.json"));
      }
      if (zeroYieldFlag) {
        const directory = zeroYieldFlag.slice("--java-zero-yield=".length);
        await waitSession(sessionId, "zero-yield", path.resolve(directory, "zero-yield-browser.json"));
      }
      const scalarFlag = process.argv.find(arg => arg.startsWith("--java-scalar-calls="));
      if (scalarFlag) {
        const directory = scalarFlag.slice("--java-scalar-calls=".length);
        await waitSession(sessionId, "scalar-calls", path.resolve(directory, "scalar-call-browser.json"));
      }
      const onceFlag = process.argv.find(arg => arg.startsWith("--java-once="));
      if (onceFlag) {
        const directory = onceFlag.slice("--java-once=".length);
        await waitSession(sessionId, "pthread-once", path.resolve(directory, "pthread-once-browser.json"));
      }
      const threadedCxxFlag = process.argv.find(arg => arg.startsWith("--clang-cxx-threaded="));
      if (threadedCxxFlag) {
        const directory = threadedCxxFlag.slice("--clang-cxx-threaded=".length);
        await waitSession(sessionId, "threaded-cxx",
          path.resolve(directory, "cxx-threaded-browser.json"));
      }
      const rwlockFlag = process.argv.find(arg => arg.startsWith("--java-rwlocks="));
      if (rwlockFlag) {
        const directory = rwlockFlag.slice("--java-rwlocks=".length);
        await waitSession(sessionId, "pthread-rwlock", path.resolve(directory, "pthread-rwlock-browser.json"));
      }
      const rwlockScheduleFlag = process.argv.find(arg => arg.startsWith("--java-rwlock-schedules="));
      if (rwlockScheduleFlag) {
        const directory = rwlockScheduleFlag.slice("--java-rwlock-schedules=".length);
        await waitSession(sessionId, "rwlock-schedules", path.resolve(directory, "rwlock-schedule-browser.json"));
      }
      const tlsDtorsFlag = process.argv.find(arg => arg.startsWith("--java-tls-dtors="));
      if (tlsDtorsFlag) {
        const directory = tlsDtorsFlag.slice("--java-tls-dtors=".length);
        await waitSession(sessionId, "tls-destructors", path.resolve(directory, "tls-dtor-browser.json"));
      }
      const constructorKeysFlag = process.argv.find(arg => arg.startsWith("--java-constructor-keys="));
      if (constructorKeysFlag) {
        const directory = constructorKeysFlag.slice("--java-constructor-keys=".length);
        await waitSession(sessionId, "constructor-keys", path.resolve(directory, "constructor-key-browser.json"));
      }
      const keysFlag = process.argv.find(arg => arg.startsWith("--java-keys="));
      if (keysFlag) {
        const directory = keysFlag.slice("--java-keys=".length);
        await waitSession(sessionId, "pthread-keys", path.resolve(directory, "pthread-key-browser.json"));
      }
      if (finalizationFlag) {
        const directory = finalizationFlag.slice("--java-thread-finalization=".length);
        await waitSession(sessionId, "thread-finalization", path.resolve(directory, "thread-finalize-browser.json"));
      }
      if (callbackPinFlag) {
        const directory = callbackPinFlag.slice("--java-callback-pins=".length);
        await waitSession(sessionId, "callback-pins", path.resolve(directory, "callback-pin-browser.json"));
      }
      if (semaphoreFlag) {
        const directory = semaphoreFlag.slice("--java-semaphores=".length);
        await waitSession(sessionId, "pthread-semaphores", path.resolve(directory, "pthread-semaphore-browser.json"));
      }
      const semaphoreScheduleFlag = process.argv.find(arg => arg.startsWith("--java-semaphore-schedules="));
      if (semaphoreScheduleFlag) {
        const directory = semaphoreScheduleFlag.slice("--java-semaphore-schedules=".length);
        await waitSession(sessionId, "semaphore-schedules", path.resolve(directory, "semaphore-schedule-browser.json"));
      }
      if (conditionFlag) {
        const directory = conditionFlag.slice("--java-conditions=".length);
        await waitSession(sessionId, "pthread-conditions", path.resolve(directory, "pthread-condition-browser.json"));
      }
      const conditionScheduleFlag = process.argv.find(arg => arg.startsWith("--java-condition-schedules="));
      if (conditionScheduleFlag) {
        const directory = conditionScheduleFlag.slice("--java-condition-schedules=".length);
        await waitSession(sessionId, "condition-schedules", path.resolve(directory, "condition-schedule-browser.json"));
      }
      if (allocatorFlag) {
        const directory = allocatorFlag.slice("--java-allocator=".length);
        await waitSession(sessionId, "pthread-allocator", path.resolve(directory, "pthread-allocator-browser.json"));
      }
      const stdioFlag = process.argv.find(arg => arg.startsWith("--java-stdio="));
      if (stdioFlag) {
        const directory = stdioFlag.slice("--java-stdio=".length);
        await waitSession(sessionId, "pthread-stdio", path.resolve(directory, "pthread-stdio-browser.json"));
        await waitSession(sessionId, "legacy-stdio", path.resolve(directory, "legacy-stdio-browser.json"));
      }
      const exitFlag = process.argv.find(arg => arg.startsWith("--java-exit="));
      if (exitFlag) {
        const directory = exitFlag.slice("--java-exit=".length);
        await waitSession(sessionId, "pthread-exit", path.resolve(directory, "pthread-exit-browser.json"));
        await waitSession(sessionId, "exit-pin", path.resolve(directory, "exit-pin-browser.json"));
        await waitSession(sessionId, "exit-admission", path.resolve(directory, "exit-admission-browser.json"));
        await waitSession(sessionId, "legacy-exit", path.resolve(directory, "legacy-exit-browser.json"));
      }
      const environmentFlag = process.argv.find(arg => arg.startsWith("--java-environment="));
      if (environmentFlag) {
        const directory = environmentFlag.slice("--java-environment=".length);
        await waitSession(sessionId, "pthread-environment", path.resolve(directory, "pthread-environment-browser.json"));
        await waitSession(sessionId, "legacy-environment", path.resolve(directory, "legacy-environment-browser.json"));
      }
      const libcStateFlag = process.argv.find(arg => arg.startsWith("--java-libc-state="));
      if (libcStateFlag) {
        const directory = libcStateFlag.slice("--java-libc-state=".length);
        await waitSession(sessionId, "pthread-libc-state", path.resolve(directory, "pthread-libc-state-browser.json"));
        await waitSession(sessionId, "legacy-libc-state", path.resolve(directory, "legacy-libc-state-browser.json"));
      }
      const credentialFlag = process.argv.find(arg => arg.startsWith("--java-credentials="));
      if (credentialFlag) {
        const directory = credentialFlag.slice("--java-credentials=".length);
        await waitSession(sessionId, "pthread-credentials", path.resolve(directory, "pthread-credentials-browser.json"));
        await waitSession(sessionId, "legacy-credentials", path.resolve(directory, "legacy-credentials-browser.json"));
      }
      const accountFlag = process.argv.find(arg => arg.startsWith("--java-accounts="));
      if (accountFlag) {
        const directory = accountFlag.slice("--java-accounts=".length);
        await waitSession(sessionId, "pthread-accounts", path.resolve(directory, "pthread-accounts-browser.json"));
        await waitSession(sessionId, "legacy-accounts", path.resolve(directory, "legacy-accounts-browser.json"));
      }
      const rlimitFlag = process.argv.find(arg => arg.startsWith("--java-resource-limits="));
      if (rlimitFlag) {
        const directory = rlimitFlag.slice("--java-resource-limits=".length);
        await waitSession(sessionId, "pthread-rlimit", path.resolve(directory, "pthread-rlimit-browser.json"));
        await waitSession(sessionId, "legacy-rlimit", path.resolve(directory, "legacy-rlimit-browser.json"));
      }
      await evaluate(sessionId, `document.querySelector('#suite-group').value = '';`);
      // Cancel an in-flight batch, then run again without restarting Bash.
      await evaluate(sessionId, `document.querySelector('#suite-files').value = '';
        document.querySelector('#suite-run').click();`);
      await until(sessionId, `!document.querySelector('#suite-cancel').disabled`);
      await evaluate(sessionId, `document.querySelector('#suite-cancel').click()`);
      await until(sessionId, `browserTestResults !== null && !document.querySelector('#suite-run').disabled`);
      assert.equal(await evaluate(sessionId, "browserTestResults.exitCode"), 130);
      await evaluate(sessionId, `document.querySelector('#terminal-input').value =
        'waste-test --json --results=/tmp/guest-suite.json setjmp-buffer-copy.wast >/tmp/guest-stdout.json; printf "__GUEST_BATCH__%s\\n" "$?"; cat /tmp/guest-suite.json';
        document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
      await until(sessionId, `document.querySelector('#terminal-transcript').textContent.includes('__GUEST_BATCH__0') &&
        document.querySelector('#terminal-transcript').textContent.includes('"identity":"engine-regressions/setjmp-buffer-copy.wast"')`);
      await evaluate(sessionId, `document.querySelector('#terminal-input').value =
        'waste-test --group=${coreGroup} --results=/tmp/guest-cancel.json >/tmp/guest-cancel.txt; printf "__GUEST_CANCEL__%s\\n" "$?"';
        document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable: true}));`);
      await until(sessionId, `browserTestSuite.running !== null`);
      await evaluate(sessionId, `worker.postMessage({type:'input', bytes:[3]})`);
      await until(sessionId, `document.querySelector('#terminal-transcript').textContent.includes('__GUEST_CANCEL__130')`);
      console.log("PASS offline guest launcher: JSON/report redirection and Ctrl-C return to shell");
      if (process.argv.includes("--suite-full")) {
        await evaluate(sessionId, `document.querySelector('#suite-jobs').value = 4;
          document.querySelector('#suite-run').click();`);
        await until(sessionId, `browserTestResults !== null && !document.querySelector('#suite-run').disabled`, 300000);
        const report = await evaluate(sessionId, "browserTestResults");
        fs.writeFileSync(path.join(artifacts, "mounted-suite-results.json"), JSON.stringify(report, null, 2) + "\n");
        const identities = await evaluate(sessionId,
          "browserTestSuite.list().then(tests => tests.map(test => test.identity))");
        assert.deepEqual(report.tests.map(test => test.identity), identities);
        assert.equal(report.exitCode, 0);
        console.log("PASS production browser batch: full mounted corpus", report.summary);
      }
      await evaluate(sessionId, `document.querySelector('#terminal-input').value =
        'echo __BASH_AFTER_SUITE__';
        document.querySelector('#terminal-form').dispatchEvent(new Event('submit', {cancelable:true}));`);
      await until(sessionId, `document.querySelector('#terminal-transcript').textContent
        .includes(String.fromCharCode(13) + '__BASH_AFTER_SUITE__')`);
    }
    const pageEvents = events.filter(event => event.sessionId === sessionId);
    assert.deepEqual(pageEvents.filter(event => event.method === "Runtime.exceptionThrown"), []);
    const requests = pageEvents.filter(event => event.method === "Network.requestWillBeSent")
      .map(event => event.params.request.url);
    assert(requests.includes(url), "must navigate the actual file:// page");
    assert(requests.every(request => request === url || /^(data:|blob:)/.test(request)),
      "offline page requested an external runtime resource");
    const screenshot = await call("Page.captureScreenshot", {format: "png"}, sessionId);
    fs.writeFileSync(path.join(artifacts, target + ".png"), Buffer.from(screenshot.data, "base64"));
    console.log(`PASS ${target}: actual file:// archive boot, DOM, worker, and no external requests`);
    await call("Target.closeTarget", {targetId});
  }
})().catch(error => {
  console.error(error.stack || error);
  process.exitCode = 1;
}).finally(async () => {
  if (browserMemoryTimer) clearInterval(browserMemoryTimer);
  sampleBrowserMemory();
  if (browserMemory) {
    fs.writeFileSync(browserMemoryReportPath, JSON.stringify({
      fixture: "PlantUML Graphviz class via offline file:// page",
      chromiumPid: browser.pid,
      passed: plantumlGraphvizClassPassed,
      browserTreePeakRssKiB: browserMemory.peakTreeRssKiB || null,
      browserTreePeakPssKiB: browserMemory.peakTreePssKiB || null,
      processCountAtPeak: browserMemory.peakProcessCount,
      finalTreeRssKiB: browserMemory.lastTreeRssKiB,
      finalTreePssKiB: browserMemory.lastTreePssKiB,
      sampleCount: browserMemory.samples,
      sampleIntervalMs: browserMemory.sampleIntervalMs,
      pssSampleIntervalMs: browserMemory.pssSampleIntervalMs,
      elapsedSeconds: Number(((Date.now() - browserMemoryStarted) / 1000).toFixed(3)),
      measurement: "Sum of Linux /proc/<pid>/status VmRSS and smaps_rollup Pss for Chromium and sampled descendants",
    }, null, 2) + "\n");
  }
  const exited = new Promise(resolve => browser.once("exit", resolve));
  if (browser.exitCode === null && browser.signalCode === null) {
    browser.kill();
    await exited;
  }
  fs.rmSync(profile, {recursive: true, force: true});
});
