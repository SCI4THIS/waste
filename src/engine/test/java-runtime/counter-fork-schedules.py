#!/usr/bin/env python3
"""Force libc atomic-counter boundaries and exclusive-create collisions at fork."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
import re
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

GATE = r'''
static u32 *counter_gate;
static unsigned counter_mode;
static _Thread_local unsigned counter_armed;
static unsigned counter_repeat, counter_attempts;
void __waste_counter_repeat(unsigned repeat) {
  counter_repeat = repeat;
  if (repeat) counter_attempts = 0;
}
unsigned __waste_counter_attempts(void) { return counter_attempts; }
static void counter_attempt(void) {
  if (!counter_repeat) return;
  __atomic_store_n(&temporary_counter, 4000, __ATOMIC_SEQ_CST);
  counter_attempts++;
}
void __waste_counter_schedule_set(u32 *gate, unsigned mode) {
  counter_gate = gate; counter_mode = mode;
}
void __waste_counter_arm(void) { counter_armed = 1; }
void __waste_counter_reset(u32 value) {
  __atomic_store_n(&temporary_counter, value, __ATOMIC_SEQ_CST);
}
static void counter_pause(unsigned selected) {
  u32 *gate = counter_gate;
  if (!gate || !counter_armed || selected != counter_mode) return;
  counter_armed = 0;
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
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must remain under repository build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "report.json").unlink(missing_ok=True)
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")

    def run(label, argv, required=True, **kwargs):
        result = subprocess.run([str(item) for item in argv], cwd=REPO, env=env,
                                capture_output=True, text=True, **kwargs)
        (build / (label + ".log")).write_text(result.stdout + result.stderr)
        if required and result.returncode:
            raise ValueError(f"{label}: {result.stdout}{result.stderr}")
        return result

    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
             "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib",
             "-isystem", SDK / "usr/include", "-isystem", SDK / "usr/lib/waste/cc/include",
             "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1",
             "-DWASTE_WASM", "-DWASTE_SHARED_LIBC", "-DWASTE_POSIX_IO"]
    listing = run("provider-objects", ["make", "-s", "--no-print-directory", "-C", REPO / "src/aux",
        "LIBC_PROFILE=shared-v1", "--eval=.PHONY: waste-counter-objects\n"
        "waste-counter-objects:\n\t@printf '%s\\n' $(foreach object,$(LIBC_OBJECTS),\"$(object)\")", "waste-counter-objects"])
    objects = [Path(line) for line in listing.stdout.splitlines()]
    if not objects or not all(path.is_file() for path in objects):
        raise ValueError("build shared-v1 libc before staging schedule providers")
    objects = [path for path in objects if not (path.parent.name == "objects" and path.stem == "stdlib")]
    source = (LIBC / "stdlib.c").read_text()

    def replace(before, after):
        nonlocal source
        if source.count(before) != 1:
            raise ValueError("counter boundary changed; review staged instrumentation: " + before)
        source = source.replace(before, after, 1)

    replace("  __atomic_store_n(&random_state,seed?seed:1,__ATOMIC_SEQ_CST);",
            "  __atomic_store_n(&random_state,seed?seed:1,__ATOMIC_SEQ_CST);\n  counter_pause(2);")
    replace("  u32 previous=__atomic_load_n(&random_state,__ATOMIC_SEQ_CST);",
            "  u32 previous=__atomic_load_n(&random_state,__ATOMIC_SEQ_CST);\n  counter_pause(0);")
    cas = "__atomic_compare_exchange_n(&random_state,&previous,next,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)"
    replace("    if(" + cas + ")\n      return(i32)(next&0x7fffffffU);",
            "    if(" + cas + ") {\n      counter_pause(1);\n      return(i32)(next&0x7fffffffU);\n    }")
    increment = "  counter_pause(6);\n  u32 value = __atomic_add_fetch(&temporary_counter,1,__ATOMIC_SEQ_CST);"
    replace("  return __atomic_add_fetch(&temporary_counter,1,__ATOMIC_SEQ_CST);",
            increment + "\n  counter_pause(3); counter_pause(4);\n  return value;")
    marker = "    i32 descriptor = open(pattern, (flags & ~3) | 2 | 0100 | 0200, 0600);"
    replace(marker, "    counter_pause(5);\n" + marker)
    replace("    u32 value = temporary_next();", "    counter_attempt();\n    u32 value = temporary_next();")
    source = '#include <waste/wait.h>\nstatic void counter_pause(unsigned);\nstatic void counter_attempt(void);\n' + source + GATE
    # The broken provider drops rand's CAS retry and splits counter increment
    # around the forced competing update; exclusive creation is left intact.
    broken = source.replace(cas, "(random_state = next, 1)", 1).replace(increment,
        "  u32 value = temporary_counter + 1;\n  counter_pause(6);\n  temporary_counter = value;", 1)
    variants = [("controlled", source), ("lost-update", broken),
                ("nonexclusive", source.replace("(flags & ~3) | 2 | 0100 | 0200", "(flags & ~3) | 2 | 0100", 1))]
    for label, content in variants:
        (build / (label + ".c")).write_text(content)
        run(label + "-compile", [args.cc, *flags, "-I", LIBC, "-c", build / (label + ".c"), "-o", build / (label + ".o")])
        run(label + "-link", [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table", "--export-all",
            "--allow-undefined", "--no-entry", "--max-memory=4294967296",
            *["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]],
            *objects, build / (label + ".o"), "-o", build / (label + ".so.wasm")])
    run("observer-compile", [args.cc, *flags, "-c", INPUTS / "counter-fork.c", "-o", build / "observer.o"])
    run("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                        LIBC / "waste-crt.c", "-o", build / "crt.o"])
    run("observer-link", [args.ld, "--shared-memory", "--import-memory", "--import-table", "--export-all", "--allow-undefined",
        "--no-entry", "--max-memory=4294967296", build / "crt.o", build / "observer.o", "-o", build / "raw.wasm"])
    provider = build / (variants[0][0] + ".so.wasm")
    rewrite(build / "raw.wasm", provider, build / "observer.wasm")
    check_imports([build / "observer.wasm"], provider)
    files = [{"path": name, "mode": 420, "source": str(provider)} for name in
             ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]]
    files += [{"path": "/tmp/counter-fork.wasm", "mode": 493, "source": str(build / "observer.wasm")},
              {"path": "/tmp/counter-fork.wast", "mode": 420, "source": str(INPUTS / "counter-fork.wast")}]
    script = "".join(f'/tmp/counter-fork.wasm {mode} > /tmp/counter-fork.bin; '
                     'printf \'%s\\n\' "$?" > /tmp/counter-fork.status; '
                     '/bin/wast --verbose /tmp/counter-fork.wast; ' for mode in range(7)) + 'exit "$?"\n'
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 183, "exitStatus": 0,
                "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
    (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"scope": "seven atomic PRNG/temp-counter fork schedules, wraparound, exclusive-create collision and 256-candidate refusal/retry", "native": {}}
    for label, _ in variants:
        directory = Path(tempfile.mkdtemp(prefix=label + "-", dir=build))
        argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
        for file in files:
            value = build / (label + ".so.wasm") if "shared-v1/libc" in file["path"] else file["source"]
            argv += ["--stage-file", file["path"], format(file["mode"], "o"), value]
        result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script, timeout=90)
        # Only stale rand and the competing counter update break; all other
        # snapshot boundaries and O_EXCL refusal cases stay valid in control.
        totals = re.findall(r"WAST: (\d+) PASS, (\d+) FAIL, 26 total", result.stdout)
        failures = [mode for mode, (_, failed) in enumerate(totals) if int(failed)]
        expected = {"controlled": [], "lost-update": [0, 6], "nonexclusive": list(range(7))}[label]
        if result.returncode != bool(expected) or len(totals) != 7 or failures != expected:
            raise ValueError(f"{label}: {result.stdout}{result.stderr}")
        report["native"][label] = {"results": str(directory / "results.json"), "output": result.stdout,
                                   "failing_modes": failures}
    paths = [LIBC / "stdlib.c", REPO / "src/engine/guest_posix.c",
             INPUTS / "counter-fork.c", INPUTS / "counter-fork.wast", Path(__file__)]
    report["sources"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    artifacts = [*objects, *(build / (label + ".so.wasm") for label, _ in variants), build / "observer.wasm"]
    report["artifacts"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in artifacts}
    report["runner_sha256"] = hashlib.sha256(args.runner.read_bytes()).hexdigest()
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Libc counter/fork schedules passed: {build}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"counter/fork schedules: {error}")
