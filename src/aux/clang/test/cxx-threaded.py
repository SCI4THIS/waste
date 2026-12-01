#!/usr/bin/env python3
"""Build and run a guest acceptance probe against the threaded C++ archives."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time

REPO = Path(__file__).resolve().parents[4]
SDK = REPO / "src/vfs"
INPUT = SDK / "root/test/system/java-runtime/cxx-threaded.cpp"
WAST = SDK / "root/test/system/java-runtime/cxx-threaded-runtime.wast"
sysroot = REPO / "build/aux/clang"
THREAD_BUILD = sysroot / "cxx-threaded"
sys.path.insert(0, str(REPO / "src/aux/libc/tools"))
from shared_libc import check_imports, rewrite


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--ld", type=Path,
                        default=REPO / "build/engine/toolchain/usr/bin/wasm-ld")
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--run", action="store_true")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("C++ probe outputs must stay beneath repository build/")
    build.mkdir(parents=True, exist_ok=True)
    for required in [THREAD_BUILD / "lib/libc++.a", THREAD_BUILD / "lib/libc++abi.a",
                     THREAD_BUILD / "include/c++/v1/__config_site",
                     SDK / "lib/waste/shared-v1/libc.so.wasm"]:
        if not required.is_file():
            parser.error(f"missing threaded C++ input: {required}")
    env = os.environ.copy()
    if args.ld.resolve().is_relative_to(REPO / "build/engine/toolchain/usr"):
        library_dir = REPO / "build/engine/toolchain/usr/lib"
        env["LD_LIBRARY_PATH"] = str(library_dir) + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    commands = []

    def run(label: str, argv: list[object], *, input_text: str | None = None,
            required: bool = True) -> subprocess.CompletedProcess[str]:
        result = subprocess.run([str(value) for value in argv], cwd=REPO, env=env,
                                input=input_text, text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, check=False)
        (build / f"{label}.log").write_text(result.stdout)
        commands.append({"name": label, "argv": [str(value) for value in argv],
                         "status": result.returncode, "log": f"{label}.log"})
        if required and result.returncode:
            raise RuntimeError(f"{label} failed: {result.stdout}")
        return result

    profile_flags = ["--target=wasm32-unknown-unknown", "-O2", "-std=c++17",
                     "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-builtin",
                     "-fPIC", "-fno-exceptions", "-fno-rtti", "-nostdinc", "-nostdlib",
                     "-matomics", "-mbulk-memory", "-ftls-model=local-exec",
                     "-DWASTE_SHARED_MEMORY_V1", "-isystem",
                     THREAD_BUILD / "include/c++/v1", "-isystem",
                     sysroot / "source/libunwind/include", "-isystem",
                     SDK / "usr/include", "-isystem", SDK / "usr/lib/waste/cc/include"]
    run("compile", [args.cxx, *profile_flags, "-c", INPUT, "-o", build / "cxx-threaded.o"])
    crt_flags = ["--target=wasm32-unknown-unknown", "-O2", "-std=c11", "-ffreestanding",
                 "-fno-builtin", "-fPIC", "-nostdinc", "-nostdlib", "-matomics",
                 "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1",
                 "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-isystem",
                 SDK / "usr/include", "-isystem", SDK / "usr/lib/waste/cc/include"]
    run("crt-compile", [args.cc, *crt_flags, "-c", REPO / "src/aux/libc/waste-crt.c",
                        "-o", build / "shared-crt.o"])
    raw = build / "cxx-threaded.raw.wasm"
    run("link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                  "--experimental-pic", "--unresolved-symbols=import-dynamic",
                  "--shared-memory", "--max-memory=4294967296", "--export=_start",
                  "--export=main", "--export=__heap_base", "--export=__data_end",
                  "--export=__stack_pointer", "--export=__tls_base", "--export=__tls_size",
                  "--export=__tls_align", "--export=__wasm_init_tls", "--global-base=327680",
                  "--table-base=1024", build / "cxx-threaded.o", build / "shared-crt.o",
                  THREAD_BUILD / "lib/libc++.a", THREAD_BUILD / "lib/libc++abi.a",
                  "-o", raw])
    executable = build / "cxx-threaded.wasm"
    provider = SDK / "lib/waste/shared-v1/libc.so.wasm"
    rewrite(raw, provider, executable)
    check_imports([executable], provider)

    scenario = {
        "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 9,
        "exitStatus": 0,
        "files": [
            {"path": "/tmp/java-cxx-threaded.wasm", "mode": 493,
             "source": str(executable)},
            {"path": "/tmp/java-cxx-threaded.wast", "mode": 420, "source": str(WAST)},
        ],
        "events": [{"after": "# ", "text":
            "/tmp/java-cxx-threaded.wasm > /tmp/java-cxx-threaded.bin; "
            "printf '%s\\n' \"$?\" > /tmp/java-cxx-threaded-status.txt; "
            "/bin/wast --verbose /tmp/java-cxx-threaded.wast; exit \"$?\"\n"}],
    }
    browser_json = build / "cxx-threaded-browser.json"
    browser_json.write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"format": 1, "profile": "threaded-shared-v1-libc++-libc++abi",
              "commands": commands, "executable": str(executable),
              "browser_scenario": str(browser_json)}
    if args.run:
        results = build / f"native-results-{time.time_ns()}.json"
        command_text = scenario["events"][0]["text"]
        staged = ["--vfs-root", SDK, "--timeout-ms", "120000", "--result-file", results]
        for file in scenario["files"]:
            staged.extend(["--stage-file", file["path"], format(file["mode"], "o"), file["source"]])
        run("native", [args.runner, *staged, SDK / "usr/bin/bash", "--norc"],
            input_text=command_text)
        outcome = json.loads(results.read_text())
        if outcome.get("exitStatus") != 0 or outcome.get("passed") != 8 or outcome.get("total") != 8:
            raise RuntimeError(f"C++ threaded native gate did not pass: {outcome}")
        report["native_results"] = str(results)
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Threaded C++ probe built: {executable}")
    if args.run:
        print("Threaded libc++/libc++abi gate passed natively: 8 canonical checks")
    print(f"Offline browser scenario: {browser_json}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        raise SystemExit(str(error))
