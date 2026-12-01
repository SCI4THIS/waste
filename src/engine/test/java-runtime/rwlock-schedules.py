#!/usr/bin/env python3
"""Force rwlock handoff/timeout races in staged providers, with a negative control."""
from pathlib import Path
import argparse
import json
import os
import re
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
static void schedule_boundary(uint32_t *gate,unsigned stage) {
    if(!gate)return;
    __atomic_store_n(gate+stage,1,__ATOMIC_RELEASE);waste_wake_word(gate+stage,1);
    while(!__atomic_load_n(gate+stage+1,__ATOMIC_ACQUIRE))waste_wait_word(gate+stage+1,0,WASTE_WAIT_CLOCK_NONE,0);
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=shutil.which("wasm-ld") or str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--run", action="store_true")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must stay beneath build/")
    build.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    commands = []
    report = {"scope": "Staged scheduling gates over the production rwlock algorithm; negative provider deliberately omits durable early grants", "commands": commands}

    def command(label, argv, required=True, **kwargs):
        result = subprocess.run([str(v) for v in argv], cwd=REPO, env=env, text=True, capture_output=True, **kwargs)
        (build / (label + ".log")).write_text(result.stdout + result.stderr)
        commands.append({"label": label, "status": result.returncode, "required": required})
        if required and result.returncode:
            raise RuntimeError(label + ": " + result.stdout + result.stderr)
        return result

    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-ffreestanding", "-fno-builtin",
             "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib", "-isystem", SDK / "usr/include",
             "-isystem", SDK / "usr/lib/waste/cc/include", "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1"]
    exports = ["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]]
    provider = SDK / "lib/waste/shared-v1/libc.so.wasm"
    try:
        command("observer-compile", [args.cc, *flags, "-c", INPUTS / "rwlock-schedule.c", "-o", build / "observer.o"])
        command("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                REPO / "src/aux/libc/waste-crt.c", "-o", build / "crt.o"])
        command("observer-link", [args.ld, "--no-entry", "--import-memory", "--import-table", "--experimental-pic",
                "--unresolved-symbols=import-dynamic", "--shared-memory", "--max-memory=2147483648", "--export=_start", "--export=main",
                "--export=__heap_base", "--export=__data_end", "--export=__stack_pointer", "--global-base=327680", "--table-base=1024",
                *exports, build / "observer.o", build / "crt.o", "-o", build / "observer.raw.wasm"])
        rewrite(build / "observer.raw.wasm", provider, build / "observer.wasm")
        check_imports([build / "observer.wasm"], provider)
        source = (REPO / "src/aux/libc/rwlock.c").read_text()
        source = source.replace("static int lock_rw(", GATE + "\nstatic int lock_rw(", 1)
        marker = "    unsigned index=WASTE_THREAD_MAX;"
        if source.count(marker) != 1:
            raise RuntimeError("missing unique admission marker")
        source = source.replace(marker, "    uint32_t *schedule=(uint32_t *)(uintptr_t)lock->_reserved;\n" + marker)
        for marker, stage in [("RWLOCK_PARK_BOUNDARY", 0), ("RWLOCK_COMPLETION_BOUNDARY", 2), ("RWLOCK_RETURN_BOUNDARY", 4)]:
            needle = "    /* " + marker + ":"
            if source.count(needle) != 1:
                raise RuntimeError("missing unique " + marker)
            source = source.replace(needle, f"    schedule_boundary(schedule,{stage});\n" + needle)
        needle = "        __atomic_store_n(&waiter->state,result,__ATOMIC_RELEASE);\n        if(waste_wake_word(&waiter->state,1)<0)__builtin_trap();"
        if source.count(needle) != 1:
            raise RuntimeError("missing unique durable grant")
        negative = source.replace(needle, "        if(waste_wake_word(&waiter->state,1)>0)__atomic_store_n(&waiter->state,result,__ATOMIC_RELEASE);")
        objects = sorted((REPO / "build/aux/libc/shared-v1/objects").rglob("*.o"))
        if not any(p.name == "rwlock.o" for p in objects):
            raise RuntimeError("build shared-v1 libc first")
        objects = [p for p in objects if p.name != "rwlock.o"] + [REPO / "build/aux/libc/shared-v1/llvm-math/math.o"]
        for label, text in [("controlled", source), ("lost-grant", negative)]:
            (build / (label + ".c")).write_text(text)
            command(label + "-compile", [args.cc, *flags, "-I", REPO / "src/aux/libc", "-c", build / (label + ".c"), "-o", build / (label + ".o")])
            command(label + "-link", [args.ld, "--shared", "--import-memory", "--import-table", "--export-all", "--allow-undefined", "--no-entry",
                    "--shared-memory", "--max-memory=4294967296", *exports, *objects, build / (label + ".o"), "-o", build / (label + ".so.wasm")])
        count = (INPUTS / "rwlock-schedule.wast").read_text().count("(assert_return")
        scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": count + 1, "exitStatus": 0,
                    "files": [{"path": path, "mode": 420, "source": str(build / "controlled.so.wasm")}
                              for path in ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]]}
        scenario["files"] += [{"path": "/tmp/rwlock-schedule.wasm", "mode": 493, "source": str(build / "observer.wasm")},
                              {"path": "/tmp/rwlock-schedule.wast", "mode": 420, "source": str(INPUTS / "rwlock-schedule.wast")}]
        script = '/tmp/rwlock-schedule.wasm > /tmp/rwlock-schedule.bin; printf \'%s\\n\' "$?" > /tmp/rwlock-schedule-status.txt; /bin/wast --verbose /tmp/rwlock-schedule.wast; exit "$?"\n'
        scenario["events"] = [{"after": "# ", "text": script}]
        (build / "rwlock-schedule-browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
        if args.run:
            for label in ["controlled", "lost-grant"]:
                directory = Path(tempfile.mkdtemp(prefix=label + "-run-", dir=build))
                (directory / "commands.sh").write_text(script)
                argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
                for entry in scenario["files"]:
                    selected = build / (label + ".so.wasm") if "shared-v1/libc" in entry["path"] else entry["source"]
                    argv += ["--stage-file", entry["path"], format(entry["mode"], "o"), selected]
                result = command(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script)
                match = re.search(r"WAST: (\d+) PASS, (\d+) FAIL, (\d+) total", result.stdout)
                if not match or int(match[3]) != count or result.returncode != (0 if label == "controlled" else 1):
                    raise RuntimeError(label + " did not complete its assertion corpus: " + result.stdout + result.stderr)
                if (int(match[2]) == 0) != (label == "controlled"):
                    raise RuntimeError(label + " did not distinguish the negative control")
                report[label] = {"passed": int(match[1]), "failed": int(match[2]), "results": str(directory / "results.json")}
        print("Rwlock controlled schedules and detected lost-grant negative control:", build)
    finally:
        (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
