import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {Worker} from "node:worker_threads";
import {createWaste, createWasteWorker} from "../command/waste.mjs";

const engine = await readFile("build/html-rt/wasm.wasm");
const files = {
  "/tmp/java-jvm-path.wasm": {bytes: await readFile("build/aux/java/zero/jvm-path.wasm"), mode: 0o755},
  "/usr/lib/waste/shared-v1/libc.so.wasm": await readFile("src/vfs/usr/lib/waste/shared-v1/libc.so.wasm")
};
async function check(runtime) {
  const result = await runtime.run({executable: "/tmp/java-jvm-path.wasm"});
  assert.equal(result.exitCode, 0, result.message);
  assert.equal(result.stdout.length, 68);
  const view = new DataView(result.stdout.buffer, result.stdout.byteOffset, result.stdout.byteLength);
  assert.deepEqual(Array.from({length: 17}, (_, i) => view.getUint32(4 * i, true)),
    [1, 71, 0, 1, 34, 1, 1, 1, 0, 1, 0, 1, 1, 1, 1792, 1, 23]);
}
const direct = await createWaste({engine, files});
await check(direct);
direct.dispose();
const worker = await createWasteWorker({engine, files, workerFactory: () =>
  new Worker(new URL("./embedding-worker-node.mjs", import.meta.url))});
await check(worker);
await worker.dispose();
console.log("PASS static JVM path: direct and Node worker, cwd/fork/re-exec");
