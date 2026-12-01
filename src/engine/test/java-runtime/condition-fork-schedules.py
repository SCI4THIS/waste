#!/usr/bin/env python3
"""Force peer forks with queued, notified and retired condition waits."""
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
static uint32_t *condition_fork_gate;
static unsigned condition_fork_mode;
static _Thread_local unsigned condition_fork_armed;
void __waste_condition_fork_set(uint32_t *gate, unsigned mode) {
  condition_fork_gate = gate; condition_fork_mode = mode;
}
void __waste_condition_fork_arm(void) { condition_fork_armed = 1; }
static void condition_fork_pause(unsigned selected) {
  uint32_t *gate = condition_fork_gate;
  if (!gate || !condition_fork_armed) return;
  if (selected == 0) {
    __atomic_store_n(gate + 2, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 2, 1);
  }
  if (selected != condition_fork_mode) return;
  condition_fork_armed = 0;
  __atomic_store_n(gate, 1, __ATOMIC_RELEASE);
  waste_wake_word(gate, 1);
  while (!__atomic_load_n(gate + 1, __ATOMIC_ACQUIRE))
    waste_wait_word(gate + 1, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
'''

OMIT_REPAIR = r'''
void __waste_condition_after_fork(void) {
    __atomic_store_n(&conditions_lock,0,__ATOMIC_RELEASE);
}
'''

MUTEX_GATE = r'''
static pthread_mutex_t *condition_mutex;
static pthread_t condition_mutex_owner;
static uint32_t *condition_mutex_gate;
void __waste_condition_mutex_set(pthread_mutex_t *mutex, uint32_t *gate) {
  condition_mutex = mutex; condition_mutex_gate = gate;
  condition_mutex_owner = pthread_self();
}
static void condition_mutex_pause(pthread_mutex_t *mutex) {
  uint32_t *gate = condition_mutex_gate;
  if (!gate || mutex != condition_mutex || pthread_self() == condition_mutex_owner ||
      !__atomic_load_n(&mutex->_waiters, __ATOMIC_ACQUIRE)) return;
  __atomic_store_n(gate, 1, __ATOMIC_RELEASE);
  waste_wake_word(gate, 1);
  while (!__atomic_load_n(gate + 1, __ATOMIC_ACQUIRE))
    waste_wait_word(gate + 1, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
void __waste_condition_private_repair(pthread_mutex_t *mutex) {
  __waste_mutex_after_fork(mutex, pthread_self());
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
        "LIBC_PROFILE=shared-v1", "--eval=.PHONY: waste-condition-fork-objects\n"
        "waste-condition-fork-objects:\n\t@printf '%s\\n' $(foreach object,$(LIBC_OBJECTS),\"$(object)\")", "waste-condition-fork-objects"])
    objects = [Path(line) for line in listing.stdout.splitlines()]
    if not objects or not all(path.is_file() for path in objects):
        raise ValueError("build shared-v1 libc before staging schedule providers")
    objects = [path for path in objects if not (path.parent.name == "objects" and path.stem in {"condition", "mutex"})]
    source = (LIBC / "condition.c").read_text()
    for marker, stage in [("    /* CONDITION_PARK_BOUNDARY:", 0),
                          ("    waste_cancel_wait_set(0);", 1),
                          ("    /* CONDITION_REACQUIRE_BOUNDARY:", 2)]:
        if source.count(marker) != 1:
            raise ValueError("condition boundary changed; review staged instrumentation: " + marker)
        if stage == 1:
            source = source.replace(marker, marker + "\n    condition_fork_pause(1);", 1)
        else:
            source = source.replace(marker, f"    condition_fork_pause({stage});\n" + marker, 1)
    source = "static void condition_fork_pause(unsigned);\n" + source + GATE
    begin = source.index("void __waste_condition_after_fork(void) {")
    end = source.index("int pthread_cond_destroy(", begin)
    mutex = (LIBC / "mutex.c").read_text()
    marker = "static int acquire(pthread_mutex_t *mutex, pthread_t self) {"
    if mutex.count(marker) != 1:
        raise ValueError("mutex acquisition boundary changed")
    mutex = mutex.replace(marker, "static void condition_mutex_pause(pthread_mutex_t *);\n" +
                          marker + "\n    condition_mutex_pause(mutex);", 1) + MUTEX_GATE
    first = mutex.index("    if (!mutex) return;", mutex.index("void __waste_mutex_after_fork("))
    last = mutex.index("    if (__atomic_load_n(&mutex->_owner", first)
    old_mutex = mutex[:first] + "    if (!mutex || __atomic_load_n(&mutex->_state, __ATOMIC_RELAXED) != 1) return;\n" + mutex[last:]
    variants = [("controlled", source), ("retain-peer-nodes", source[:begin] + OMIT_REPAIR + source[end:]),
                ("retain-mutex-waiters", source)]
    for label, content in variants:
        (build / (label + ".c")).write_text(content)
        run(label + "-compile", [args.cc, *flags, "-I", LIBC, "-c", build / (label + ".c"), "-o", build / (label + ".o")])
        (build / (label + "-mutex.c")).write_text(old_mutex if label == "retain-mutex-waiters" else mutex)
        run(label + "-mutex-compile", [args.cc, *flags, "-I", LIBC, "-c", build / (label + "-mutex.c"), "-o", build / (label + "-mutex.o")])
        run(label + "-link", [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table", "--export-all",
            "--allow-undefined", "--no-entry", "--max-memory=4294967296",
            *["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]],
            *objects, build / (label + ".o"), build / (label + "-mutex.o"), "-o", build / (label + ".so.wasm")])
    run("observer-compile", [args.cc, *flags, "-c", INPUTS / "condition-fork.c", "-o", build / "observer.o"])
    run("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                        LIBC / "waste-crt.c", "-o", build / "crt.o"])
    run("observer-link", [args.ld, "--shared-memory", "--import-memory", "--import-table", "--export-all", "--allow-undefined",
        "--no-entry", "--max-memory=4294967296", build / "crt.o", build / "observer.o", "-o", build / "raw.wasm"])
    provider = build / (variants[0][0] + ".so.wasm")
    rewrite(build / "raw.wasm", provider, build / "observer.wasm")
    check_imports([build / "observer.wasm"], provider)
    files = [{"path": name, "mode": 420, "source": str(provider)} for name in
             ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]]
    files += [{"path": "/tmp/condition-fork.wasm", "mode": 493, "source": str(build / "observer.wasm")},
              {"path": "/tmp/condition-fork.wast", "mode": 420, "source": str(INPUTS / "condition-fork.wast")}]
    script = "".join(f'/tmp/condition-fork.wasm {mode} > /tmp/condition-fork.bin; '
                     'printf \'%s\\n\' "$?" > /tmp/condition-fork.status; '
                     '/bin/wast --verbose /tmp/condition-fork.wast; ' for mode in range(3)) + 'exit "$?"\n'
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 109, "exitStatus": 0,
                "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
    (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"scope": "three condition peer-fork schedules plus unlocked private-mutex waiter retirement, child reuse and parent isolation", "native": {}}
    for label, _ in variants:
        directory = Path(tempfile.mkdtemp(prefix=label + "-", dir=build))
        argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
        for file in files:
            value = build / (label + ".so.wasm") if "shared-v1/libc" in file["path"] else file["source"]
            argv += ["--stage-file", file["path"], format(file["mode"], "o"), value]
        result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script, timeout=90)
        totals = re.findall(r"WAST: (\d+) PASS, (\d+) FAIL, 36 total", result.stdout)
        failures = [mode for mode, (_, failed) in enumerate(totals) if int(failed)]
        expected = {"controlled": [], "retain-peer-nodes": [0, 1, 2], "retain-mutex-waiters": [0, 1, 2]}[label]
        # Every negative schedule retains a queued peer in the child.
        if result.returncode != bool(expected) or len(totals) != 3 or failures != expected:
            raise ValueError(f"{label}: {result.stdout}{result.stderr}")
        report["native"][label] = {"results": str(directory / "results.json"), "output": result.stdout,
                                   "failing_modes": failures}
    paths = [LIBC / "condition.c", LIBC / "mutex.c", REPO / "src/engine/guest_posix.c",
             INPUTS / "condition-fork.c", INPUTS / "condition-fork.wast", Path(__file__)]
    report["sources"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    artifacts = [*objects, *(build / (label + ".so.wasm") for label, _ in variants), build / "observer.wasm"]
    report["artifacts"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in artifacts}
    report["runner_sha256"] = hashlib.sha256(args.runner.read_bytes()).hexdigest()
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Libc condition/fork schedules passed: {build}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"condition/fork schedules: {error}")
