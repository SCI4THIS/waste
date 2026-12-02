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
  compressed_chunks: null,
  xzauxModule: null,
};

/* Ensure an evicted entry (released to save mobile RAM) is re-hydrated
 * lazily from the compressed archive if Restart Bash or Installed Tests runs. */
var archiveHydrating = null;
async function ensureTarEntry(filename) {
  if (g.is_staging) return null;
  if (g.tar_hash[filename]) return g.tar_hash[filename];
  if (!g.tar_meta[filename] || !g.compressed_chunks) return null;
  if (!archiveHydrating) {
    archiveHydrating = decompressToVfs().finally(() => { archiveHydrating = null; });
  }
  await archiveHydrating;
  return g.tar_hash[filename] || null;
}

/* Load a binary file (wasm, etc) — returns ArrayBuffer */
async function loadBinary(filename) {
  if (g.is_staging) return (await fetch(stagingDataPath(filename))).arrayBuffer();
  const entry = await ensureTarEntry(filename);
  return entry.arrayBuffer();
}

/* Load a text file (json, wast, js) — returns string */
async function loadText(filename) {
  if (g.is_staging) return (await fetch(stagingDataPath(filename))).text();
  const entry = await ensureTarEntry(filename);
  return entry.text();
}

/* Load and parse a JSON file — returns object */
async function loadJSON(filename) {
  if (g.is_staging) return (await fetch(stagingDataPath(filename))).json();
  const entry = await ensureTarEntry(filename);
  const text = await entry.text();
  return JSON.parse(text);
}

/* Read one installed VFS file buffer; when releaseLarge is true for files >= 1 MB,
 * transfer ownership of the underlying ArrayBuffer instead of duplicating it. */
async function readInstalledVfsEntry(name, releaseLarge) {
  if (g.is_staging) return (await fetch("../../vfs/" + name)).arrayBuffer();
  const entry = await ensureTarEntry(name);
  if (releaseLarge && entry.size >= 1048576 && entry.takeBuffer) {
    const owned = entry.takeBuffer();
    if (owned) {
      g.tar_hash[name] = null;
      return owned;
    }
  }
  return entry.arrayBuffer();
}

/* Reuse the tarballjs file map and freshly generated mount metadata. No second copy
 * of the guest tree is embedded in a custom filesystem bundle. */
function loadInstalledVfs() {
  return (async () => {
    const inventory = await loadBinary("vfs-manifest.json");
    const manifest = JSON.parse(new TextDecoder().decode(inventory));
    const files = [];
    for (const [index, entry] of manifest.entries.entries()) {
      if (entry.role === "directory" || entry.role === "interpreter") continue;
      if (!entry.path.startsWith("/") || entry.path.split("/").includes(".."))
        throw new Error("Unsafe installed VFS path");
      const name = entry.path.slice(1);
      const bytes = await readInstalledVfsEntry(name, false);
      files.push({index, bytes});
    }
    return {inventory, files};
  })();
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

/* Streaming ustar tar unpacker fed directly by xzaux.wasm output chunks,
 * avoiding any 368+ MB contiguous intermediate tar buffer allocation. */
function createTarStreamUnpacker(onEntry, shouldStore) {
  const headerBuf = new Uint8Array(512);
  const utf8Fatal = new TextDecoder("utf-8", {fatal: true});
  let headerPos = 0;
  let entryBytes = null;
  let entryOffset = 0;
  let entryRemaining = 0;
  let entryName = "";
  let skipEntry = false;
  let padRemaining = 0;
  let eof = false;

  const readString = (offset, size) => {
    const view = headerBuf.subarray(offset, offset + size);
    const end = view.indexOf(0);
    return utf8Fatal.decode(view.subarray(0, end < 0 ? size : end));
  };
  const readOctal = (offset, size) => {
    const value = readString(offset, size).trim();
    if (!/^[0-7]+$/.test(value)) throw new Error("Invalid tar number");
    return parseInt(value, 8);
  };
  const normalizeAndCheckPath = rawName => {
    let name = rawName.replace(/^\.\//, "");
    if (!name || name === ".") return null;
    if (name.startsWith("/") || name.split("/").some(part => !part || part === "." || part === "..") ||
        /[\x00-\x1f\\]/.test(name))
      throw new Error("Unsafe or duplicate tar path");
    return name;
  };
  const parseHeader = () => {
    const rawBase = readString(0, 100);
    if (rawBase.length === 0) {
      eof = true;
      return;
    }
    const typeCode = headerBuf[156];
    let type;
    if (typeCode === 0 || typeCode === 48) type = "file";
    else if (typeCode === 53) type = "directory";
    else throw new Error("Unsupported tar entry type");

    const size = readOctal(124, 12);
    if (!Number.isSafeInteger(size)) throw new Error("Truncated tar file");
    let checksum = 0;
    for (let i = 0; i < 512; i++) checksum += i >= 148 && i < 156 ? 32 : headerBuf[i];
    if (checksum !== readOctal(148, 8)) throw new Error("Invalid tar checksum");

    const prefix = readString(345, 155);
    const fullName = prefix ? prefix + "/" + rawBase : rawBase;
    const norm = normalizeAndCheckPath(type === "directory" ? fullName.replace(/\/$/, "") : fullName);
    if (type === "directory") {
      if (size > 0) padRemaining = Math.ceil(size / 512) * 512;
      if (norm) onEntry(norm, type, size, new Uint8Array(0));
      return;
    }
    if (size === 0) {
      if (norm) onEntry(norm, type, 0, new Uint8Array(0));
      return;
    }
    entryName = norm || "";
    skipEntry = !entryName || Boolean(shouldStore && !shouldStore(entryName));
    entryBytes = skipEntry ? null : new Uint8Array(size);
    entryOffset = 0;
    entryRemaining = size;
    padRemaining = (512 - (size % 512)) % 512;
  };

  return {
    push(chunk) {
      let pos = 0;
      while (pos < chunk.byteLength && !eof) {
        if (entryRemaining > 0) {
          const take = Math.min(entryRemaining, chunk.byteLength - pos);
          if (!skipEntry) entryBytes.set(chunk.subarray(pos, pos + take), entryOffset);
          entryOffset += take;
          entryRemaining -= take;
          pos += take;
          if (entryRemaining === 0) {
            if (entryName) onEntry(entryName, "file", entryOffset, skipEntry ? null : entryBytes);
            entryBytes = null;
            skipEntry = false;
          }
          continue;
        }
        if (padRemaining > 0) {
          const skip = Math.min(padRemaining, chunk.byteLength - pos);
          padRemaining -= skip;
          pos += skip;
          continue;
        }
        const need = 512 - headerPos;
        const take = Math.min(need, chunk.byteLength - pos);
        headerBuf.set(chunk.subarray(pos, pos + take), headerPos);
        headerPos += take;
        pos += take;
        if (headerPos === 512) {
          headerPos = 0;
          parseHeader();
        }
      }
    },
    finish() {
      if (entryRemaining > 0 || padRemaining > 0) throw new Error("Truncated tar file");
      for (let i = 0; i < headerPos; i++) {
        if (headerBuf[i] !== 0) throw new Error("Truncated tar file");
      }
    }
  };
}

/* xzaux.wasm-based streaming XZ -> tar extraction over compressed chunks. */
async function decompressArchiveStream(nextCompressedChunk, onEntry, shouldStore) {
  var xzUrl = (typeof XZAUX_URL !== "undefined") ? XZAUX_URL : null;
  if (!g.xzauxModule && !xzUrl) throw new Error("no XZ decompressor available");
  var xzSource = g.xzauxModule || await fetch(xzUrl).then(function(r) {
    if (!r.ok) throw new Error("unable to load xz-embedded");
    return r.arrayBuffer();
  });

  var curChunk = null;
  var chunkOffset = 0;
  var outputLength = 0;
  var memory = null;
  var unpacker = createTarStreamUnpacker(onEntry, shouldStore);

  var imports = {env: {
    input_chunk: function(buf, buflen) {
      while (true) {
        if (!curChunk || chunkOffset >= curChunk.length) {
          curChunk = nextCompressedChunk();
          chunkOffset = 0;
          if (!curChunk) return 0;
        }
        var remaining = curChunk.length - chunkOffset;
        if (remaining > 0) {
          var n = Math.min(remaining, buflen);
          new Uint8Array(memory.buffer, buf, n).set(
            curChunk.subarray(chunkOffset, chunkOffset + n));
          chunkOffset += n;
          return n;
        }
      }
    },
    output_chunk: function(buf, buflen) {
      var view = new Uint8Array(memory.buffer, buf, buflen);
      unpacker.push(view);
      outputLength += buflen;
    },
  }};

  var result = await WebAssembly.instantiate(xzSource, imports);
  var instance = result.instance || result;
  memory = instance.exports.memory;
  var status = instance.exports.xzaux_wasm_main();
  if (status !== 0) throw new Error("XZ decompression failed (code " + status + ")");
  unpacker.finish();
  return outputLength;
}

/* Keep views of each decoded per-file Uint8Array, rather than copying every
 * installed file into Chromium's separately quota-limited Blob store. */
function packageFile(bytes) {
  let owned = bytes;
  const utf8 = new TextDecoder();
  return Object.freeze({
    size: bytes.byteLength,
    arrayBuffer: async () => owned.slice().buffer,
    text: async () => utf8.decode(owned),
    takeBuffer: () => {
      if (!owned || owned.byteOffset !== 0 || owned.byteLength !== owned.buffer.byteLength)
        return null;
      const buf = owned.buffer;
      owned = null;
      return buf;
    },
  });
}

async function decompressToVfs() {
  let idx = 0;
  const chunks = g.compressed_chunks;
  let fileCount = 0;
  const decompressedSize = await decompressArchiveStream(
    () => (idx < chunks.length ? chunks[idx++] : null),
    (name, type, size, bytes) => {
      if (!g.tar_hash[name]) {
        if (Object.prototype.hasOwnProperty.call(g.tar_hash, name) && g.tar_meta[name]) {
          // Only permit re-population for previously evicted entries during rehydration.
          if (g.tar_hash[name] !== null) throw new Error("Unsafe or duplicate tar path");
        }
        g.tar_hash[name] = packageFile(bytes);
        if (!g.tar_meta[name]) {
          g.tar_meta[name] = {type, size};
        }
      }
      fileCount++;
    }
  );
  return {decompressedSize, fileCount};
}

/* Boot: stream-inflate the compressed tar archive into tar_hash (the VFS),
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

  progress("Decompressing app\u2026");

  /* Retain only the compact ~75 MB compressed chunks (releasing DOM nodes and
   * strings immediately) so large unpacked buffers can be transferred to the worker
   * and still re-hydrated lazily on Restart Bash / Installed Tests. */
  var compressedChunks = [];
  var b122Els = (typeof document !== "undefined" && document.querySelectorAll)
    ? Array.from(document.querySelectorAll("[data-b122]")) : [];
  var b122Idx = 0;
  var urlIdx = 0;
  var urlChunks = [];
  if (typeof MANIFEST_URLS !== "undefined" && MANIFEST_URLS.length > 0) {
    var fetched = await Promise.all(
      MANIFEST_URLS.map(function(url) { return fetch(url).then(function(r) { return r.arrayBuffer(); }); })
    );
    for (var i = 0; i < fetched.length; i++) {
      var view = new Uint8Array(fetched[i]);
      urlChunks.push(view);
      compressedChunks.push(view);
    }
  }

  var fileCount = 0;
  var decompressedSize = await decompressArchiveStream(function() {
    if (b122Idx < b122Els.length) {
      var el = b122Els[b122Idx];
      b122Els[b122Idx++] = null;
      var raw = el.getAttribute("data-b122");
      el.removeAttribute("data-b122");
      if (typeof el.remove === "function") el.remove();
      if (raw) {
        var bytes = decodeBase122(raw);
        compressedChunks.push(bytes);
        return bytes;
      }
      return new Uint8Array(0);
    }
    if (urlIdx < urlChunks.length) return urlChunks[urlIdx++];
    return null;
  }, function(name, type, size, entryBytes) {
    if (Object.prototype.hasOwnProperty.call(g.tar_hash, name))
      throw new Error("Unsafe or duplicate tar path");
    g.tar_hash[name] = entryBytes ? packageFile(entryBytes) : null;
    g.tar_meta[name] = {type: type, size: size};
    fileCount++;
  }, function(name) {
    return !/^(?:bin|etc|lib|tmp|usr|var|root\/test)\//.test(name);
  });

  g.compressed_chunks = compressedChunks;
  progress("Loaded " + fileCount + " files", (decompressedSize / 1024) | 0);

  progress("Starting Bash\u2026");
  await callback();
}
