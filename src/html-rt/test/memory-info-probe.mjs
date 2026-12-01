import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {Worker} from "node:worker_threads";
import {createWaste, createWasteWorker} from "../command/waste.mjs";

const engine = await readFile("build/html-rt/wasm.wasm");
const files = {
  "/tmp/memory-info.wasm": {bytes: await readFile("build/aux/java/zero/memory-info.wasm"), mode: 0o755},
  "/tmp/memory-info-failure.wasm": {bytes: await readFile("build/aux/java/zero/memory-info-failure.wasm"), mode: 0o755},
  "/usr/lib/waste/shared-v1/libc.so.wasm": await readFile("src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")
};
async function check(runtime) {
  for (const limit of [128, 256]) {
    const result = await runtime.run({executable: "/tmp/memory-info.wasm", limits: {maxMemoryPages: limit}});
    assert.equal(result.exitCode, 0, result.message);
    assert.equal(result.stdout.length, 72);
    const view = new DataView(result.stdout.buffer, result.stdout.byteOffset, result.stdout.byteLength);
    assert.deepEqual(Array.from({length: 16}, (_, i) => view.getUint32(i * 4, true)), Array(16).fill(1));
    assert.equal(view.getUint32(64, true), limit);
    assert.equal(view.getUint32(68, true), 0);
  }
  const result = await runtime.run({executable: "/tmp/memory-info-failure.wasm"});
  assert.equal(result.exitCode, 0, result.message);
  assert.equal(result.stdout.length, 48);
  const view = new DataView(result.stdout.buffer, result.stdout.byteOffset, result.stdout.byteLength);
  assert.deepEqual(Array.from({length: 12}, (_, i) => view.getUint32(i * 4, true)),
    [1,1,1,1,1,1,1,1,2,1,1,1]);
}
const direct = await createWaste({engine, files}); await check(direct); direct.dispose();
const worker = await createWasteWorker({engine, files, workerFactory: () =>
  new Worker(new URL("./embedding-worker-node.mjs", import.meta.url))});
await check(worker); await worker.dispose();
console.log("PASS HotSpot memory information: direct and Node worker, configured caps and unknown errors");
