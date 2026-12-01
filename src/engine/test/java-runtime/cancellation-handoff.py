#!/usr/bin/env python3
"""Force cancellation just after token/join/descriptor commit in staged libc copies.

The negative control restores the former post-commit cancellation check. No
production provider is instrumented or installed by this harness.
"""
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

GATE = r'''
static unsigned cancellation_schedule;
unsigned __waste_test_cancel_configure(unsigned kind) {
    unsigned old = cancellation_schedule;
    cancellation_schedule = kind;
    return old;
}
void __waste_test_cancel_after_commit(unsigned kind) {
    if (cancellation_schedule != kind) return;
    cancellation_schedule = 0;
    if (pthread_cancel(pthread_self())) __builtin_trap();
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    parser.add_argument("--run", action="store_true")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must stay beneath build/")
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
        return result

    def require(label, argv, **kwargs):
        result = run(label, argv, **kwargs)
        if result.returncode:
            raise ValueError(label + ": " + (result.stdout + result.stderr).decode(errors="replace"))
        return result

    def replace(source, old, new):
        if source.count(old) != 1:
            raise ValueError("missing unique scheduling boundary: " + old)
        return source.replace(old, new, 1)

    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-builtin",
             "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib", "-isystem", SDK / "usr/include",
             "-isystem", SDK / "usr/lib/waste/cc/include", "-matomics", "-mbulk-memory",
             "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1"]
    tls = ["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]]
    objects = sorted((REPO / "build/aux/libc/shared-v1/objects").rglob("*.o"))
    if not all(any(p.name == name for p in objects) for name in ["pthread.o", "semaphore.o", "unistd.o", "process.o"]):
        raise ValueError("build shared-v1 libc first")
    objects = [p for p in objects if p.name not in ["pthread.o", "semaphore.o", "unistd.o", "process.o"]]
    objects += [REPO / "build/aux/libc/shared-v1/llvm-math/math.o"]
    for variant in ["controlled", "post-commit-cancel"]:
        for unit in ["pthread", "semaphore", "unistd", "process"]:
            source = (LIBC / (unit + ".c")).read_text()
            if unit == "pthread":
                source = replace(source, "int pthread_join(pthread_t thread, void **result) {", GATE + "\nint pthread_join(pthread_t thread, void **result) {")
                boundaries = [("JOIN_COMMITTED_BOUNDARY", 1), ("SIGWAIT_COMMITTED_BOUNDARY", 12), ("SIGTIMEDWAIT_COMMITTED_BOUNDARY", 13)]
            elif unit == "semaphore":
                source = replace(source, "#define SEM_DEAD", "extern void __waste_test_cancel_after_commit(unsigned);\n#define SEM_DEAD")
                boundaries = [("SEM_WAIT_FAST_COMMITTED_BOUNDARY", 2), ("SEM_WAIT_SLOW_COMMITTED_BOUNDARY", 3)]
            elif unit == "unistd":
                source = replace(source, "static i32 env_result(i32 result);", "static i32 env_result(i32 result);\nextern void __waste_test_cancel_after_commit(unsigned);")
                boundaries = [("OPEN_COMMITTED_BOUNDARY", 4), ("OPENAT_COMMITTED_BOUNDARY", 5),
                              ("READ_COMMITTED_BOUNDARY", 6), ("WRITE_COMMITTED_BOUNDARY", 7),
                              ("PREAD_COMMITTED_BOUNDARY", 8), ("PWRITE_COMMITTED_BOUNDARY", 9),
                              ("FCNTL_LOCK_COMMITTED_BOUNDARY", 10)]
            else:
                source = replace(source, "static pid_t process_result(pid_t result) {", "extern void __waste_test_cancel_after_commit(unsigned);\nstatic pid_t process_result(pid_t result) {")
                boundaries = [("WAITPID_COMMITTED_BOUNDARY", 11)]
            for marker, kind in boundaries:
                call = "__waste_test_cancel_after_commit(" + str(kind) + ");"
                if unit == "semaphore" and kind == 2:
                    call = "if (!error) { " + call + (" pthread_testcancel();" if variant != "controlled" else "") + " }"
                elif variant != "controlled":
                    call += " pthread_testcancel();"
                source = replace(source, "/* " + marker + ":", call + "\n        /* " + marker + ":")
            staged = build / (variant + "-" + unit + ".c")
            staged.write_text(source)
            require(variant + "-" + unit + "-compile", [args.cc, *flags, "-Wno-unused-function",
                    "-DWASTE_POSIX_IO", "-DWASTE_SHARED_LIBC", "-I", LIBC, "-c", staged, "-o", staged.with_suffix(".o")])
        require(variant + "-link", [args.ld, "--shared", "--import-memory", "--import-table", "--export-all", "--allow-undefined", "--no-entry",
                "--shared-memory", "--max-memory=4294967296", *tls, *objects,
                *[build / (variant + "-" + unit + ".o") for unit in ["pthread", "semaphore", "unistd", "process"]],
                "-o", build / (variant + ".so.wasm")])
    provider = build / "controlled.so.wasm"
    require("observer-compile", [args.cc, *flags, "-c", INPUTS / "cancellation-handoff.c", "-o", build / "observer.o"])
    require("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c", LIBC / "waste-crt.c", "-o", build / "crt.o"])
    require("observer-link", [args.ld, "--no-entry", "--import-memory", "--import-table", "--export-all", "--allow-undefined",
            "--shared-memory", "--max-memory=4294967296", "--global-base=327680", "--table-base=1024",
            build / "observer.o", build / "crt.o", "-o", build / "observer.raw.wasm"])
    rewrite(build / "observer.raw.wasm", provider, build / "observer.wasm")
    check_imports([build / "observer.wasm"], provider)
    files = [{"path": path, "mode": 420, "source": str(provider)} for path in
             ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]]
    files += [{"path": "/tmp/cancellation-handoff.wasm", "mode": 493, "source": str(build / "observer.wasm")},
              {"path": "/tmp/cancellation-handoff.wast", "mode": 420, "source": str(INPUTS / "cancellation-handoff.wast")}]
    script = "/tmp/cancellation-handoff.wasm > /tmp/cancellation-handoff.bin; printf '%s\\n' \"$?\" > /tmp/cancellation-handoff.status; /bin/wast --verbose /tmp/cancellation-handoff.wast; exit \"$?\"\n"
    assertions = (INPUTS / "cancellation-handoff.wast").read_text().count("(assert_return ")
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": assertions + 1, "exitStatus": 0,
                "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
    (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"scope": "deferred cancellation at completed semaphore, join and open handoff; staged providers only", "commands": commands}
    if args.run:
        for variant in ["controlled", "post-commit-cancel"]:
            directory = Path(tempfile.mkdtemp(prefix=variant + "-run-", dir=build))
            argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
            for file in files:
                source = build / (variant + ".so.wasm") if "shared-v1/libc" in file["path"] else file["source"]
                argv += ["--stage-file", file["path"], format(file["mode"], "o"), source]
            result = run(variant + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], input=script.encode(), timeout=90)
            observed = json.loads((directory / "results.json").read_text())
            failures = 0 if variant == "controlled" else 16
            if result.returncode != bool(failures) or observed["total"] != assertions or observed["passed"] != assertions - failures or observed.get("timedOut"):
                raise ValueError(variant + ": unexpected schedule result: " + (result.stdout + result.stderr).decode(errors="replace"))
            progress = [line for line in result.stdout.decode().splitlines()
                        if len(line) == assertions and set(line) <= {".", "F"}]
            expected = [8 + 9 * i for i in range(16)] if failures else []
            if len(progress) != 1 or [i for i, value in enumerate(progress[0]) if value == "F"] != expected:
                raise ValueError(variant + ": failures did not match the exact resource-consistency observations")
            commands[-1].update({"expectedFailures": failures, "pass": True})
            report[variant] = {"results": str(directory / "results.json"), "expectedFailures": failures}
    paths = [Path(__file__), INPUTS / "cancellation-handoff.c", INPUTS / "cancellation-handoff.wast",
             LIBC / "pthread.c", LIBC / "semaphore.c", LIBC / "unistd.c", LIBC / "process.c", LIBC / "include/cancellation.h"]
    report["sources"] = {str(p.relative_to(REPO)): hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
    report["artifacts"] = {str(p.relative_to(REPO)): hashlib.sha256(p.read_bytes()).hexdigest() for p in
                           [*objects, build / "observer.wasm", provider, build / "post-commit-cancel.so.wasm", args.runner.resolve()]}
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Cancellation handoff schedules and post-commit negative control verified:", build)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
