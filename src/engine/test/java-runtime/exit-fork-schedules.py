#!/usr/bin/env python3
"""Force fork before callback registration publication, plus a negative control.

Only build/ provider copies gain the gate and queue observer. The negative
copy removes admission locking from exit, key and termination registration
while keeping the fork path intact. Each mode runs as a separate process.
"""
from __future__ import annotations
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[4]
SDK = REPO / "src/vfs"
INPUTS = SDK / "root/test/system/java-runtime"
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPO / "src/aux/libc/tools"))
from shared_libc import rewrite, check_imports

GATE = r'''
#include <waste/wait.h>
static uint32_t *exit_schedule_gate;
static unsigned exit_schedule_kind;
void __waste_exit_schedule_set(uint32_t *gate, unsigned kind) {
  exit_schedule_gate = gate; exit_schedule_kind = kind;
}
unsigned __waste_exit_schedule_waiters(void) {
  return __atomic_load_n(&admissions_mutex._waiters, __ATOMIC_ACQUIRE);
}
void __waste_callback_schedule_pause(unsigned kind) {
  uint32_t *gate = exit_schedule_gate;
  if (!gate || kind != exit_schedule_kind) return;
  __atomic_store_n(gate, 1, __ATOMIC_RELEASE);
  waste_wake_word(gate, 1);
  while (!__atomic_load_n(gate + 1, __ATOMIC_ACQUIRE))
    waste_wait_word(gate + 1, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--once-probes", type=Path, default=REPO / "build/aux/java/once-probes")
    parser.add_argument("--run", action="store_true")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=shutil.which("wasm-ld") or str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must remain under repository build/")
    build.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    report = {"scope": "exit/key/TLS/cleanup callback admission/fork boundaries, staged positive/negative providers", "commands": []}

    def run(label, argv, required=True, **kwargs):
        result = subprocess.run([str(value) for value in argv], cwd=REPO, env=env,
                                text=True, capture_output=True, **kwargs)
        (build / (label + ".log")).write_text(result.stdout + result.stderr)
        report["commands"].append({"label": label, "status": result.returncode})
        if required and result.returncode:
            raise ValueError(f"{label}: {result.stdout}{result.stderr}")
        return result

    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib",
             "-isystem", SDK / "usr/include", "-isystem", SDK / "usr/lib/waste/cc/include",
             "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1"]
    tls = ["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]]
    try:
        original = (REPO / "src/aux/libc/exit.c").read_text()
        marker = "/* Only list publication/claiming"
        if original.count(marker) != 1 or original.count("  entry->pin = (uint32_t)pin;") != 1:
            raise ValueError("exit admission boundary changed; review staged instrumentation")
        declaration = "extern void __waste_callback_schedule_pause(unsigned);\n"
        positive = declaration + original.replace(
            "  entry->pin = (uint32_t)pin;", "  entry->pin = (uint32_t)pin;\n  __waste_callback_schedule_pause(entry->destructor ? 1 : 0);", 1)
        first = positive.index("int __cxa_atexit(")
        last = positive.index("void __cxa_finalize(", first)
        registration = positive[first:last]
        if registration.count("admissions_enter();") != 2 or registration.count("admissions_leave(admission);") != 8:
            raise ValueError("exit admission paths changed; review negative control")
        negative = positive[:first] + registration.replace("admissions_enter();", "0;").replace(
            "admissions_leave(admission);", "(void)admission;") + positive[last:]
        positives = {"exit": positive}
        negatives = {"exit": negative}
        for name, start, stop, enters, leaves in [
                ("pthread-key", "int pthread_key_create(", "int pthread_key_delete(", 1, 3),
                ("thread-finalize", "static int register_termination(", "int __cxa_thread_atexit_impl(", 1, 4)]:
            source = declaration + (REPO / "src/aux/libc" / (name + ".c")).read_text()
            marker = "    keys_enter();\n    unsigned i = 0;" if name == "pthread-key" else "    registry_enter();\n    unsigned i = 0;"
            if source.count(marker) != 1:
                raise ValueError(f"{name}: publication boundary changed")
            call = "    __waste_callback_schedule_pause(2);\n" if name == "pthread-key" else "    if (callback) __waste_callback_schedule_pause(6);\n"
            source = source.replace(marker, call + marker, 1)
            if name == "thread-finalize":
                marker = "    int extra_pin = callback ?"
                if source.count(marker) != 1:
                    raise ValueError("paired callback admission boundary changed")
                source = source.replace(marker, "    __waste_callback_schedule_pause(callback ? 5 : frame ? 4 : 3);\n" + marker, 1)
            first = source.index(start)
            last = source.index(stop, first)
            registration = source[first:last]
            if registration.count("__waste_callback_admission_enter();") != enters or registration.count("__waste_callback_admission_leave(admission);") != leaves:
                raise ValueError(f"{name}: admission paths changed")
            positives[name] = source
            negatives[name] = source[:first] + registration.replace("__waste_callback_admission_enter();", "0;").replace(
                "__waste_callback_admission_leave(admission);", "(void)admission;") + source[last:]
        admission = (REPO / "src/aux/libc/callback-admission.c").read_text()
        if admission.count("#endif") != 1:
            raise ValueError("callback admission implementation changed")
        admission = admission.replace("#endif", GATE + "\n#endif")
        positives["callback-admission"] = admission
        negatives["callback-admission"] = admission
        listing = run("provider-object-list", ["make", "-s", "--no-print-directory", "-C", REPO / "src/aux",
            "LIBC_PROFILE=shared-v1", "--eval=.PHONY: waste-exit-schedule-objects\n"
            "waste-exit-schedule-objects:\n\t@printf '%s\\n' $(foreach object,$(LIBC_OBJECTS),\"$(object)\")",
            "waste-exit-schedule-objects"])
        objects = [Path(line) for line in listing.stdout.splitlines()]
        replaced = [path for path in objects if path.stem in positives and path.parent.name == "objects"]
        if len(replaced) != len(positives) or not all(path.is_file() for path in objects):
            raise ValueError("build all shared-v1 libc objects before staging the provider")
        report["production_objects"] = [str(path) for path in objects]
        objects = [path for path in objects if path not in replaced]
        for label, sources in [("controlled", positives), ("unserialized", negatives)]:
            staged = []
            for name, source in sources.items():
                prefix = label + "-" + name
                (build / (prefix + ".c")).write_text(source)
                run(prefix + "-compile", [args.cc, *flags, "-I", REPO / "src/aux/libc", "-c",
                                         build / (prefix + ".c"), "-o", build / (prefix + ".o")])
                staged.append(build / (prefix + ".o"))
            run(label + "-link", [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table",
                "--export-all", "--allow-undefined", "--no-entry", "--max-memory=4294967296", *tls,
                *objects, *staged, "-o", build / (label + ".so.wasm")])
        # Regression control for fork's existing once-drain barrier: taking
        # the mutex unconditionally deadlocks a nested initializer's cleanup.
        no_once = (REPO / "src/aux/libc/callback-admission.c").read_text()
        if no_once.count("    if (protected) return 0;") != 1:
            raise ValueError("once-protected callback admission changed")
        (build / "always-mutex.c").write_text(no_once.replace("    if (protected) return 0;", ""))
        run("always-mutex-compile", [args.cc, *flags, "-I", REPO / "src/aux/libc", "-c",
                                     build / "always-mutex.c", "-o", build / "always-mutex.o"])
        ordinary = [Path(path) for path in report["production_objects"] if Path(path).stem != "callback-admission"]
        run("always-mutex-link", [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table",
            "--export-all", "--allow-undefined", "--no-entry", "--max-memory=4294967296", *tls,
            *ordinary, build / "always-mutex.o", "-o", build / "always-mutex.so.wasm"])
        provider = build / "controlled.so.wasm"
        run("observer-compile", [args.cc, *flags, "-c", INPUTS / "exit-fork-schedule.c", "-o", build / "observer.o"])
        run("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                            REPO / "src/aux/libc/waste-crt.c", "-o", build / "crt.o"])
        run("observer-link", [args.ld, "--no-entry", "--import-memory", "--import-table", "--experimental-pic",
            "--unresolved-symbols=import-dynamic", "--shared-memory", "--max-memory=2147483648",
            "--export=_start", "--export=main", "--export=__heap_base", "--export=__data_end", "--export=__stack_pointer",
            "--global-base=327680", "--table-base=1024", *tls, build / "observer.o", build / "crt.o",
            "-o", build / "observer.raw.wasm"])
        rewrite(build / "observer.raw.wasm", provider, build / "observer.wasm")
        check_imports([build / "observer.wasm"], provider)
        invocation = ('/tmp/exit-fork-schedule.wasm {arguments} > /tmp/exit-fork-schedule.bin; '
                  'printf \'%s\\n\' "$?" > /tmp/exit-fork-schedule-status.txt; '
                  '/bin/wast --verbose /tmp/exit-fork-schedule.wast || status=$?; ')
        modes = ["plain", "cxa", "key", "tls", "cleanup", "paired-first", "paired"]
        report["modes"] = modes
        script = 'status=0; ' + ''.join(invocation.format(arguments=mode) for mode in modes) + 'exit "$status"\n'
        scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 141, "exitStatus": 0,
                    "files": [{"path": name, "mode": 420, "source": str(provider)} for name in
                              ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]],
                    "events": [{"after": "# ", "text": script}]}
        scenario["files"] += [
            {"path": "/tmp/exit-fork-schedule.wasm", "mode": 493, "source": str(build / "observer.wasm")},
            {"path": "/tmp/exit-fork-schedule.wast", "mode": 420, "source": str(INPUTS / "exit-fork-schedule.wast")}]
        (build / "exit-fork-schedule-browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
        if args.run:
            for label in ["controlled", "unserialized"]:
                directory = Path(tempfile.mkdtemp(prefix=label + "-run-", dir=build))
                argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
                for file in scenario["files"]:
                    source = build / (label + ".so.wasm") if "shared-v1/libc" in file["path"] else file["source"]
                    argv += ["--stage-file", file["path"], format(file["mode"], "o"), source]
                result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script)
                valid = result.stdout.count("20 PASS, 0 FAIL") == 7 if label == "controlled" else (
                    result.stdout.count("15 PASS, 5 FAIL") == 3 and
                    result.stdout.count("16 PASS, 4 FAIL") == 4)
                if result.returncode != (0 if label == "controlled" else 1) or not valid:
                    raise ValueError(f"{label} schedule mismatch: {result.stdout}{result.stderr}")
                report[label] = {"detected": True, "results": str(directory / "results.json")}
            once = json.loads((args.once_probes / "pthread-once-browser.json").read_text())
            for label in ["once-production", "always-mutex"]:
                directory = Path(tempfile.mkdtemp(prefix=label + "-run-", dir=build))
                argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "10000", "--result-file", directory / "results.json"]
                for file in once["files"]:
                    argv += ["--stage-file", file["path"], format(file["mode"], "o"), file["source"]]
                if label == "always-mutex":
                    for name in ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]:
                        argv += ["--stage-file", name, "644", build / "always-mutex.so.wasm"]
                result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False,
                             input=once["events"][0]["text"])
                outcome = json.loads((directory / "results.json").read_text())
                valid = result.returncode == 0 and not outcome["timedOut"] if label == "once-production" else (
                    result.returncode == 124 and outcome["timedOut"])
                if not valid:
                    raise ValueError(f"{label} did not establish once/fork progress: {result.stdout}{result.stderr}")
                report[label] = {"detected": True, "results": str(directory / "results.json")}
        state = "verified" if args.run else "staged"
        print(f"Exit/fork admission schedule and unserialized negative control {state}: {build}")
    except (ValueError, OSError) as error:
        report["error"] = str(error)
        raise
    finally:
        (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
