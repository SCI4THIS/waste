#!/usr/bin/env python3
"""Clang driver for the shared-v1 OpenJDK target and its configure link probes."""
from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
REPO = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(REPO / "src/aux/libc/tools"))
from shared_libc import Reader, check_imports, inspect, rewrite


def linked_tls_size(path):
    """Read LLD's immutable __tls_size; never infer TLS absence from source."""
    inspect(path)  # Apply the existing binary size/format bounds first.
    reader = Reader(path.read_bytes()[8:])
    imported_globals, values, selected = 0, [], None
    while reader.at < len(reader.data):
        kind = reader.byte()
        section = Reader(reader.take(reader.integer()))
        if kind not in (2, 6, 7):
            continue
        count = section.integer()
        if count > 1000000:
            raise ValueError("oversized DSO global metadata")
        for _ in range(count):
            if kind == 2:
                section.name(), section.name()
                imported = section.byte()
                if imported == 0:
                    section.integer()
                elif imported == 1:
                    section.byte(), section.limits()
                elif imported == 2:
                    section.limits()
                elif imported == 3:
                    section.take(2)
                    imported_globals += 1
                elif imported == 4:
                    section.byte(), section.integer()
                else:
                    raise ValueError("invalid DSO import kind")
            elif kind == 6:
                value_type, mutable, opcode = section.byte(), section.byte(), section.byte()
                value = None
                if opcode in (0x41, 0x42):
                    constant = section.integer()
                    if value_type == 0x7f and not mutable and opcode == 0x41:
                        value = constant & 0xffffffff
                elif opcode in (0x23, 0xd0, 0xd2):
                    section.integer()
                elif opcode in (0x43, 0x44):
                    section.take(4 if opcode == 0x43 else 8)
                else:
                    raise ValueError("unsupported DSO global initializer")
                if section.byte() != 0x0b:
                    raise ValueError("unsupported DSO extended global initializer")
                values.append(value)
            else:
                name, export_kind, index = section.name(), section.byte(), section.integer()
                if name == "__tls_size" and export_kind == 3:
                    selected = index
        if section.at != len(section.data):
            raise ValueError("trailing DSO global metadata")
    index = selected - imported_globals if selected is not None else -1
    if index < 0 or index >= len(values) or values[index] is None:
        raise ValueError("DSO has no immutable i32 TLS size")
    return values[index]


def main():
    config = json.loads(Path(sys.argv[1]).read_text())
    cxx = sys.argv[2] == "cxx"
    args = sys.argv[3:]
    # libc++'s C wrapper headers must precede the guest C headers they include_next.
    flags = (config["cxx_flags"] if cxx else []) + config["flags"]
    if cxx:
        # OpenJDK's C++ configure programs use the standard unmangled main ABI.
        # Keep the explicit guest headers, no builtins and no default libraries.
        flags = [flag for flag in flags if flag != "-ffreestanding"] + ["-fhosted"]
    compiler = config["cxx"] if cxx else config["cc"]
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(config["ld"]).is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    compile_only = any(arg in args for arg in
                       ["-c", "-S", "-E", "-M", "-MM", "-fsyntax-only"])
    sources = any(not arg.startswith("-") and
                  Path(arg).suffix in {".c", ".cc", ".cpp", ".cxx", ".o", ".a"}
                  for arg in args)
    link = sources and not compile_only
    linker_query = not sources and any(arg.startswith("-Wl,") for arg in args)
    if link or linker_query:
        flags += ["-fuse-ld=" + config["ld"]]
    shared = False
    if link:
        shared = any(arg in {"-shared", "--shared"} or
                     (arg.startswith("-Wl,") and
                      any(option in {"-shared", "--shared"} for option in arg[4:].split(",")))
                     for arg in args)
        if shared:
            if "dso_crt" not in config or "dso_link_flags" not in config:
                raise ValueError("compiler profile lacks DSO teardown support; regenerate the toolchain")
            flags += [*config["dso_link_flags"], config["dso_crt"]]
        else:
            flags += [*config["link_flags"], config["crt"]]
            if cxx:
                flags += [config["cxx_crt"]]
    result = subprocess.run([compiler, *flags, *args], env=env, check=False)
    if result.returncode or not link:
        return result.returncode
    output = Path("a.out")
    for i, arg in enumerate(args):
        if arg == "-o" and i + 1 < len(args):
            output = Path(args[i + 1])
        elif arg.startswith("-o") and len(arg) > 2:
            output = Path(arg[2:])
    if shared:
        try:
            if linked_tls_size(output) == 0:
                # Empty LLD TLS globals are synthetic. Exposing them would
                # enroll a needless module-local context in a running JVM.
                ordinary_flags = [flag for flag in flags if not flag.startswith((
                    "-Wl,--export-if-defined=__tls_", "-Wl,--export-if-defined=__wasm_init_tls"))]
                result = subprocess.run([compiler, *ordinary_flags, *args], env=env, check=False)
                if result.returncode:
                    output.unlink(missing_ok=True)
                    return result.returncode
        except (OSError, ValueError):
            output.unlink(missing_ok=True)
            raise
    provider = Path(config["provider"])
    try:
        rewrite(output, provider)
        check_imports([output], provider)
        allowed = config["runtime_imports"]
        for identity, signature in inspect(output)["imports"].items():
            if not identity.startswith("libc:") and allowed.get(identity) != signature:
                raise ValueError(f"unsupported target function import {identity}: {signature}")
    except (OSError, ValueError):
        output.unlink(missing_ok=True)
        raise
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError) as error:
        sys.exit(f"WASTE OpenJDK compiler: {error}")
