"use strict";

// The same private C ownership checks as the native process-lifecycle gate.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "../../..");
const artifact = process.argv[2] || path.join(root, "build/html-rt/process-lifecycle-check.wasm");

(async () => {
  let exp;
  const floating = (pointer, length) => Number(new TextDecoder().decode(
    new Uint8Array(exp.memory.buffer, pointer, length)));
  const {instance} = await WebAssembly.instantiate(fs.readFileSync(artifact), {
    waste_host: {strtod: floating, strtof: floating},
  });
  exp = instance.exports;
  const status = exp.main();
  const bytes = new Uint8Array(exp.memory.buffer);
  const start = exp.probe_error();
  let end = start;
  while (end < bytes.length && bytes[end]) end++;
  const error = new TextDecoder().decode(bytes.subarray(start, end));
  assert.equal(status, 0, error);
  assert.equal(exp.probe_failures(), 0, error);
  assert(exp.probe_checks() > 0, "C lifecycle checks did not execute");
  console.log(JSON.stringify({runtime: "browser-c-" + path.basename(artifact).replace(/-check\.wasm$/, ""),
    checks: exp.probe_checks(), failures: exp.probe_failures()}));
})().catch(error => { console.error(error); process.exitCode = 1; });
