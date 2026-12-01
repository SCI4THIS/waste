#!/usr/bin/env python3
"""Audit Java port inputs or stage pinned sources without changing submodules."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile

REPO = Path(__file__).resolve().parents[3]
PACKAGE = Path(__file__).resolve().parent


def run(args, **kwargs):
    return subprocess.check_output(args, text=True, **kwargs).strip()


def output_path(path):
    path = path.resolve()
    if not path.is_relative_to(REPO / "build") or path == REPO / "build":
        raise ValueError("Java outputs must be a subdirectory of repository build/")
    return path


def sources():
    result = json.loads((PACKAGE / "sources.json").read_text())["sources"]
    for name, entry in result.items():
        checkout = REPO / entry["path"]
        actual = run(["git", "-C", str(checkout), "rev-parse", "HEAD"])
        if actual != entry["revision"]:
            raise ValueError(f"{name}: expected {entry['revision']}, found {actual}; "
                             "review and update src/aux/java/sources.json")
        if run(["git", "-C", str(checkout), "status", "--porcelain",
                "--untracked-files=normal"]):
            raise ValueError(f"{name}: dependency checkout is not clean")
    return result


def tool(name, executable=None):
    executable = executable or shutil.which(name)
    if not executable:
        return {"available": False, "reason": "not found on PATH"}
    if not Path(executable).is_absolute():
        executable = shutil.which(executable)
    if not executable or not Path(executable).is_file():
        return {"available": False, "path": str(executable) if executable else None,
                "reason": "executable not found"}
    executable = str(Path(executable).absolute())
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(executable).is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    version_arg = "-version" if name in {"java", "javac"} else "--version"
    completed = subprocess.run([executable, version_arg], env=env,
                               text=True, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, check=False)
    return {"available": completed.returncode == 0, "path": executable,
            "version": completed.stdout.strip(), "status": completed.returncode}


def boot_tools(boot_jdk):
    # Some distributions point `java` at a runtime-only installation while
    # `javac` and `jlink` point at the full JDK. Prefer javac to discover the
    # JDK home, then inspect all tools from that one installation.
    if boot_jdk is None:
        javac = shutil.which("javac")
        if javac:
            boot_jdk = Path(javac).resolve().parent.parent
    if boot_jdk is not None:
        boot_jdk = boot_jdk.expanduser().resolve()
    tools = {name: tool(name, boot_jdk / "bin" / name if boot_jdk else None)
             for name in ["java", "javac", "jlink"]}
    return boot_jdk, tools


def audit(build, cc, ld, boot_jdk):
    pinned = sources()
    jdk = REPO / pinned["jdk21u"]["path"]
    versions = (jdk / "make/conf/version-numbers.conf").read_text()
    acceptable = re.search(r'^DEFAULT_ACCEPTABLE_BOOT_VERSIONS="([^"]+)"',
                           versions, re.M)[1].split()
    tools = {"clang": tool("clang", cc), "clang++": tool("clang++"),
             "wasm-ld": tool("wasm-ld", ld)}
    for name in ["make", "autoconf", "bison", "flex", "python3", "llvm-ar", "llvm-ranlib"]:
        tools[name] = tool(name)
    boot_jdk, selected_tools = boot_tools(boot_jdk)
    tools.update(selected_tools)
    java_version = re.search(r'version "(\d+)', tools["java"].get("version", ""))
    javac_version = re.search(r'javac (\d+)', tools["javac"].get("version", ""))
    boot_ready = bool(java_version and javac_version and
                      java_version[1] == javac_version[1] and
                      java_version[1] in acceptable and
                      all(tools[name]["available"] for name in ["java", "javac", "jlink"]))
    vfs = REPO / "src/vfs"
    files = [p for p in vfs.rglob("*") if p.is_file() and not p.is_symlink()]
    config = (REPO / "src/config.h").read_text()
    limits = {name: value.strip() for name, value in re.findall(
        r'^#define ((?:VFS_|WASM_MAX_|WAST_MAX_(?:DATA|ELEM)_|NATIVE_(?:EXEC_BYTES|CALLBACK_PIN)|'
        r'HTML_RUNTIME_MAX_MEMORY|GUEST_TEST_MAX_MEMORY)[A-Z_0-9]*) (.+)$', config, re.M)}
    bundled = {
        "zlib": "src/java.base/share/native/libzip/zlib",
        "freetype": "src/java.desktop/share/native/libfreetype",
        "harfbuzz": "src/java.desktop/share/native/libharfbuzz",
        "libpng": "src/java.desktop/share/native/libsplashscreen/libpng",
        "libjpeg": "src/java.desktop/share/native/libjavajpeg",
        "lcms": "src/java.desktop/share/native/liblcms",
    }
    launcher = build / "zero/config/jdk/bin/java.wasm"
    image = build / "zero/config/images/jdk/lib/modules"
    installed_launcher = vfs / "usr/bin/java"
    installed_image = vfs / "usr/lib/jvm/waste-openjdk-21/lib/modules"
    runtime_built = launcher.is_file() and image.is_file()
    runtime_installed = installed_launcher.is_file() and installed_image.is_file()
    remaining = []
    if not runtime_built:
        remaining.append("Matching target Java launcher and runtime image")
    if not runtime_installed:
        remaining.append("Install the Java launcher and matching runtime image")
    remaining.append("Java thread/GC/safepoint, browser and PlantUML acceptance")
    report = {"format": 1, "phase": "source-and-toolchain-audit",
              "sources": pinned, "tools": tools,
              "boot_jdk": {"acceptable_majors": acceptable, "ready": boot_ready,
                           "home": str(boot_jdk) if boot_jdk else None},
              "vfs": {"regular_files": len(files),
                      "regular_file_bytes": sum(p.stat().st_size for p in files),
                      "note": "Source-tree footprint; excludes generated transport and runtime allocations."},
              "configured_limits": limits,
              "bundled_libraries": {name: {"path": path, "present": (jdk / path).is_dir()}
                                    for name, path in bundled.items()},
              "jvm_build_ready": runtime_built,
              "runtime_image": {"built": runtime_built,
                                "launcher_bytes": launcher.stat().st_size if launcher.is_file() else None,
                                "module_image_bytes": image.stat().st_size if image.is_file() else None,
                                "installed": runtime_installed},
              "remaining": remaining}
    if not boot_ready:
        report["remaining"].append("Host boot JDK 20 or 21 (21 recommended)")
    build.mkdir(parents=True, exist_ok=True)
    (build / "audit.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Source pins verified; report: {build / 'audit.json'}")
    print(f"Host boot JDK: {'ready' if boot_ready else 'missing or incompatible'}")
    if boot_jdk:
        print(f"Host JDK home: {boot_jdk}")
    if not boot_ready:
        for name in ["java", "javac", "jlink"]:
            if not tools[name]["available"]:
                detail = tools[name].get("version") or tools[name].get("reason", "not found")
                path = tools[name].get("path")
                print(f"  {name}: {path + ': ' if path else ''}{detail}")
            else:
                print(f"  {name}: {tools[name]['path']} ({tools[name]['version'].splitlines()[0]})")
        if java_version and javac_version and (
                java_version[1] != javac_version[1] or java_version[1] not in acceptable):
            print(f"  java/javac must select the same supported major: {', '.join(acceptable)}")
    print(f"VFS regular files: {len(files)}, bytes: {report['vfs']['regular_file_bytes']}")
    print(f"Target Java runtime: {'installed' if runtime_installed else 'built' if runtime_built else 'not built'}")
    return report


def stage_one(entry, destination):
    marker = destination / ".waste-source-revision"
    if destination.exists():
        if marker.is_file() and marker.read_text().strip() == entry["revision"]:
            print(f"Unchanged: {destination}")
            return
        raise ValueError(f"{destination}: existing staging has another revision; "
                         "select a fresh build directory")
    destination.parent.mkdir(parents=True, exist_ok=True)
    temporary = Path(tempfile.mkdtemp(prefix=".java-source-", dir=destination.parent))
    try:
        # Stream a tracked snapshot: no checkout generators and no dependency .git.
        with tempfile.TemporaryFile() as archive:
            subprocess.run(["git", "-C", str(REPO / entry["path"]), "archive",
                            "--format=tar", entry["revision"]], stdout=archive, check=True)
            archive.seek(0)
            with tarfile.open(fileobj=archive, mode="r|") as tar:
                tar.extractall(temporary, filter="data")
        (temporary / ".waste-source-revision").write_text(entry["revision"] + "\n")
        temporary.rename(destination)
    finally:
        if temporary.exists():
            shutil.rmtree(temporary)
    print(f"Staged: {destination}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["audit", "stage"])
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/java")
    parser.add_argument("--cc", default=shutil.which("clang"))
    parser.add_argument("--ld", default=shutil.which("wasm-ld") or
                        str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    parser.add_argument("--boot-jdk", type=Path,
                        default=os.environ.get("WASTE_JAVA_BOOT_JDK"))
    args = parser.parse_args()
    try:
        build = output_path(args.build_dir)
        if args.action == "audit":
            audit(build, args.cc, args.ld, args.boot_jdk)
        else:
            pinned = sources()
            stage_one(pinned["jdk21u"], build / "source")
            stage_one(pinned["libffi"], build / "dependencies/libffi/source")
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"java {args.action}: {error}\n")


if __name__ == "__main__":
    main()
