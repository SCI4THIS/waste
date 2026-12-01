import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {Worker} from "node:worker_threads";
import {createWaste, createWasteWorker} from "../command/waste.mjs";

const engine = await readFile("build/html-rt/wasm.wasm");
const files = {
  "/usr/bin/budget-probe": await readFile("build/aux/java/zero/budget.wasm"),
  "/usr/lib/waste/shared-v1/libc.so.wasm": await readFile("src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")
};
async function check(runtime, limit) {
  const result = await runtime.run({executable: "/usr/bin/budget-probe", limits: {maxMemoryPages: limit}});
  assert.equal(result.exitCode, 0, result.message);
  assert.equal(result.stdout.length, 80);
  const bytes = new DataView(result.stdout.buffer, result.stdout.byteOffset, result.stdout.byteLength);
  for (const offset of [0, 32]) {
    assert.equal(bytes.getUint32(offset, true), 1);
    assert.equal(bytes.getUint32(offset + 4, true), 1);
    assert.equal(bytes.getBigUint64(offset + 8, true), BigInt(limit));
    const used = bytes.getBigUint64(offset + 16, true);
    const peak = bytes.getBigUint64(offset + 24, true);
    assert(used > 0n && used <= peak && peak <= BigInt(limit));
    assert(peak <= BigInt(result.resources.memoryPagesPeak));
  }
  assert.equal(bytes.getUint32(64, true), 0);
  assert.equal(bytes.getUint32(68, true), 71);
  assert.equal(bytes.getInt32(72, true), -1);
  assert.equal(bytes.getUint32(76, true), 14);
}
const direct = await createWaste({engine, files});
await check(direct, 128);
await check(direct, 256);
direct.dispose();
const worker = await createWasteWorker({engine, files, workerFactory: () =>
  new Worker(new URL("./embedding-worker-node.mjs", import.meta.url))});
await check(worker, 128);
await check(worker, 256);
worker.dispose();
console.log("PASS limited memory budget snapshots: direct and Node worker, 128 and 256 pages");
