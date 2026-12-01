import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {Worker} from "node:worker_threads";
import {createWaste, createWasteWorker} from "../command/waste.mjs";

const engine = await readFile("build/html-rt/wasm.wasm");
const files = {
  "/tmp/java-home.wasm": {bytes: await readFile("build/aux/java/zero/java-home.wasm"), mode: 0o755},
  "/tmp/java-props.wasm": {bytes: await readFile("build/aux/java/zero/java-properties.wasm"), mode: 0o755},
  "/tmp/java-boot.wasm": {bytes: await readFile("build/aux/java/zero/java-boot.wasm"), mode: 0o755},
  "/usr/lib/waste/shared-v1/libc.so.wasm": await readFile("src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")
};
const expected = {
  "/tmp/java-home.wasm": [-1,2,1,0,71,1,0,71,1,-1,22,1,-1,22,1,-1,20,1,-1,2,1,-1,34,1,-1,14,-1,36,1,0,71,1,0,71,1,0,0,71,1,0,71,1,0,71,1],
  "/tmp/java-props.wasm": [1,0,1,1,1,1,1,1,1,1,1,2,1,1,1,1,2,2,1,1,2,3,1,3,4,1,3,5,1,1,1,0,0,1,1792],
  "/tmp/java-boot.wasm": [0,1,0,1,0,1,1,1,0,0,0,1,1,1]
};
async function check(runtime) {
  for (const [executable, words] of Object.entries(expected)) {
    const result = await runtime.run({executable});
    assert.equal(result.exitCode, 0, result.message);
    assert.equal(result.stdout.length, words.length * 4);
    const view = new DataView(result.stdout.buffer, result.stdout.byteOffset, result.stdout.byteLength);
    assert.deepEqual(Array.from({length: words.length}, (_, i) => view.getInt32(i * 4, true)), words);
  }
}
const direct = await createWaste({engine, files});
await check(direct); direct.dispose();
const worker = await createWasteWorker({engine, files, workerFactory: () =>
  new Worker(new URL("./embedding-worker-node.mjs", import.meta.url))});
await check(worker); await worker.dispose();
console.log("PASS Java image discovery: direct and Node worker, synthetic images and re-exec");
