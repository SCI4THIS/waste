"use strict";

// Check WASTE's encoded opcodes against V8 using the same canonical assertions.
// This is a host language oracle; production browser guests use C-owned pages.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {spawnSync} = require("node:child_process");

(async () => {
  const [encoder, fixture, output] = process.argv.slice(2).map(value => path.resolve(value));
  const encoded = spawnSync(encoder, [fixture, output], {encoding: "utf8"});
  assert.equal(encoded.status, 0, encoded.stderr);
  const actions = JSON.parse(encoded.stdout);
  assert(actions.length > 0, "the canonical module has no assertions");
  const {instance} = await WebAssembly.instantiate(fs.readFileSync(output));
  const value = item => item.type === "i64" ? BigInt(item.value) : Number(item.value);
  for (const [index, action] of actions.entries()) {
    const invoke = () => instance.exports[action.function](...action.args.map(value));
    const message = `assertion ${index}: ${action.function}`;
    if (action.trap) assert.throws(invoke, WebAssembly.RuntimeError, message);
    else {
      const result = invoke();
      const expected = action.results.map(value);
      if (!expected.length) assert.equal(result, undefined, message);
      else assert.deepEqual([result], expected, message);
    }
  }
  console.log(JSON.stringify({runtime: "v8-atomic-reference", assertions: actions.length, failures: 0}));
})().catch(error => { console.error(error); process.exitCode = 1; });
