#!/usr/bin/env python3
"""Create a deterministic corresponding-source archive for the Java profile."""
from __future__ import annotations

import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile

from prepare import PACKAGE, REPO, sources


def digest(path: Path) -> str:
    value = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def output_path(path: Path) -> Path:
    path = path.resolve()
    build = (REPO / "build").resolve()
    if not path.is_relative_to(build) or path == build:
        raise ValueError("Java source-package output must be inside repository build/")
    return path


def copy_tree(source: Path, destination: Path) -> None:
    generated = shutil.ignore_patterns(".git", "__pycache__", "*.pyc", "*.wasm", "*.o", "*.a")

    def ignore(directory, names):
        omitted = generated(directory, names)
        # The installed corpus aliases are separate read-only dependencies,
        # not Java source inputs. Do not silently vendor their entire checkout.
        if Path(directory) == REPO / "src/vfs/root/test/wasm-spec":
            omitted.update(name for name in ("core", "custom") if name in names)
        return omitted

    shutil.copytree(source, destination, ignore=ignore)


def extract_revision(entry: dict, destination: Path) -> None:
    source = REPO / entry["path"]
    archive = subprocess.Popen(
        ["git", "-C", str(source), "archive", "--format=tar", entry["revision"]],
        stdout=subprocess.PIPE)
    assert archive.stdout is not None
    try:
        with tarfile.open(fileobj=archive.stdout, mode="r|") as source_tar:
            source_tar.extractall(destination, filter="data")
    finally:
        archive.stdout.close()
    if archive.wait() != 0:
        raise ValueError(f"could not archive pinned source {entry['path']}")


def add_tree(tar: tarfile.TarFile, root: Path, prefix: str) -> None:
    for path in sorted(root.rglob("*"), key=lambda item: item.relative_to(root).as_posix()):
        relative = path.relative_to(root).as_posix()
        name = f"{prefix}/{relative}"
        info = tar.gettarinfo(str(path), arcname=name)
        info.uid = info.gid = 0
        info.uname = info.gname = ""
        info.mtime = 0
        if info.isfile():
            with path.open("rb") as content:
                tar.addfile(info, content)
        else:
            tar.addfile(info)


def build_archive(output: Path) -> str:
    pins = sources()
    output = output_path(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="java-source-package-", dir=output.parent) as temporary:
        work = Path(temporary)
        root = work / "waste-java-corresponding-source"
        root.mkdir()
        for name in ("jdk21u", "libffi"):
            upstream = work / name
            upstream.mkdir()
            extract_revision(pins[name], upstream)
            upstream.rename(root / name)

        waste = root / "waste"
        (waste / "openjdk").mkdir(parents=True)
        copy_tree(PACKAGE / "zero/patches", waste / "openjdk/patches")
        copy_tree(PACKAGE / "zero/overlay", waste / "openjdk/overlay")
        for filename in ("build.py", "zero.mk"):
            path = PACKAGE / "zero" / filename
            if path.is_file():
                shutil.copy2(path, waste / "openjdk" / filename)
        copy_tree(PACKAGE / "ffi", waste / "libffi")
        shutil.copy2(PACKAGE / "sources.json", root / "sources.json")

        # Include the scripts which control the port build, their shared helpers,
        # the guest ABI/provider sources and the surrounding runtime sources.
        # A patch/overlay-only archive omits compiler.py and prepare.py, among
        # other required build inputs. Follow the Coreutils source-bundle layout.
        repository = waste / "repository"
        for relative in ("start.sh", ".gitmodules", "src/config.h", "src/aux",
                         "src/engine", "src/cli-rt", "src/html-rt",
                         "src/vfs/root/test", "src/vfs/usr/include",
                         "src/vfs/usr/lib/waste/cc/include",
                         "src/vfs/usr/share/licenses/clang"):
            source = REPO / relative
            destination = repository / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            if source.is_dir():
                copy_tree(source, destination)
            else:
                shutil.copy2(source, destination)
        llvm_libc = repository / "submodules/llvm-project/libc"
        for relative in ("hdr", "src/__support", "include/llvm-libc-macros",
                         "include/llvm-libc-types", "LICENSE.TXT"):
            source = REPO / "submodules/llvm-project/libc" / relative
            destination = llvm_libc / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            if source.is_dir():
                copy_tree(source, destination)
            else:
                shutil.copy2(source, destination)
        llvm = repository / "submodules/llvm-project"
        for relative in ("cmake", "runtimes", "libcxx", "libcxxabi",
                         "llvm/cmake", "compiler-rt/lib/builtins",
                         "compiler-rt/include", "compiler-rt/LICENSE.TXT"):
            source = REPO / "submodules/llvm-project" / relative
            destination = llvm / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            if source.is_dir():
                copy_tree(source, destination)
            else:
                shutil.copy2(source, destination)

        authored = []
        for path in sorted(waste.rglob("*")):
            if path.is_file():
                authored.append({"path": path.relative_to(root).as_posix(), "sha256": digest(path)})
        manifest = {
            "format": 1,
            "profile": "OpenJDK Zero 21, wasm32-unknown-waste, shared-v1 libc",
            "upstream": {name: {"url": entry["url"], "revision": entry["revision"]}
                         for name, entry in pins.items() if name in {"jdk21u", "libffi"}},
            "llvm_libc_support_revision": subprocess.check_output(
                ["git", "-C", str(REPO / "submodules/llvm-project"), "rev-parse", "HEAD"],
                text=True).strip(),
            "repository_inputs": authored,
            "notes": [
                "Upstream trees are exact git-archive snapshots of the pinned revisions.",
                "waste/openjdk/patches and overlay contain the complete WASTE-owned OpenJDK adaptation.",
                "waste/libffi contains the WASTE backend and staging rules used for this profile.",
                "waste/repository contains the port build controls, shared helpers, ABI/provider/runtime sources and LLVM libc support used by guest math.",
                "LLVM libc++/libc++abi sources/build controls and compiler-rt builtins are included for the linked target C++ runtime.",
                "The host compiler/toolchain and generated build outputs are not part of this source archive.",
            ],
        }
        (root / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        (root / "README.md").write_text(
            "# WASTE Java corresponding source\n\n"
            "This archive contains the pinned OpenJDK and libffi source trees used by the WASTE Java profile, "
            "plus the repository-owned patches, overlays and libffi backend. Each upstream tree is taken from "
            "the revision recorded in `manifest.json`; upstream license and notice files remain in place.\n\n"
            "The port build scripts, shared helpers, guest ABI/libc and engine/runtime sources are included under "
            "waste/repository, with LLVM libc math support, libc++/libc++abi and compiler-rt builtins sources/licenses. "
            "The host compiler/toolchain, Java runtime image and generated objects are not included. "
            "Use the repository layout and pinned dependency revisions recorded in the manifests; "
            "jdk21u and libffi are the complete upstream source snapshots at the archive root.\n")

        temporary_archive = output.with_name(output.name + ".tmp")
        try:
            with temporary_archive.open("wb") as raw:
                with gzip.GzipFile(filename="", mode="wb", fileobj=raw, compresslevel=9, mtime=0) as compressed:
                    with tarfile.open(fileobj=compressed, mode="w|", format=tarfile.PAX_FORMAT) as tar:
                        add_tree(tar, root, root.name)
            os.replace(temporary_archive, output)
        finally:
            temporary_archive.unlink(missing_ok=True)
    return digest(output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--check-reproducible", action="store_true")
    args = parser.parse_args()
    try:
        output = output_path(args.output)
        checksum = build_archive(output)
        if args.check_reproducible:
            with tempfile.TemporaryDirectory(prefix="java-source-repro-", dir=output.parent) as temporary:
                second = Path(temporary) / output.name
                second_hash = build_archive(second)
                if checksum != second_hash or output.read_bytes() != second.read_bytes():
                    raise ValueError("corresponding-source archive is not reproducible")
        output.with_suffix(output.suffix + ".sha256").write_text(f"{checksum}  {output.name}\n")
        print(f"Java corresponding-source archive: {output} ({output.stat().st_size} bytes)")
        print(f"SHA-256: {checksum}")
        if args.check_reproducible:
            print("Reproducibility check passed: two independent archives are byte-identical")
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"java source package: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
