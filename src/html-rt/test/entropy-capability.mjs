// Raw public command ABI: inject entropy capabilities without changing the
// product host wrapper. Self-contained so the same function runs in a Blob worker.
export async function entropyCapabilityProbe(engine, executable, libc) {
  const check = (value, message) => { if (!value) throw Error(message); };
  let abi, mode, calls;
  ({exports: abi} = await WebAssembly.instantiate(await WebAssembly.compile(engine), {
    waste_command_host: {
      monotonic_ns: () => BigInt(Math.floor(performance.now() * 1e6)),
      realtime_ns: () => BigInt(Date.now()) * 1000000n,
      random: (pointer, length) => {
        calls++;
        if (mode === "missing") return -38;
        if (mode === "error") return -5;
        if (mode === "invalid") return 1;
        if (mode === "interrupted" && calls === 1) return -4;
        new Uint8Array(abi.memory.buffer, pointer, length).fill(0x5a);
        return 0;
      }
    }
  }));
  const encoder = new TextEncoder();
  function transfer(bytes, callback) {
    const pointer = abi.waste_command_alloc(bytes.length);
    check(pointer, "entropy transfer allocation");
    try {
      new Uint8Array(abi.memory.buffer, pointer, bytes.length).set(bytes);
      return callback(pointer, bytes.length);
    } finally { check(abi.waste_command_free(pointer) === 0, "entropy transfer release"); }
  }
  const options = new Uint8Array(64), optionsView = new DataView(options.buffer);
  optionsView.setUint32(0, 64, true);
  optionsView.setUint32(4, 1024, true); optionsView.setUint32(8, 1024, true);
  optionsView.setUint32(12, 5000, true); optionsView.setUint32(16, 1, true);
  const path = encoder.encode("/usr/bin/thread-probe"), arg = encoder.encode("entropy");
  const vector = new Uint8Array(12 + path.length + 4 + arg.length), view = new DataView(vector.buffer);
  view.setUint32(0, 1, true); view.setUint32(4, 0xffffffff, true); view.setUint32(8, path.length, true);
  vector.set(path, 12); view.setUint32(12 + path.length, arg.length, true); vector.set(arg, 16 + path.length);
  const results = [];
  for (mode of ["missing", "error", "invalid", "interrupted", "available"]) {
    calls = 0;
    const handle = transfer(options, (p, n) => abi.waste_command_create(1, 1, 31, p, n));
    check(handle, "entropy session creation");
    const statusPointer = abi.waste_command_alloc(328);
    try {
      for (const directory of ["/usr/lib/waste", "/usr/lib/waste/shared-v1"])
        transfer(encoder.encode(directory), (p, n) => check(abi.waste_command_mkdir(handle, p, n, 0o755) === 0, "entropy directory"));
      for (const [name, bytes, permissions] of [
        ["/usr/bin/thread-probe", executable, 0o755], ["/usr/lib/waste/shared-v1/libc.so.wasm", libc, 0o644]
      ]) transfer(encoder.encode(name), (p, n) => transfer(bytes, (data, size) =>
        check(abi.waste_command_put_file(handle, p, n, data, size, permissions) === 0, "entropy file")));
      check(transfer(vector, (p, n) => abi.waste_command_start(handle, p, n)) === 0, "entropy start");
      let state = 0, signal = 0, exitCode = 0;
      for (let steps = 0; steps < 10000; steps++) {
        check(abi.waste_command_inspect(handle, statusPointer, 328) === 0, "entropy inspect");
        const status = new DataView(abi.memory.buffer, statusPointer, 328);
        state = status.getUint32(4, true); signal = status.getUint32(16, true); exitCode = status.getInt32(12, true);
        if (state >= 3) break;
        check(abi.waste_command_step(handle) === 0, "entropy step");
        await new Promise(resolve => setTimeout(resolve, 0));
      }
      const failed = mode === "missing" || mode === "error" || mode === "invalid";
      check(state === (failed ? 4 : 3) && signal === (failed ? 6 : 0) && (failed || exitCode === 0), "entropy terminal outcome: " + mode);
      check(calls === (mode === "interrupted" ? 2 : 1), "entropy provider calls: " + mode);
      results.push({mode, state, signal, calls});
    } finally {
      check(abi.waste_command_free(statusPointer) === 0, "entropy status release");
      check(abi.waste_command_destroy(handle) === 0, "entropy session destruction");
    }
  }
  return results;
}
