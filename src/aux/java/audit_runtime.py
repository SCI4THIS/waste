#!/usr/bin/env python3
"""Audit the installed Java package, Wasm import closure and selected resources."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
from collections import Counter

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO / "src/html-rt/tools"))
from wasm_signatures import inspect
sys.path.insert(0, str(Path(__file__).resolve().parent / "zero"))
from build import waste_java_exports


def files(root: Path) -> dict[str, Path]:
    result = {}
    for path in root.rglob("*"):
        if path.is_symlink():
            raise ValueError(f"unexpected symlink in Java package: {path}")
        if path.is_file():
            result[path.relative_to(root).as_posix()] = path
    return result


def digest(path: Path) -> str:
    hasher = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            hasher.update(block)
    return hasher.hexdigest()


def audit(package: Path, root: Path, config: Path, build: Path) -> dict:
    package, root, config, build = (path.resolve(strict=True)
                                    for path in (package, root, config, build))
    if not package.is_relative_to((REPO / "build").resolve()):
        raise ValueError("Java package input must be inside repository build/")
    if not build.is_relative_to((REPO / "build").resolve()):
        raise ValueError("Java audit output must be inside repository build/")

    expected_files = files(package)
    actual_files = {}
    for relative_root in ("usr/bin/java", "usr/bin/javac",
                          "usr/share/waste/java-profile.json",
                          "usr/lib/jvm/waste-openjdk-21"):
        entry = root / relative_root
        if entry.is_symlink():
            raise ValueError(f"unexpected symlink in installed Java package: {entry}")
        if entry.is_file():
            actual_files[entry.relative_to(root).as_posix()] = entry
        elif entry.is_dir():
            for path in entry.rglob("*"):
                if path.is_symlink():
                    raise ValueError(f"unexpected symlink in installed Java package: {path}")
                if path.is_file():
                    actual_files[path.relative_to(root).as_posix()] = path
    missing, changed = [], []
    for relative, expected in sorted(expected_files.items()):
        installed = root / relative
        if installed.is_symlink() or not installed.is_file():
            missing.append(relative)
        elif (expected.stat().st_mode & 0o777) != (installed.stat().st_mode & 0o777) or \
                digest(expected) != digest(installed):
            changed.append(relative)
    if missing or changed:
        raise ValueError(f"installed package mismatch: missing={missing[:12]}, "
                         f"changed={changed[:12]}")

    owned_roots = ["usr/bin/java", "usr/bin/javac", "usr/share/waste/java-profile.json",
                   "usr/lib/jvm/waste-openjdk-21"]
    expected_owned = {relative for relative in expected_files
                      if any(relative == name or relative.startswith(name + "/")
                             for name in owned_roots)}
    actual_owned = {relative for relative in actual_files
                    if any(relative == name or relative.startswith(name + "/")
                           for name in owned_roots)}
    if expected_owned != actual_owned:
        raise ValueError("installed Java component inventory differs: "
                         f"extra={sorted(actual_owned - expected_owned)[:12]}, "
                         f"missing={sorted(expected_owned - actual_owned)[:12]}")

    compiler = json.loads(config.read_text())
    provider = Path(compiler["provider"]).resolve(strict=True)
    installed_provider = root / "usr/lib/waste/shared-v1/libc.so.wasm"
    if not installed_provider.is_file() or digest(provider) != digest(installed_provider):
        raise ValueError("compiled Java provider does not match installed shared-v1 libc")

    launcher = root / "usr/bin/java"
    executable = inspect(launcher)
    libc = inspect(installed_provider)
    missing_libc, bad_libc = [], []
    runtime_imports = compiler["runtime_imports"]
    missing_runtime, bad_runtime = [], []
    for identity, signature in sorted(executable["imports"].items()):
        if identity.startswith("libc:"):
            name = identity.split(":", 1)[1]
            supplied = libc["exports"].get(name)
            if supplied is None:
                missing_libc.append(identity)
            elif supplied != signature:
                bad_libc.append(identity)
        else:
            supplied = runtime_imports.get(identity)
            if supplied is None:
                missing_runtime.append(identity)
            elif supplied != signature:
                bad_runtime.append(identity)
    if missing_libc or bad_libc or missing_runtime or bad_runtime:
        raise ValueError("Java Wasm import closure failed: "
                         f"libc missing={missing_libc[:12]} mismatch={bad_libc[:12]}; "
                         f"runtime missing={missing_runtime[:12]} mismatch={bad_runtime[:12]}")

    required_exports = {item.removeprefix("--export=") for item in
                        waste_java_exports(config.parent.parent / "config").split()[1::2]}
    missing_exports = sorted(required_exports - set(executable["exports"]))
    if missing_exports:
        raise ValueError(f"static JDK exports are missing from launcher: {missing_exports[:20]}")

    font_config = root / "usr/lib/jvm/waste-openjdk-21/lib/fontconfig.Linux.properties"
    if not font_config.is_file():
        raise ValueError("installed Linux AWT font configuration is missing")
    font_config_text = font_config.read_text()
    if "allfonts.symbols=Noto Sans Symbols 2" not in font_config_text or \
            "sequence.fallback=symbols" not in font_config_text:
        raise ValueError("installed Java font configuration omits the symbols fallback sequence")
    font_paths = sorted(set(re.findall(r"^filename\.[^=]+=([^\s]+)$",
                                       font_config_text, re.M)))
    missing_fonts = [path for path in font_paths if not (root / path.lstrip("/")).is_file()]
    font_license = root / "usr/share/fonts/waste/OFL.txt"
    if missing_fonts or not font_license.is_file():
        raise ValueError(f"installed Java font resources are incomplete: fonts={missing_fonts}, "
                         f"OFL={font_license.is_file()}")

    required_runtime = [
        "usr/bin/java", "usr/lib/jvm/waste-openjdk-21/bin/java.wasm",
        "usr/lib/jvm/waste-openjdk-21/lib/modules",
        "usr/lib/jvm/waste-openjdk-21/lib/jrt-fs.jar",
        "usr/lib/jvm/waste-openjdk-21/conf/security/java.security",
        "usr/lib/jvm/waste-openjdk-21/lib/security/cacerts",
        "usr/lib/jvm/waste-openjdk-21/lib/tzdb.dat",
    ]
    release_file = root / "usr/lib/jvm/waste-openjdk-21/release"
    if release_file.is_file() and "jdk.compiler" in release_file.read_text():
        required_runtime.extend(["usr/bin/javac", "usr/lib/jvm/waste-openjdk-21/lib/ct.sym"])
    absent = [path for path in required_runtime if not (root / path).is_file()]
    if absent:
        raise ValueError(f"required Java runtime resources are missing: {absent}")

    byte_count = sum(path.stat().st_size for path in expected_files.values())
    return {
        "format": 1,
        "installed_package": {"files": len(expected_files), "bytes": byte_count,
                              "matching_files": len(expected_files)},
        "launcher": {"bytes": launcher.stat().st_size,
                     "imports": len(executable["imports"]),
                     "exports": len(executable["exports"]),
                     "imports_by_namespace": dict(Counter(key.split(":", 1)[0]
                                                           for key in executable["imports"]))},
        "providers": {"libc_imports_resolved": sum(
                          key.startswith("libc:") for key in executable["imports"]),
                      "runtime_imports_resolved": sum(
                          not key.startswith("libc:") for key in executable["imports"]),
                      "static_jdk_exports_required": len(required_exports),
                      "static_jdk_exports_present": len(required_exports - set(missing_exports))},
        "resources": {"required_runtime_files": len(required_runtime),
                      "font_files": len(font_paths), "font_license": str(font_license)},
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path,
                        default=REPO / "build/aux/java/runtime-package")
    parser.add_argument("--vfs-root", type=Path, default=REPO / "src/vfs")
    parser.add_argument("--compiler-config", type=Path,
                        default=REPO / "build/aux/java/zero/toolchain/compiler.json")
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/java")
    args = parser.parse_args()
    try:
        report = audit(args.package, args.vfs_root, args.compiler_config, args.build_dir)
        args.build_dir.mkdir(parents=True, exist_ok=True)
        output = args.build_dir / "runtime-audit.json"
        output.write_text(json.dumps(report, indent=2) + "\n")
        print(f"Java runtime closure passed: {report['installed_package']['files']} files, "
              f"{report['launcher']['imports']} imports resolved, "
              f"{report['providers']['static_jdk_exports_present']} static JDK exports; "
              f"report: {output}")
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, f"Java runtime audit failed: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
