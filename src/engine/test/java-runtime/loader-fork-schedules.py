#!/usr/bin/env python3
"""Build and run compiled loader-hook/atfork refusal and retry schedules."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[4]
SDK = REPO / "src/vfs"
LIBC = REPO / "src/aux/libc"
INPUTS = SDK / "root/test/system/java-runtime"
sys.dont_write_bytecode = True
sys.path.insert(0, str(LIBC / "tools"))
from shared_libc import rewrite, check_imports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--previous-runner", type=Path)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must remain under repository build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "report.json").unlink(missing_ok=True)
    environment = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):
        environment["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + environment["LD_LIBRARY_PATH"] if environment.get("LD_LIBRARY_PATH") else "")

    def run(label, argv, required=True, **kwargs):
        result = subprocess.run([str(item) for item in argv], cwd=REPO, env=environment,
                                capture_output=True, text=True, **kwargs)
        (build / (label + ".log")).write_text(result.stdout + result.stderr)
        if required and result.returncode:
            raise ValueError(f"{label}: {result.stdout}{result.stderr}")
        return result

    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib",
             "-isystem", SDK / "usr/include", "-isystem", SDK / "usr/lib/waste/cc/include",
             "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1"]
    for name in ["loader-fork", "loader-fork-dso"]:
        run(name + "-compile", [args.cc, *flags, "-c", INPUTS / (name + ".c"), "-o", build / (name + ".o")])
    run("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                        LIBC / "waste-crt.c", "-o", build / "crt.o"])
    exports = ["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]]
    run("main-link", [args.ld, "--no-entry", "--import-memory", "--import-table", "--experimental-pic",
        "--unresolved-symbols=import-dynamic", "--shared-memory", "--max-memory=2147483648",
        "--export=_start", "--export=main", "--export=__heap_base", "--export=__data_end", "--export=__stack_pointer",
        "--global-base=327680", "--table-base=1024", *exports,
        build / "loader-fork.o", build / "crt.o", "-o", build / "main.raw.wasm"])
    run("dso-link", [args.ld, "--shared", "--import-memory", "--import-table", "--shared-memory",
        "--max-memory=4294967296", "--allow-undefined", "--export=__wasm_call_dtors", *exports,
        build / "loader-fork-dso.o", "-o", build / "dso.raw.wasm"])
    provider = SDK / "lib/waste/shared-v1/libc.so.wasm"
    for name in ["main", "dso"]:
        rewrite(build / (name + ".raw.wasm"), provider, build / (name + ".wasm"))
        check_imports([build / (name + ".wasm")], provider)
    script = ('/tmp/loader-fork.wasm > /tmp/loader-fork.bin; '
              'printf \'%s\\n\' "$?" > /tmp/loader-fork.status; '
              '/bin/wast --verbose /tmp/loader-fork.wast; exit "$?"\n')
    files = [{"path": "/tmp/loader-fork.wasm", "mode": 493, "source": str(build / "main.wasm")},
             {"path": "/tmp/loader-fork.so.wasm", "mode": 420, "source": str(build / "dso.wasm")},
             {"path": "/tmp/loader-fork.wast", "mode": 420, "source": str(INPUTS / "loader-fork.wast")}]
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 43, "exitStatus": 0,
                "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
    (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"scope": "constructor/destructor own and peer fork refusal, atfork callbacks, admission release and retry"}
    runners = [("native", args.runner)]
    if args.previous_runner:
        runners.append(("previous", args.previous_runner))
    for label, runner in runners:
        directory = Path(tempfile.mkdtemp(prefix=label + "-run-", dir=build))
        argv = [runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
        for file in files:
            argv += ["--stage-file", file["path"], format(file["mode"], "o"), file["source"]]
        result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script, timeout=90)
        if label == "native":
            if result.returncode or "42 PASS, 0 FAIL" not in result.stdout:
                raise ValueError(f"{label} loader fork schedule: {result.returncode}: {result.stdout}{result.stderr}")
        elif not result.returncode or "failed to create child process" not in result.stdout + result.stderr:
            raise ValueError("previous engine did not reproduce the loader fork driver trap")
        report[label] = {"results": str(directory / "results.json"), "status": result.returncode,
                         "runner_sha256": hashlib.sha256(runner.read_bytes()).hexdigest()}
    sources = [INPUTS / name for name in ["loader-fork.c", "loader-fork-dso.c", "loader-fork.wast"]]
    sources += [REPO / "src/engine" / name for name in ["process.c", "guest_posix.c", "store.h"]]
    sources += [Path(__file__)]
    artifacts = [provider, build / "main.wasm", build / "dso.wasm"]
    report["sources"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in sources}
    report["artifacts"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in artifacts}
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Compiled loader fork refusal, admission release and retry passed: {build}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"loader fork schedules: {error}")
