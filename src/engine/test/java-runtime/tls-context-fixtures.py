#!/usr/bin/env python3
"""Compile the private TLS ownership inputs for both C runtime probes."""
from __future__ import annotations

import argparse
import fcntl
import os
from pathlib import Path
import subprocess

REPO = Path(__file__).resolve().parents[4]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(REPO / "build"):
        parser.error("TLS fixture output must stay beneath repository build/")
    output.parent.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    source = REPO / "src/vfs/root/test/system/java-runtime/tls-context.c"
    with (output.parent / ".tls-fixtures.lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        header = ["/* Generated compiler fixtures; edit the canonical C input. */"]
        for profile, language in [("c", ["-std=c11"]),
                                  ("cxx", ["-x", "c++", "-std=c++17", "-fno-exceptions", "-fno-rtti"])]:
            obj = output.parent / (profile + ".o")
            binary = output.parent / (profile + ".wasm")
            commands = [
                [args.cc, "--target=wasm32", "-O2", "-Wall", "-Wextra", "-Werror",
                 "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC",
                 "-nostdinc", "-nostdlib", "-matomics", "-mbulk-memory", "-ftls-model=local-exec",
                 *language, "-c", str(source), "-o", str(obj)],
                [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table",
                 "--max-memory=4294967296", "--export=__tls_base", "--export=__tls_size",
                 "--export=__tls_align", "--export=__wasm_init_tls", "--export=java_tls_work",
                 "--export=java_tls_calls", str(obj), "-o", str(binary)],
            ]
            for index, command in enumerate(commands):
                result = subprocess.run(command, env=env, text=True, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, check=False)
                (output.parent / f"{profile}-{index}.log").write_text(result.stdout)
                if result.returncode:
                    parser.exit(1, result.stdout)
            data = binary.read_bytes()
            header.append(f"static const unsigned char tls_context_{profile}[] = {{")
            for at in range(0, len(data), 16):
                header.append("    " + ", ".join(str(byte) for byte in data[at:at + 16]) + ",")
            header.append("};")
        temporary = output.with_suffix(".tmp")
        temporary.write_text("\n".join(header) + "\n")
        temporary.replace(output)


if __name__ == "__main__":
    main()
