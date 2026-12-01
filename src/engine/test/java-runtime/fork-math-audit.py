#!/usr/bin/env python3
"""Audit LLVM math's emitted static state using the production compile flags."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shlex
import subprocess
import sys

REPO = Path(__file__).resolve().parents[4]
SOURCE = REPO / "src/aux/libc/llvm-math/math.cpp"
SYMBOL = "@_ZZN15waste_llvm_libc6fputil7generic15quick_get_roundEvE1x"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must remain under repository build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "math-audit.json").unlink(missing_ok=True)
    discovery = subprocess.run(["make", "-n", "--no-print-directory", "-C", str(REPO / "src/aux"),
        "LIBC_PROFILE=shared-v1", "--assume-new=" + str(SOURCE), "libc"],
        cwd=REPO, capture_output=True, text=True, check=True)
    commands = [shlex.split(line) for line in discovery.stdout.replace("\\\n", " ").splitlines()
                if str(SOURCE) in line and " -c " in line]
    if len(commands) != 1:
        raise ValueError("expected one production math compilation; review Make output")
    production = commands[0]
    required = {"-DLIBC_ERRNO_MODE=6", "-DLIBC_MATH_HAS_NO_EXCEPT", "-DLIBC_MATH_HAS_ERRNO",
                "-DLIBC_MATH_HAS_SKIP_ACCURATE_PASS", "-DWASTE_SHARED_MEMORY_V1", "--target=wasm32"}
    if not required.issubset(production):
        raise ValueError("math profile changed; review fork and errno contracts")
    command = [item for item in production if item not in {"-MMD", "-MP", "-c"}]
    command[command.index("-o") + 1] = str(build / "math.ll")
    command += ["-S", "-emit-llvm"]
    result = subprocess.run(command, cwd=REPO, capture_output=True, text=True)
    (build / "math-compile.log").write_text(result.stdout + result.stderr)
    if result.returncode:
        raise ValueError("math IR compilation failed; see math-compile.log")
    lines = (build / "math.ll").read_text().splitlines()
    writable = [line for line in lines if re.match(r"^@.* = .*\bglobal\b", line)]
    if len(writable) != 1 or not writable[0].startswith(SYMBOL + " = "):
        raise ValueError("new writable math static state requires an ownership audit")
    uses = [line.strip() for line in lines if SYMBOL in line and not line.startswith(SYMBOL + " = ")]
    if not uses or any(not re.fullmatch(r"%\d+ = load volatile float, ptr " + re.escape(SYMBOL) +
                                      r", align 4(?:, !tbaa !\d+)?", line) for line in uses):
        raise ValueError("rounding probe gained a write or escaped address; review fork ownership")
    external = [line for line in lines if line.startswith("declare ") and "@llvm." not in line]
    if len(external) != 1 or "@__errno_location()" not in external[0]:
        raise ValueError("new external math facilities require an ownership audit")
    if any("@llvm.global_ctors" in line for line in lines):
        raise ValueError("math gained dynamic initialization; review admission")
    paths = [SOURCE, REPO / "src/aux/libc/llvm-math/llvm-math.mk", Path(__file__)]
    staged = REPO / "build/aux/libc/shared-v1/llvm-math/source"
    paths += [staged / name for name in ["src/__support/FPUtil/rounding_mode.h", "src/__support/libc_errno.h"]]
    report = {"scope": "production shared-v1 LLVM math static-state discovery and writer audit",
        "production_command": production, "audit_command": command,
        "writable_statics": writable, "static_uses": uses,
        "immutable_statics": sum(bool(re.match(r"^@.* = .*\bconstant\b", line)) for line in lines),
        "external_declarations": external,
        "rule": "the only writable static is initialized data, read-only in every library use; errno is caller TLS",
        "sources": {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths},
        "ir_sha256": hashlib.sha256((build / "math.ll").read_bytes()).hexdigest()}
    (build / "math-audit.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"LLVM math fork audit: {report['immutable_statics']} constants, one read-only-in-use static, TLS errno")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"fork math audit: {error}")
