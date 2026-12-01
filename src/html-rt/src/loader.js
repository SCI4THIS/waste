"use strict";

var g = {
  is_staging: true,
  /* Authored frontend and generated data have distinct staging roots.
   * Archive member names stay unchanged in the offline page. */
  staging_data_root: "../../../build/html-rt/",
  /* Extracted package files are boot inputs; writable guest state belongs
   * to each C engine instance. */
  tar_hash: Object.create(null),
  tar_meta: Object.create(null),
  manifest_chunks: [],
  xzauxModule: null,
};

/* Load a binary file (wasm, etc) — returns ArrayBuffer */
async function loadBinary(filename) {
  if (g.is_staging) return (await fetch(stagingDataPath(filename))).arrayBuffer();
  return g.tar_hash[filename].arrayBuffer();
}

/* Load a text file (json, wast, js) — returns string */
async function loadText(filename) {
  if (g.is_staging) return (await fetch(stagingDataPath(filename))).text();
  return g.tar_hash[filename].text();
}

/* Load and parse a JSON file — returns object */
async function loadJSON(filename) {
  if (g.is_staging) return (await fetch(stagingDataPath(filename))).json();
  const text = await g.tar_hash[filename].text();
  return JSON.parse(text);
}

/* Reuse the tarballjs file map and freshly generated mount metadata. No second copy
 * of the guest tree is embedded in a custom filesystem bundle. */
var installedVfsLoading = null;
function loadInstalledVfs() {
  if (!installedVfsLoading) installedVfsLoading = (async () => {
    const inventory = await loadBinary("vfs-manifest.json");
    const manifest = JSON.parse(new TextDecoder().decode(inventory));
    const files = [];
    for (const [index, entry] of manifest.entries.entries()) {
      if (entry.role === "directory" || entry.role === "interpreter") continue;
      if (!entry.path.startsWith("/") || entry.path.split("/").includes(".."))
        throw new Error("Unsafe installed VFS path");
      const name = entry.path.slice(1);
      const bytes = g.is_staging ? await (await fetch("../../vfs/" + name)).arrayBuffer() :
        await loadBinary(name);
      files.push({index, bytes});
    }
    return {inventory, files};
  })().catch(error => { installedVfsLoading = null; throw error; });
  return installedVfsLoading;
}

/* Create a Web Worker — file URL in staging, Blob URL from tar in production */
async function createWorker(filename) {
  if (g.is_staging) {
    const source = await loadText(filename);
    const config = "globalThis.WASTE_CONFIG = Object.freeze(" + JSON.stringify(WASTE_CONFIG) + ");\n";
    const url = URL.createObjectURL(new Blob([config, source], {type: "text/javascript"}));
    const worker = new Worker(url);
    URL.revokeObjectURL(url);
    return worker;
  }
  if (filename === "worker.js") filename = "root/app/worker.js";
  var src = await g.tar_hash[filename].text();
  var url = URL.createObjectURL(new Blob([src], {type: "text/javascript"}));
  var w = new Worker(url);
  URL.revokeObjectURL(url);
  return w;
}

/* Production frontend files live in the compressed installed VFS. */
async function loadWebappFiles() {
  const style = document.createElement("style");
  style.textContent = await loadText("root/app/style.css");
  document.head.appendChild(style);
  for (const filename of [
    "root/app/terminal/model.js",
    "root/app/terminal/glf.js",
    "root/app/terminal/renderer.js",
    "root/app/terminal/render-test.js",
    "root/app/test-suite.js",
    "root/app/app.js",
  ]) {
    const source = await loadText(filename);
    /* The archive already owns these bytes. A second Blob for a large font
     * script can exhaust Chromium's Blob quota before the worker starts. */
    const script = document.createElement("script");
    const sourceName = "waste-vfs:///" + filename;
    let failure = null;
    const onError = event => {
      if (event.filename === sourceName)
        failure = event.error || new Error(event.message || "Unable to load " + filename);
    };
    script.textContent = source + "\n//# sourceURL=" + sourceName;
    window.addEventListener("error", onError);
    try {
      document.head.appendChild(script);
      if (failure) throw failure;
    } finally {
      window.removeEventListener("error", onError);
      script.remove();
    }
  }
}

function stagingDataPath(filename) {
  if (filename === "launch.wast") return g.staging_data_root + "bash/launch.wast";
  if (filename === "payload.json") return g.staging_data_root + "tests/payload.json";
  if (filename === "waste-wast.wasm") return g.staging_data_root + filename;
  if (filename === "vfs-manifest.json") return g.staging_data_root + "bash/vfs-manifest.json";
  if (filename === "browser-corpus-expected-failures.txt") return "../../../src/html-rt/test/" + filename;
  return filename;
}

/* Decode UTF-8 base-122 string (compatible with submodules/Base122) to bytes. */
function decodeBase122(strData) {
  var illegals = [0, 10, 13, 34, 38, 92];
  var maxLen = ((strData.length * 7) >>> 2) + 1;
  var decoded = new Uint8Array(maxLen);
  var decodedIndex = 0;
  var curByte = 0;
  var bitOfByte = 0;

  function push7(byte) {
    byte <<= 1;
    curByte |= (byte >>> bitOfByte);
    bitOfByte += 7;
    if (bitOfByte >= 8) {
      decoded[decodedIndex++] = curByte;
      bitOfByte -= 8;
      curByte = (byte << (7 - bitOfByte)) & 255;
    }
  }

  for (var i = 0; i < strData.length; i++) {
    var c = strData.charCodeAt(i);
    if (c > 127) {
      var illegalIndex = (c >>> 8) & 7;
      if (illegalIndex !== 7) push7(illegals[illegalIndex]);
      push7(c & 127);
    } else {
      push7(c);
    }
  }
  return decoded.slice(0, decodedIndex);
}

/* Concatenate chunk arrays into one ArrayBuffer, releasing chunk refs progressively. */
function joinChunks(chunks, totalLength) {
  var combined = new Uint8Array(totalLength);
  var offset = 0;
  for (var i = 0; i < chunks.length; i++) {
    var chunk = chunks[i];
    combined.set(chunk, offset);
    offset += chunk.byteLength;
    chunks[i] = null;
  }
  return combined.buffer;
}

/* xzaux.wasm-based XZ stream decompression over input/output chunk arrays. */
async function decompressArchive(compressedChunks) {
  var xzUrl = (typeof XZAUX_URL !== "undefined") ? XZAUX_URL : null;
  if (!g.xzauxModule && !xzUrl) throw new Error("no XZ decompressor available");
  var xzSource = g.xzauxModule || await fetch(xzUrl).then(function(r) {
    if (!r.ok) throw new Error("unable to load xz-embedded");
    return r.arrayBuffer();
  });

  var chunkIndex = 0;
  var chunkOffset = 0;
  var outputChunks = [];
  var outputLength = 0;
  var memory = null;

  var imports = {env: {
    input_chunk: function(buf, buflen) {
      while (chunkIndex < compressedChunks.length) {
        var cur = compressedChunks[chunkIndex];
        var remaining = cur.length - chunkOffset;
        if (remaining > 0) {
          var n = Math.min(remaining, buflen);
          new Uint8Array(memory.buffer, buf, n).set(
            cur.subarray(chunkOffset, chunkOffset + n));
          chunkOffset += n;
          return n;
        }
        compressedChunks[chunkIndex] = null;
        chunkIndex++;
        chunkOffset = 0;
      }
      return 0;
    },
    output_chunk: function(buf, buflen) {
      var copy = new Uint8Array(memory.buffer, buf, buflen).slice();
      outputChunks.push(copy);
      outputLength += buflen;
    },
  }};

  var result = await WebAssembly.instantiate(xzSource, imports);
  var instance = result.instance || result;
  memory = instance.exports.memory;
  var status = instance.exports.xzaux_wasm_main();
  if (status !== 0) throw new Error("XZ decompression failed (code " + status + ")");
  return joinChunks(outputChunks, outputLength);
}

/* Keep tarballjs extraction, supplying ustar prefix handling and bounded
 * header checks that its small upstream reader does not expose. */
function packageTarReader() {
  return new (class extends tarball.TarReader {
    _readString(offset, size) {
      const bytes = new Uint8Array(this.buffer, offset, size);
      const end = bytes.indexOf(0);
      return new TextDecoder("utf-8", {fatal: true}).decode(bytes.subarray(0, end < 0 ? size : end));
    }
    _readFileName(offset) {
      const name = this._readString(offset, 100);
      const prefix = this._readString(offset + 345, 155);
      return prefix ? prefix + "/" + name : name;
    }
    _readFileSize(offset) {
      const number = (at, n) => {
        const value = this._readString(at, n).trim();
        if (!/^[0-7]+$/.test(value)) throw new Error("Invalid tar number");
        return parseInt(value, 8);
      };
      const size = number(offset + 124, 12);
      if (!Number.isSafeInteger(size) || offset + 512 + Math.ceil(size / 512) * 512 > this.buffer.byteLength)
        throw new Error("Truncated tar file");
      const header = new Uint8Array(this.buffer, offset, 512);
      let checksum = 0;
      for (let i = 0; i < 512; i++) checksum += i >= 148 && i < 156 ? 32 : header[i];
      if (checksum !== number(offset + 148, 8)) throw new Error("Invalid tar checksum");
      return size;
    }
    _readFileType(offset) {
      const type = new Uint8Array(this.buffer, offset + 156, 1)[0];
      if (type === 0 || type === 48) return "file";
      if (type === 53) return "directory";
      throw new Error("Unsupported tar entry type");
    }
  })();
}

/* Keep views of the one decoded archive, rather than copying every installed
 * file into Chromium's separately quota-limited Blob store. Callers receive
 * an owned buffer so transferring or modifying it cannot change boot inputs. */
function packageFile(bytes) {
  return Object.freeze({
    size: bytes.byteLength,
    arrayBuffer: async () => bytes.slice().buffer,
    text: async () => new TextDecoder().decode(bytes),
  });
}

/* Boot: inflate the compressed tar archive, populate tar_hash (the VFS),
 * then call the application callback.  In staging mode, skip straight to
 * the callback — files are served directly by the dev server.
 *
 * onProgress(message, detail) is called at each stage so the page can
 * update a loading screen.  detail is optional (e.g. byte counts). */
async function boot(callback, onProgress) {
  function progress(message, detail) {
    if (onProgress) onProgress(message, detail);
  }

  if (g.is_staging) {
    progress("Loading\u2026");
    await callback();
    return;
  }

  progress("Loading xz-embedded\u2026");
  var xzUrl = (typeof XZAUX_URL !== "undefined") ? XZAUX_URL : null;
  if (!xzUrl) throw new Error("no XZ decompressor available");
  var xzBytes = await fetch(xzUrl).then(function(r) {
    if (!r.ok) throw new Error("unable to load xz-embedded");
    return r.arrayBuffer();
  });
  g.xzauxModule = await WebAssembly.compile(xzBytes);

  progress("Loading compressed app\u2026");

  /* Collect Base122 DOM chunks and/or MANIFEST_URLS binary chunks */
  var compressedChunks = [];
  var totalBytes = 0;
  if (typeof document !== "undefined" && document.querySelectorAll) {
    var b122Els = document.querySelectorAll("[data-b122]");
    for (var k = 0; k < b122Els.length; k++) {
      var raw = b122Els[k].getAttribute("data-b122");
      if (raw) {
        var bytes = decodeBase122(raw);
        compressedChunks.push(bytes);
        totalBytes += bytes.byteLength;
      }
      b122Els[k].removeAttribute("data-b122");
    }
  }
  if (typeof MANIFEST_URLS !== "undefined" && MANIFEST_URLS.length > 0) {
    var fetched = await Promise.all(
      MANIFEST_URLS.map(function(url) { return fetch(url).then(function(r) { return r.arrayBuffer(); }); })
    );
    for (var i = 0; i < fetched.length; i++) {
      var view = new Uint8Array(fetched[i]);
      compressedChunks.push(view);
      totalBytes += view.byteLength;
    }
  }
  progress("Decompressing app\u2026", (totalBytes / 1024) | 0);

  /* Decompress XZ directly into one contiguous ArrayBuffer */
  var decompressedBuffer = await decompressArchive(compressedChunks);
  var decompressedSize = decompressedBuffer.byteLength;
  progress("Unpacking\u2026", (decompressedSize / 1024) | 0);

  /* Untar via tarballjs — populates the VFS backing store */
  var tar = packageTarReader();
  var entries = tar.readArrayBuffer(decompressedBuffer);
  var fileCount = 0;
  for (var j = 0; j < entries.length; j++) {
    var name = entries[j].name.replace(/^\.\//, "");
    if (entries[j].type === "directory") name = name.replace(/\/$/, "");
    if (!name || name === ".") continue;
    if (name.startsWith("/") || name.split("/").some(part => !part || part === "." || part === "..") ||
        /[\x00-\x1f\\]/.test(name) || Object.prototype.hasOwnProperty.call(g.tar_hash, name))
      throw new Error("Unsafe or duplicate tar path");
    g.tar_hash[name] = packageFile(tar.getFileBinary(entries[j].name));
    g.tar_meta[name] = {type: entries[j].type, size: entries[j].size};
    fileCount++;
  }
  progress("Loaded " + fileCount + " files", (decompressedSize / 1024) | 0);

  progress("Starting Bash\u2026");
  await callback();
}
