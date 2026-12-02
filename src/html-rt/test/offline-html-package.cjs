"use strict";

/* Read the package actually embedded in a production page, never staging
 * fallbacks. Browser fetch/decompression/DOM checks remain separate. */
const assert = require("node:assert/strict");
const crypto = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const {execFileSync} = require("node:child_process");

const root = path.resolve(__dirname, "../../..");
const base122 = require(path.join(root, "submodules/Base122/base122.js"));

function decodeEmbeddedArchive(html) {
  const b122Matches = [...html.matchAll(/<span\b[^>]*\bdata-b122="([^"]*)"/g)];
  if (b122Matches.length) {
    return Buffer.concat(b122Matches.map(match => Buffer.from(base122.decode(match[1]))));
  }
  const urlMatches = [...html.matchAll(/MANIFEST_URLS\.push\("(data:[^"]+)"\)/g)];
  if (!urlMatches.length) throw new Error("no embedded archive in HTML package");
  return Buffer.concat(urlMatches.map(match => {
    const data = /^data:application\/octet-stream;base64,([A-Za-z0-9+/=]+)$/.exec(match[1]);
    if (!data) throw new Error("offline archive has an external/invalid URL");
    return Buffer.from(data[1], "base64");
  }));
}

function readOfflinePackage(filename) {
  const html = fs.readFileSync(filename, "utf8");
  const compressed = decodeEmbeddedArchive(html);
  const xzMatch = /var XZAUX_URL\s*=\s*"(data:application\/wasm;base64,([A-Za-z0-9+/=]+))"/.exec(html);
  if (xzMatch) {
    const wasmBytes = Buffer.from(xzMatch[2], "base64");
    assert.deepEqual(wasmBytes.subarray(0, 4), Buffer.from([0, 97, 115, 109]),
      "embedded XZAUX_URL is not a valid Wasm module");
  }
  const tar = execFileSync("xz", ["-dc"], {
    input: compressed,
    maxBuffer: 512 * 1024 * 1024,
  });
  const files = new Map();
  const directories = new Set();
  const text = (offset, length) => tar.subarray(offset, offset + length)
    .toString("utf8").replace(/\0.*$/s, "");
  for (let offset = 0; offset + 512 <= tar.length;) {
    if (tar.subarray(offset, offset + 512).every(byte => byte === 0)) break;
    const prefix = text(offset + 345, 155);
    const name = ((prefix ? prefix + "/" : "") + text(offset, 100)).replace(/^\.\//, "");
    const size = parseInt(text(offset + 124, 12).trim(), 8);
    let checksum = 0;
    for (let i = 0; i < 512; i++) checksum += i >= 148 && i < 156 ? 32 : tar[offset + i];
    if (checksum !== parseInt(text(offset + 148, 8).trim(), 8) ||
        !Number.isSafeInteger(size) || size < 0 || offset + 512 + size > tar.length)
      throw new Error("invalid/truncated tar member");
    if (name.startsWith("/") || name.split("/").includes(".."))
      throw new Error(`unsafe tar path: ${name}`);
    const type = tar[offset + 156];
    if (type === 0 || type === 48) {
      if (files.has(name)) throw new Error(`duplicate tar file: ${name}`);
      files.set(name, tar.subarray(offset + 512, offset + 512 + size));
    } else if (type === 53) {
      if (name) directories.add(name.replace(/\/$/, ""));
    } else {
      throw new Error(`unsupported tar member type for ${name}`);
    }
    offset += 512 + Math.ceil(size / 512) * 512;
  }
  return {html, files, directories, read(name) {
    const bytes = files.get(name);
    if (!bytes) throw new Error(`offline package missing ${name}`);
    return bytes;
  }};
}

function assertPackagedVfsMatchesTree(page, treeRoot, treeManifestFn) {
  const manifest = JSON.parse(page.read("vfs-manifest.json"));
  const expected = treeManifestFn(treeRoot);
  const byPath = new Map(expected.entries.map(entry => [entry.path, entry]));
  assert.equal(manifest.entries.length, expected.entries.length);
  const transformed = new Map([
    ["/usr/share/plantuml/plantuml.jar", "verify_jar_equivalence"],
    ["/usr/lib/jvm/waste-openjdk-21/lib/ct.sym", "verify_jar_equivalence"],
    ["/usr/lib/jvm/waste-openjdk-21/lib/modules", "verify_jimage_equivalence"],
  ]);
  for (const actualEntry of manifest.entries) {
    const expectedEntry = byPath.get(actualEntry.path);
    assert(expectedEntry, `unexpected packaged manifest entry: ${actualEntry.path}`);
    if (actualEntry.role === "directory" || actualEntry.role === "interpreter") {
      assert.deepEqual(actualEntry, expectedEntry);
      continue;
    }
    const rel = actualEntry.path.slice(1);
    const packagedBytes = page.read(rel);
    const sourceBytes = fs.readFileSync(path.join(treeRoot, rel));
    const packagedSha = crypto.createHash("sha256").update(packagedBytes).digest("hex");
    assert.equal(actualEntry.size, packagedBytes.length, `manifest size mismatch: ${actualEntry.path}`);
    assert.equal(actualEntry.sha256, packagedSha, `manifest sha256 mismatch: ${actualEntry.path}`);
    if (packagedBytes.equals(sourceBytes)) {
      assert.deepEqual(actualEntry, expectedEntry);
      continue;
    }
    const verifier = transformed.get(actualEntry.path);
    assert(verifier, `packaged VFS bytes differ for ${actualEntry.path}`);
    const restActual = {...actualEntry, size: expectedEntry.size, sha256: expectedEntry.sha256};
    assert.deepEqual(restActual, expectedEntry);
    const os = require("node:os");
    const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "waste-pkg-verify-"));
    try {
      const tmpStaged = path.join(tmpDir, path.basename(rel));
      fs.writeFileSync(tmpStaged, packagedBytes);
      execFileSync("python3", [
        "-c",
        "import sys; sys.path.insert(0, sys.argv[1]); import stage_uncompress as su; " +
        "getattr(su, sys.argv[2])(open(sys.argv[3],'rb').read(), open(sys.argv[4],'rb').read())",
        path.join(root, "src/html-rt/tools"),
        verifier,
        tmpStaged,
        path.join(treeRoot, rel),
      ], {encoding: "utf8"});
    } finally {
      fs.rmSync(tmpDir, {recursive: true, force: true});
    }
  }
  return manifest;
}

module.exports = {readOfflinePackage, assertPackagedVfsMatchesTree};
