#!/usr/bin/env python3
"""Force descriptor completion before FILE publication across a peer fork."""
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
static uint32_t *stdio_io_gate;
static unsigned stdio_io_mode;
void __waste_stdio_io_schedule_set(uint32_t *gate, unsigned mode) {
  stdio_io_gate = gate; stdio_io_mode = mode;
}
static void stdio_io_pause(unsigned operation) {
  uint32_t *gate = stdio_io_gate;
  unsigned selected = stdio_io_mode == 7 || stdio_io_mode == 9 ? 0 :
      stdio_io_mode == 3 ? WASTE_IO_WRITE : stdio_io_mode == 4 || stdio_io_mode == 5 ? WASTE_IO_SEEK : WASTE_IO_READ;
  if (!gate || operation != selected) return;
  __atomic_store_n(gate, 1, __ATOMIC_RELEASE);
  waste_wake_word(gate, 1);
  if (stdio_io_mode == 6) {
    int child = fork();
    if (child < 0) __builtin_trap();
    if (!child) { stdio_io_gate = NULL; return; }
    __atomic_store_n(gate + 2, (uint32_t)child, __ATOMIC_RELEASE);
    waste_wake_word(gate + 2, 1);
  }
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
        "LIBC_PROFILE=shared-v1", "--eval=.PHONY: waste-stdio-io-objects\n"
        "waste-stdio-io-objects:\n\t@printf '%s\\n' $(foreach object,$(LIBC_OBJECTS),\"$(object)\")", "waste-stdio-io-objects"])
    objects = [Path(line) for line in listing.stdout.splitlines()]
    if not objects or not all(path.is_file() for path in objects):
        raise ValueError("build shared-v1 libc before staging schedule providers")
    objects = [path for path in objects if not (path.parent.name == "objects" and path.stem == "stdio-streams")]
    source = (LIBC / "stdio-streams.c").read_text()
    source = "static void stdio_io_pause(unsigned);\n" + source
    for marker, operation in [
        ("      WASTE_CANCEL_POINT_BEGIN();\n      int status = stdio_kernel_io_result(WASTE_IO_READ", "0"),
        ("      WASTE_CANCEL_POINT_END();\n      i64 received", "WASTE_IO_READ"),
        ("      state_enter();\n      i64 written", "WASTE_IO_WRITE"),
        ("    state_enter();\n    i64 result = file_io_finish(file, status);", "WASTE_IO_SEEK")]:
        if source.count(marker) != 1:
            raise ValueError("I/O publication boundary changed; review staged instrumentation: " + marker)
        source = source.replace(marker, " " * (len(marker) - len(marker.lstrip())) +
                                "stdio_io_pause(" + operation + ");\n" + marker, 1)
    source += GATE
    marker = "    file_io_after_fork(file, survivor);\n"
    if source.count(marker) != 1:
        raise ValueError("child I/O-result recovery changed; review receipt-discard control")
    variants = [
        ("controlled", source), ("unrepaired", source.replace(marker,
            "    if (file->io_owner != survivor) file->io_operation = 0;\n", 1))]
    for label, content in variants:
        (build / (label + ".c")).write_text(content)
        run(label + "-compile", [args.cc, *flags, "-I", LIBC, "-c", build / (label + ".c"), "-o", build / (label + ".o")])
        run(label + "-link", [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table", "--export-all",
            "--allow-undefined", "--no-entry", "--max-memory=4294967296",
            *["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]],
            *objects, build / (label + ".o"), "-o", build / (label + ".so.wasm")])
    run("observer-compile", [args.cc, *flags, "-c", INPUTS / "stdio-io-fork.c", "-o", build / "observer.o"])
    run("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                        LIBC / "waste-crt.c", "-o", build / "crt.o"])
    run("observer-link", [args.ld, "--shared-memory", "--import-memory", "--import-table", "--export-all", "--allow-undefined",
        "--no-entry", "--max-memory=4294967296", build / "crt.o", build / "observer.o", "-o", build / "raw.wasm"])
    provider = build / (variants[0][0] + ".so.wasm")
    rewrite(build / "raw.wasm", provider, build / "observer.wasm")
    check_imports([build / "observer.wasm"], provider)
    files = [{"path": name, "mode": 420, "source": str(provider)} for name in
             ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]]
    files += [{"path": "/tmp/stdio-io-fork.wasm", "mode": 493, "source": str(build / "observer.wasm")},
              {"path": "/tmp/stdio-io-fork.wast", "mode": 420, "source": str(INPUTS / "stdio-io-fork.wast")}]
    script = "".join(f'/tmp/stdio-io-fork.wasm {mode} > /tmp/stdio-io-fork.bin; '
                     'printf \'%s\\n\' "$?" > /tmp/stdio-io-fork.status; '
                     '/bin/wast --verbose /tmp/stdio-io-fork.wast; ' for mode in range(10)) + 'exit "$?"\n'
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 221, "exitStatus": 0,
                "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
    (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"scope": "ten I/O-result fork schedules: read/EOF/errors, write error, seek, caller fork, unfinished requests and cancellation", "native": {}}
    for label, _ in variants:
        directory = Path(tempfile.mkdtemp(prefix=label + "-", dir=build))
        argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
        for file in files:
            value = build / (label + ".so.wasm") if "shared-v1/libc" in file["path"] else file["source"]
            argv += ["--stage-file", file["path"], format(file["mode"], "o"), value]
        result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script, timeout=90)
        passes = result.stdout.count("22 PASS, 0 FAIL")
        # Failed seek and unfinished/caller-owned continuations remain correct
        # in the control; six completed peer operations must expose lost state.
        if result.returncode or result.stdout.count("WAST:") != 10 or passes != (10 if label == "controlled" else 4):
            raise ValueError(f"{label}: {result.stdout}{result.stderr}")
        report["native"][label] = {"results": str(directory / "results.json"), "output": result.stdout}
    paths = [LIBC / "stdio-streams.c", SDK / "usr/include/waste/abi/io.h", REPO / "src/engine/guest_posix.c",
             INPUTS / "stdio-io-fork.c", INPUTS / "stdio-io-fork.wast", Path(__file__)]
    report["sources"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    artifacts = [*objects, *(build / (label + ".so.wasm") for label, _ in variants), build / "observer.wasm"]
    report["artifacts"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in artifacts}
    report["runner_sha256"] = hashlib.sha256(args.runner.read_bytes()).hexdigest()
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Stdio I/O fork ownership schedules passed: {build}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"stdio I/O fork schedules: {error}")
