#!/usr/bin/env python3
"""Force flush/fork ownership schedules in staged libc providers."""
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

GATE = r'''
static uint32_t *stdio_schedule_gate;
void __waste_stdio_schedule_set(uint32_t *gate) { stdio_schedule_gate = gate; }
static void stdio_schedule_pause(void) {
  uint32_t *gate = stdio_schedule_gate;
  if (!gate) return;
  __atomic_store_n(gate, 1, __ATOMIC_RELEASE);
  waste_wake_word(gate, 1);
  if (gate[2]) {
    int child = fork();
    if (child < 0) __builtin_trap();
    __atomic_store_n(gate + 3, (uint32_t)child, __ATOMIC_RELEASE);
    if (!child) { gate[1] = 1; return; }
  }
  while (!__atomic_load_n(gate + 1, __ATOMIC_ACQUIRE))
    waste_wait_word(gate + 1, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
'''

HEAP = r'''
static unsigned stdio_malloc_fail;
void __waste_stdio_fail_malloc(unsigned count) { stdio_malloc_fail = count; }
uint32_t __waste_stdio_live_bytes(void) {
  if (!heap_enter()) return UINT32_MAX;
  uint32_t total = 0, at = (uint32_t)heap_base, end = (uint32_t)program_break;
  while (at < end) {
    uint32_t tag = (uint32_t)ld32((i32)at), size = tag & ~1U;
    if (size < 32 || size > end - at || (size & 15)) { total = UINT32_MAX; break; }
    if (tag & 1) total += size;
    at += size;
  }
  heap_leave(); return total;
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

    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
             "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib",
             "-isystem", SDK / "usr/include", "-isystem", SDK / "usr/lib/waste/cc/include",
             "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1",
             "-DWASTE_WASM", "-DWASTE_SHARED_LIBC", "-DWASTE_POSIX_IO"]
    listing = run("provider-objects", ["make", "-s", "--no-print-directory", "-C", REPO / "src/aux",
        "LIBC_PROFILE=shared-v1", "--eval=.PHONY: waste-stdio-schedule-objects\n"
        "waste-stdio-schedule-objects:\n\t@printf '%s\\n' $(foreach object,$(LIBC_OBJECTS),\"$(object)\")",
        "waste-stdio-schedule-objects"])
    objects = [Path(line) for line in listing.stdout.splitlines()]
    if not objects or not all(item.is_file() for item in objects):
        raise ValueError("build shared-v1 libc before staging the schedule providers")
    objects = [item for item in objects if not (item.parent.name == "objects" and
               item.stem in {"stdio-streams", "allocator"})]
    stdio = (LIBC / "stdio-streams.c").read_text()
    boundary = "  stdio_admission_leave(admission);\n  int result = 0;\n  for (u32 i = 0; i < count; i++)"
    if stdio.count(boundary) != 1:
        raise ValueError("global flush admission boundary changed; review staged instrumentation")
    stdio = "static void stdio_schedule_pause(void);\n" + stdio.replace(boundary,
        boundary.replace("  int result", "  stdio_schedule_pause();\n  int result")) + GATE
    first = stdio.index("  /* The fork wrapper holds admission")
    last = stdio.index("\n}\n#endif", first)
    unrepaired = stdio[:first] + stdio[last:]
    allocator = (LIBC / "allocator.c").read_text()
    boundary = "void *malloc(size_t size) {\n"
    if allocator.count(boundary) != 1:
        raise ValueError("allocator admission boundary changed; review staged instrumentation")
    allocator = "static unsigned stdio_malloc_fail;\n" + allocator.replace(boundary, boundary +
        "    if (stdio_malloc_fail) { stdio_malloc_fail--; set_errno(12); return NULL; }\n") + HEAP.replace(
            "static unsigned stdio_malloc_fail;\n", "")
    (build / "allocator.c").write_text(allocator)
    run("allocator-compile", [args.cc, *flags, "-I", LIBC, "-c", build / "allocator.c", "-o", build / "allocator.o"])
    for label, source in [("controlled", stdio), ("unrepaired", unrepaired)]:
        (build / (label + ".c")).write_text(source)
        run(label + "-compile", [args.cc, *flags, "-I", LIBC, "-c", build / (label + ".c"), "-o", build / (label + ".o")])
        run(label + "-link", [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table",
            "--export-all", "--allow-undefined", "--no-entry", "--max-memory=4294967296",
            *["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]],
            *objects, build / "allocator.o", build / (label + ".o"), "-o", build / (label + ".so.wasm")])
    run("observer-compile", [args.cc, *flags, "-c", INPUTS / "stdio-fork.c", "-o", build / "observer.o"])
    run("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                        LIBC / "waste-crt.c", "-o", build / "crt.o"])
    run("observer-link", [args.ld, "--shared-memory", "--import-memory", "--import-table", "--export-all",
        "--allow-undefined", "--no-entry", "--max-memory=4294967296", build / "crt.o", build / "observer.o",
        "-o", build / "raw.wasm"])
    provider = build / "controlled.so.wasm"
    rewrite(build / "raw.wasm", provider, build / "observer.wasm")
    check_imports([build / "observer.wasm"], provider)
    script = ('/tmp/stdio-fork.wasm > /tmp/stdio-fork.bin; '
              'printf \'%s\\n\' "$?" > /tmp/stdio-fork.status; '
              '/bin/wast --verbose /tmp/stdio-fork.wast; exit "$?"\n')
    files = [{"path": name, "mode": 420, "source": str(provider)} for name in
             ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]]
    files += [{"path": "/tmp/stdio-fork.wasm", "mode": 493, "source": str(build / "observer.wasm")},
              {"path": "/tmp/stdio-fork.wast", "mode": 420, "source": str(INPUTS / "stdio-fork.wast")}]
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 51, "exitStatus": 0,
                "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
    (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"scope": "vanished peer, closed pinned FILE, surviving flusher fork and snapshot allocation refusal",
              "negative_control": "remove only child snapshot repair", "native": {}}
    for label, expected in [("controlled", "50 PASS, 0 FAIL"), ("unrepaired", "46 PASS, 4 FAIL")]:
        directory = Path(tempfile.mkdtemp(prefix=label + "-run-", dir=build))
        argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
        for file in files:
            source = build / (label + ".so.wasm") if "shared-v1/libc" in file["path"] else file["source"]
            argv += ["--stage-file", file["path"], format(file["mode"], "o"), source]
        result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script, timeout=90)
        if result.returncode != (0 if label == "controlled" else 1) or expected not in result.stdout:
            raise ValueError(f"{label} ownership schedule: {result.returncode}: {result.stdout}{result.stderr}")
        report["native"][label] = {"results": str(directory / "results.json"), "assertions": expected}
    report["sources"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest()
        for path in [LIBC / "stdio-streams.c", LIBC / "allocator.c", INPUTS / "stdio-fork.c", INPUTS / "stdio-fork.wast", Path(__file__)]}
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Stdio fork ownership schedules and unrepaired control passed: {build}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"stdio fork schedules: {error}")
