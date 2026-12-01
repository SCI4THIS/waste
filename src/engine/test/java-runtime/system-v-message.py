#!/usr/bin/env python3
"""Compile real IPC, AIO and cancellation callers against selected libc profiles."""
from pathlib import Path
import argparse
import hashlib
import json
import os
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
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--run", action="store_true")
    parser.add_argument("--posix", action="store_true", help="select the POSIX named-queue fixture")
    parser.add_argument("--aio", action="store_true", help="select asynchronous I/O")
    parser.add_argument("--cancellation", action="store_true", help="select the shared-v1 cancellation entry matrix")
    parser.add_argument("--condition-cancel", action="store_true", help="select the shared-v1 condition notification/cancellation fixture")
    parser.add_argument("--provider", type=Path, help="explicit shared cancellation-provider control")
    parser.add_argument("--offset32", action="store_true", help="test the 32-bit AIO offset entry points")
    args = parser.parse_args()
    if sum([args.posix, args.aio, args.cancellation, args.condition_cancel]) > 1: parser.error("select only one fixture")
    if args.offset32 and not (args.aio or args.cancellation): parser.error("--offset32 requires --aio or --cancellation")
    if args.provider and not (args.cancellation or args.condition_cancel):
        parser.error("--provider requires --cancellation or --condition-cancel")
    name = "condition-cancel" if args.condition_cancel else "cancellation-matrix" if args.cancellation else "aio" if args.aio else "posix-message" if args.posix else "system-v-message"
    shared_only = args.cancellation or args.condition_cancel
    profiles = ["shared"] if shared_only else ["legacy", "shared"]
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build": parser.error("outputs must stay beneath build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "report.json").unlink(missing_ok=True)
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    commands = []
    def run(label, argv, **kwargs):
        result = subprocess.run([str(v) for v in argv], cwd=REPO, env=env, capture_output=True, **kwargs)
        (build / (label + ".log")).write_bytes(result.stdout + result.stderr)
        commands.append({"label": label, "command": [str(v) for v in argv], "status": result.returncode})
        if result.returncode: raise ValueError(label + ": " + result.stderr.decode(errors="replace"))
        return result
    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-builtin",
             "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib", "-isystem", SDK / "usr/include",
             "-isystem", SDK / "usr/lib/waste/cc/include"]
    if (args.aio or args.cancellation) and not args.offset32: flags += ["-D_FILE_OFFSET_BITS=64"]
    report = {"scope": name + ": public API contracts and ownership", "commands": commands}
    # Public IPC records and declarations must be usable from both languages.
    header_probe = build / "headers.cpp"
    header_probe.write_text('#include <sys/msg.h>\n#include <mqueue.h>\n#include <aio.h>\nextern "C" int probe() { return msgget(IPC_PRIVATE, 0600); }\n')
    run("cxx-headers", [args.cc, *[v for v in flags if v != "-std=c11"], "-std=c++11", "-c",
                        header_probe, "-o", build / "headers.o"])
    if args.cancellation:
        unavailable = build / "mq-notify-unavailable.c"
        unavailable.write_text('#include <mqueue.h>\nint probe(void) { return mq_notify(-1, 0); }\n')
        command = [str(v) for v in [args.cc, *flags, "-c", unavailable, "-o", build / "unavailable.o"]]
        result = subprocess.run(command, cwd=REPO, env=env, capture_output=True)
        diagnostic = result.stderr.decode(errors="replace")
        accepted = result.returncode != 0 and "POSIX queue asynchronous notification is not implemented" in diagnostic
        (build / "mq-notify-unavailable.log").write_bytes(result.stdout + result.stderr)
        commands.append({"label": "mq-notify-unavailable", "command": command,
                         "status": result.returncode, "expected": "compile-time unavailable", "pass": accepted})
        if not accepted: raise ValueError("mq_notify capability annotation was not enforced: " + diagnostic)
    for profile in profiles:
        selected = flags + (["-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1"] if profile == "shared" else [])
        provider = SDK / ("usr/lib/waste/shared-v1/libc.so.wasm" if profile == "shared" else "lib/libc.so.wasm")
        if args.provider: provider = args.provider.resolve(strict=True)
        source = INPUTS / (name + ".c")
        run(profile + "-compile", [args.cc, *selected, "-c", source, "-o", build / (profile + ".o")])
        run(profile + "-crt", [args.cc, *selected, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
            LIBC / "waste-crt.c", "-o", build / (profile + "-crt.o")])
        run(profile + "-link", [args.ld, "--no-entry", "--import-memory", "--import-table", "--export-all", "--allow-undefined",
            "--global-base=327680", "--table-base=1024",
            *(["--shared-memory", "--max-memory=4294967296"] if profile == "shared" else []),
            build / (profile + ".o"), build / (profile + "-crt.o"), "-o", build / (profile + ".raw.wasm")])
        executable = build / (profile + ".wasm")
        rewrite(build / (profile + ".raw.wasm"), provider, executable)
        check_imports([executable], provider)
        # Reserve low table indices for the public signal sentinel values;
        # real callbacks use the same base as the compiler/ABI fixtures.
        fixture = INPUTS / (name + (".wast" if profile == "shared" else "-legacy.wast"))
        assertions = fixture.read_text().count("(assert_return ") + 1
        aliases = ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"] if profile == "shared" else ["/lib/libc.so.wasm", "/usr/lib/libc.so.wasm"]
        files = [{"path": path, "mode": 420, "source": str(provider)} for path in aliases]
        files += [{"path": "/tmp/" + name + ".wasm", "mode": 493, "source": str(executable)},
                  {"path": "/tmp/" + name + ".wast", "mode": 420, "source": str(fixture)}]
        script = ('/tmp/NAME.wasm > /tmp/NAME.bin; printf \'%s\\n\' "$?" > /tmp/NAME.status; '
                  '/bin/wast --verbose /tmp/NAME.wast; exit "$?"\n').replace("NAME", name)
        scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": assertions, "exitStatus": 0,
                    "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
        (build / (profile + "-browser.json")).write_text(json.dumps(scenario, indent=2) + "\n")
        if args.run:
            directory = Path(tempfile.mkdtemp(prefix=profile + "-run-", dir=build))
            argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
            for file in scenario["files"]:
                argv += ["--stage-file", file["path"], format(file["mode"], "o"), file["source"]]
            run(profile + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], input=scenario["events"][0]["text"].encode(), timeout=90)
            result = json.loads((directory / "results.json").read_text())
            if result["passed"] != scenario["assertions"] - 1 or result["passed"] != result["total"]:
                raise ValueError(profile + ": incomplete canonical assertion results")
            report[profile] = {"results": str(directory / "results.json")}
    paths = [INPUTS / (name + suffix) for suffix in ([".c", ".wast"] if shared_only else [".c", ".wast", "-legacy.wast"])] + [
             Path(__file__), LIBC / "sys/msg.c", REPO / "src/engine/lib/kernel.c",
             REPO / "src/engine/lib/include/kernel.h", REPO / "src/engine/guest_posix.c",
             SDK / "usr/include/sys/msg.h", SDK / "usr/include/sys/ipc.h", SDK / "usr/include/waste/abi/message.h",
             LIBC / "mqueue.c", LIBC / "sysconf.c", LIBC / "sources.mk", SDK / "usr/include/unistd.h",
             LIBC / "aio.c", SDK / "usr/include/aio.h", SDK / "usr/include/waste/abi/aio.h", SDK / "usr/include/sys/sigevent.h",
             SDK / "usr/include/sys/types.h", SDK / "usr/include/pthread.h", SDK / "usr/include/signal.h",
             REPO / "src/engine/process_driver.c",
             SDK / "usr/include/mqueue.h", SDK / "usr/include/waste/abi/mqueue.h",
             REPO / "src/engine/test/thread-lifecycle.c", REPO / "src/engine/test/message-queue-fixture.h",
             REPO / "src/engine/test/aio-fixture.h",
             REPO / "src/cli-rt/test/thread-failures.c"]
    if args.cancellation:
        paths += [INPUTS / "cancellation-api.def", LIBC / "include/cancellation.h"] + [LIBC / source for source in
            ["time.c", "stdio.c", "stdio-streams.c", "pthread.c", "condition.c", "semaphore.c", "rwlock.c", "unistd.c", "process.c", "signal.c", "sys/socket.c"]]
    if args.condition_cancel:
        paths += [LIBC / source for source in ["condition.c", "mutex.c", "pthread.c", "include/cancellation.h"]]
    report["sources"] = {str(p.relative_to(REPO)): hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
    report["artifacts"] = {str(p.relative_to(REPO)): hashlib.sha256(p.read_bytes()).hexdigest() for p in
        [*[build / (profile + ".wasm") for profile in profiles], SDK / "lib/libc.so.wasm", SDK / "usr/lib/waste/shared-v1/libc.so.wasm", *([args.provider.resolve()] if args.provider else []), args.runner.resolve()]}
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(name + " callers compiled" + (" and verified" if args.run else "") + ": " + str(build))

if __name__ == "__main__":
    try: main()
    except (ValueError, OSError, subprocess.SubprocessError) as error: sys.exit(str(error))
