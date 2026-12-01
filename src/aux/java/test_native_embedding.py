#!/usr/bin/env python3
"""Run the real JVM fault/reuse gate in one native public-API host process."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import subprocess

REPO = Path(__file__).resolve().parents[3]


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--package", type=Path, required=True)
    parser.add_argument("--class-file", type=Path, required=True)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        raise ValueError("Native Java test outputs must be below repository build/")
    package = args.package.resolve(strict=True)
    manifest = json.loads((package / "manifest.json").read_text())
    rows: list[tuple[str, Path, int]] = []
    for entry in manifest["resources"]:
        source = (package / entry["path"]).resolve(strict=True)
        if not source.is_relative_to(package) or digest(source) != entry["sha256"]:
            raise ValueError(f"Unverified package resource: {entry['guestPath']}")
        rows.append((entry["guestPath"], source, entry["mode"]))
    rows += [("/tmp/JavaExternalJniFaultProbe.class", args.class_file.resolve(strict=True), 0o644),
             ("/tmp/java-external-jni-fault.so.wasm", args.library.resolve(strict=True), 0o644)]
    if len(rows) > 512 or sum(path.stat().st_size for _, path, _ in rows) > 128 * 1024 * 1024:
        raise ValueError("Native Java asset set exceeds the declared gate limits")
    if any(any(c in guest + str(path) for c in "\t\n\r") for guest, path, _ in rows):
        raise ValueError("Native Java asset paths cannot contain TSV separators")
    build.mkdir(parents=True, exist_ok=True)
    assets = build / "assets.tsv"
    assets.write_text("".join(f"{guest}\t{path}\t{mode:o}\n" for guest, path, mode in rows))
    runner = args.runner.resolve(strict=True)
    subprocess.run([str(runner), str(assets)], cwd=REPO, check=True)
    receipt = {"format": 1, "same_host_process": True, "fault_modes": [4, 10],
               "recovery_sessions": 2, "runner": str(runner), "runner_sha256": digest(runner),
               "manifest_sha256": digest(package / "manifest.json"),
               "class_sha256": digest(args.class_file), "library_sha256": digest(args.library),
               "resources": {guest: digest(path) for guest, path, _ in rows}}
    (build / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")


if __name__ == "__main__":
    main()
