"use strict";
/* Production tarballjs/loader boundary, including Base122, xzaux.wasm and ustar prefixes. */
const assert = require("node:assert/strict");
const {execFileSync} = require("node:child_process");
const fs = require("node:fs");
const vm = require("node:vm");
const base122 = require("../../../submodules/Base122/base122.js");
function member(name, content = Buffer.from("data"), prefix = "", type = "0") {
  const header = Buffer.alloc(512);
  header.write(name, 0, 100);
  for (const [offset, value] of [[100,"0000644"], [108,"0000000"], [116,"0000000"],
    [124,content.length.toString(8).padStart(11,"0")], [136,"00000000000"]]) header.write(value, offset);
  header.fill(32, 148, 156);
  header[156] = type.charCodeAt(0);
  header.write("ustar", 257); header.write("00", 263); header.write(prefix, 345, 155);
  header.write(header.reduce((sum,b)=>sum+b,0).toString(8).padStart(6,"0")+"\0 ",148);
  return Buffer.concat([header, content, Buffer.alloc((512-content.length%512)%512)]);
}
function xzCompress(buf) {
  return execFileSync("xz", ["-c"], {input: buf, maxBuffer: 64 * 1024 * 1024});
}
function context(archive, blobLimit = Infinity, useBase122 = false) {
  const xzaux = fs.readFileSync("build/html-rt/xzaux.wasm");
  let allocated = 0;
  class QuotaBlob extends Blob {
    constructor(parts, options) {
      super(parts, options);
      allocated += this.size;
      if (allocated > blobLimit) throw new Error("Blob quota exceeded");
    }
  }
  const compressed = archive.subarray(0, 6).toString("latin1") === "\xfd7zXZ\x00" ? archive : xzCompress(archive);
  const b122Str = useBase122 ? Buffer.from(base122.encode(compressed)).toString("utf8") : null;
  const mockDocument = useBase122 ? {
    querySelectorAll(sel) {
      assert.equal(sel, "[data-b122]");
      let val = b122Str;
      return [{
        getAttribute(name) { return name === "data-b122" ? val : null; },
        removeAttribute(name) { if (name === "data-b122") val = null; },
      }];
    }
  } : undefined;
  const ctx = vm.createContext({Uint8Array, TextDecoder, TextEncoder, Blob: QuotaBlob,
    document: mockDocument,
    MANIFEST_URLS: useBase122 ? [] : ["package"], XZAUX_URL:"xz",
    fetch:async url=>({ok:true,arrayBuffer:async ()=>url === "xz" ? xzaux : compressed}),
    setTimeout, clearTimeout});
  vm.runInContext(fs.readFileSync("submodules/tarballjs/tarball.js","utf8"),ctx);
  vm.runInContext(fs.readFileSync("src/html-rt/src/loader.js","utf8"),ctx);
  ctx.g.is_staging = false;
  return ctx;
}
const archive = (...members) => Buffer.concat([...members, Buffer.alloc(1024)]);
(async () => {
  const fullName = "n".repeat(100), prefix = "directory/" + "p".repeat(100), leaf = "sample";
  for (const useBase122 of [false, true]) {
    const ctx = context(archive(member(fullName), member(leaf, Buffer.from("long"),prefix), member("__proto__")), Infinity, useBase122);
    await ctx.boot(()=>{});
    assert.equal(Buffer.from(await ctx.loadBinary(fullName)).toString(),"data");
    assert.equal(Buffer.from(await ctx.loadBinary(prefix+"/"+leaf)).toString(),"long");
    assert.equal(Buffer.from(await ctx.loadBinary("__proto__")).toString(),"data");
    assert.equal(Object.getPrototypeOf(ctx.g.tar_hash),null);
  }
  const large = archive(member("first", Buffer.alloc(150000, 65)), member("second", Buffer.alloc(150000, 66)));
  const limited = context(large, large.length + xzCompress(large).length);
  await limited.boot(()=>{});
  const copy = await limited.loadBinary("first");
  new Uint8Array(copy)[0] = 99;
  const again = await limited.loadBinary("first");
  assert.notEqual(copy, again);
  assert.equal(new Uint8Array(again)[0], 65, "a mutable/transferable read cannot alter the archive");
  assert.equal((await limited.loadText("second")).length, 150000);
  assert.equal(await limited.loadText("first"), "A".repeat(150000));
  const corrupt = member("sample"); corrupt[0] ^= 1;
  for (const bytes of [archive(corrupt), archive(member("../escape")),
    archive(member("/absolute")), archive(member("sample"),member("./sample")),
    archive(member("sample",Buffer.alloc(0),"","2")), member("sample").subarray(0,513)])
    await assert.rejects(context(bytes).boot(()=>{}));
  console.log("PASS tarballjs loader: Base122/xzaux decompression, bounded Blob use, owned read buffers, full-width names, ustar prefixes, bytes, prototype-safe map, checksums, truncation, unsafe/duplicate paths and unsupported types");
})().catch(error=>{console.error(error);process.exitCode=1;});
