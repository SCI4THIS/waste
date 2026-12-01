#!/usr/bin/env python3
"""Exercise real C/C++ shared links and compiler destructors through the driver."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from build import REPO, PACKAGE, command, toolchain
from prepare import output_path
from test_runtime import javac_path, run_guest
from wasm_signatures import Reader, inspect
from compiler import linked_tls_size


def dylink_memory_bytes(path):
    inspect(path)
    reader = Reader(path.read_bytes()[8:])
    while reader.at < len(reader.data):
        kind = reader.byte()
        section = Reader(reader.take(reader.integer()))
        if kind != 0 or section.name() != "dylink.0":
            continue
        while section.at < len(section.data):
            subtype = section.byte()
            subsection = Reader(section.take(section.integer()))
            if subtype == 1:
                return subsection.integer()
    raise ValueError("DSO profile fixture has no dylink memory metadata")


def exit_scope_profile(build, config, runner, root):
    output = build / "exit-scope"
    output.mkdir(exist_ok=True)
    inputs = REPO / "src/vfs/root/test/system/java-runtime"
    source = inputs / "exit-scope.c"
    driver = [sys.executable, PACKAGE / "compiler.py", config, "cc", "-O2"]
    for role in ["home", "provider"]:
        command([*driver, "-shared", "-DWASTE_EXIT_SCOPE_" + role.upper(), source,
                 "-o", output / (role + ".wasm")])
    command([*driver, source, "-o", output / "main.wasm"])
    command([*driver, inputs / "finalization-cancel.c", "-o", output / "finalization-cancel.wasm"])
    command([*driver, inputs / "cancellation-fork.c", "-o", output / "cancellation-fork.wasm"])
    files = [("/tmp/exit-scope.wasm", output / "main.wasm", "755"),
             ("/tmp/exit-scope-home.so.wasm", output / "home.wasm", "644"),
             ("/tmp/exit-scope-provider.so.wasm", output / "provider.wasm", "644"),
             ("/tmp/exit-scope.wast", inputs / "exit-scope-runtime.wast", "644"),
             ("/tmp/exit-scope-overlap.wast", inputs / "exit-scope-overlap.wast", "644"),
             ("/tmp/exit-scope-isolated.wast", inputs / "exit-scope-isolated.wast", "644"),
             ("/tmp/exit-scope-termination.wast", inputs / "exit-scope-termination.wast", "644"),
             ("/tmp/finalization-cancel.wasm", output / "finalization-cancel.wasm", "755"),
             ("/tmp/finalization-cancel.wast", inputs / "finalization-cancel.wast", "644"),
             ("/tmp/cancellation-fork.wasm", output / "cancellation-fork.wasm", "755"),
             ("/tmp/cancellation-fork.wast", inputs / "cancellation-fork.wast", "644"),
             ("/tmp/exit-scope-boundary.wast", inputs / "exit-scope-boundary.wast", "644")]
    script = ('status=0; /tmp/exit-scope.wasm > /tmp/exit-scope.bin; '
              'printf \'%s\\n\' "$?" > /tmp/exit-scope-status.txt; '
              '/bin/wast --verbose /tmp/exit-scope.wast || status=$?; '
              '/tmp/exit-scope.wasm overlap > /tmp/exit-scope.bin; '
              'printf \'%s\\n\' "$?" > /tmp/exit-scope-status.txt; '
              '/bin/wast --verbose /tmp/exit-scope-overlap.wast || status=$?; '
              '/tmp/exit-scope.wasm isolated > /tmp/exit-scope.bin; '
              'printf \'%s\\n\' "$?" > /tmp/exit-scope-status.txt; '
              '/bin/wast --verbose /tmp/exit-scope-isolated.wast || status=$?; '
              '/tmp/exit-scope.wasm termination > /tmp/exit-scope.bin; '
              'printf \'%s\\n\' "$?" > /tmp/exit-scope-status.txt; '
              '/bin/wast --verbose /tmp/exit-scope-termination.wast || status=$?; '
              '/tmp/finalization-cancel.wasm > /tmp/exit-scope.bin; '
              'printf \'%s\\n\' "$?" > /tmp/exit-scope-status.txt; '
              '/bin/wast --verbose /tmp/finalization-cancel.wast || status=$?; '
              '/tmp/cancellation-fork.wasm > /tmp/exit-scope.bin; '
              'printf \'%s\\n\' "$?" > /tmp/exit-scope-status.txt; '
              '/bin/wast --verbose /tmp/cancellation-fork.wast || status=$?; '
              '/bin/wast --verbose /tmp/exit-scope-boundary.wast || status=$?; exit "$status"\n')
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 454,
                "exitStatus": 0, "files": [{"path": path, "mode": int(mode, 8), "source": str(source)}
                                          for path, source, mode in files],
                "events": [{"after": "# ", "text": script}]}
    (output / "exit-scope-browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    run = Path(tempfile.mkdtemp(prefix="native-run-", dir=output))
    results = run / "results.json"
    (run / "commands.sh").write_text(script)
    argv = [str(runner), "--vfs-root", str(root), "--timeout-ms", "90000",
            "--result-file", str(results)]
    for path, source, mode in files:
        argv += ["--stage-file", path, mode, str(source)]
    result = subprocess.run([*argv, str(root / "usr/bin/bash"), "--norc"], input=script, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False, timeout=120)
    (output / "native.log").write_text(result.stdout)
    (run / "output.log").write_text(result.stdout)
    if (result.returncode or "53 PASS, 0 FAIL" not in result.stdout or
            "30 PASS, 0 FAIL" not in result.stdout or "35 PASS, 0 FAIL" not in result.stdout or
            "90 PASS, 0 FAIL" not in result.stdout or "80 PASS, 0 FAIL" not in result.stdout or
            "158 PASS, 0 FAIL" not in result.stdout or
            "7 PASS, 0 FAIL" not in result.stdout):
        raise ValueError(f"foreign exit callback/home lifetime: {result.returncode}: {result.stdout}")
    return {"directory": str(output), "results": str(results), "assertions": 453,
            "bytes": 204, "overlap_bytes": 112, "isolated_bytes": 132, "termination_bytes": 352,
            "recancel_bytes": 312, "cancel_fork_bytes": 624}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--ld", default="wasm-ld")
    args = parser.parse_args()
    build = output_path(args.build_dir)
    build.mkdir(parents=True, exist_ok=True)
    report_path = build / "report.json"
    report_path.unlink(missing_ok=True)
    profile = toolchain(build, args)
    config = profile / "compiler.json"
    source = REPO / "src/engine/test/java-runtime/external-jni-unload.c"
    root = REPO / "src/vfs"
    runner = args.runner.resolve(strict=True)
    launcher = root / "usr/bin/java"
    expected = ("Java resumable native unload: destructor once, concurrent reopen, "
                "stale handle rejected, fresh value 73\n")
    observations = {}
    scope = exit_scope_profile(build, config, runner, root)
    empty_target = build / "empty.wasm"
    command([sys.executable, PACKAGE / "compiler.py", config, "cc", "-shared", "-O2",
             REPO / "src/vfs/root/test/system/java-runtime/dso-profile-empty.c", "-o", empty_target])
    empty_bytes = dylink_memory_bytes(empty_target)
    if empty_bytes < 1:
        raise ValueError("data-free DSO has no private identity storage")
    tls_target = build / "tls.wasm"
    command([sys.executable, PACKAGE / "compiler.py", config, "cc", "-shared", "-O2",
             REPO / "src/vfs/root/test/system/java-runtime/dso-profile-tls.c", "-o", tls_target])
    tls = inspect(tls_target)
    if linked_tls_size(tls_target) < 4 or "__wasm_init_tls" not in tls["exports"]:
        raise ValueError("shared driver omitted a nonempty TLS template")
    for language in ("c", "cxx"):
        output = build / language
        output.mkdir(exist_ok=True)
        controller = output / "java-jni-unload.so.wasm"
        target = output / "java-unload-target.so.wasm"
        driver = [sys.executable, PACKAGE / "compiler.py", config]
        command([*driver, "cc", "-shared", "-O2", source, "-o", controller])
        shared = ["-shared"] if language == "c" else ["-Wl,--shared", "-x", "c++",
                  "-std=c++17", "-fno-exceptions", "-fno-rtti"]
        command([*driver, "cc" if language == "c" else "cxx", *shared, "-O2",
                 "-DWASTE_JNI_UNLOAD_TARGET", source, "-o", target])
        info = inspect(target)
        if "libc:atexit" in info["imports"] or "env:atexit" in info["imports"]:
            raise ValueError(f"{language}: shared link left plain atexit unscoped")
        if "__wasm_call_dtors" not in info["exports"] or "libc:__cxa_finalize" not in info["imports"]:
            raise ValueError(f"{language}: shared link omitted compiler destructor finalization")
        command([javac_path(), "--release", "21", "-d", output,
                 REPO / "src/vfs/root/test/aux/java/JavaLoaderUnloadProbe.java"])
        observed = run_guest(runner, root, launcher,
            [("/tmp/JavaLoaderUnloadProbe.class", output / "JavaLoaderUnloadProbe.class"),
             ("/tmp/java-jni-unload.so.wasm", controller),
             ("/tmp/java-unload-target.so.wasm", target)],
            ["-cp", "/tmp", "JavaLoaderUnloadProbe"], expected)
        observations[language] = {"output": observed, "directory": str(output),
                                  "teardown": info["exports"]["__wasm_call_dtors"]}
    application = build / "application.wasm"
    command([sys.executable, PACKAGE / "compiler.py", config, "cc", "-O2",
             REPO / "src/vfs/root/test/system/java-runtime/dso-profile-main.c", "-o", application])
    result = subprocess.run([str(runner), "--vfs-root", str(root), str(application)],
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
    if result.returncode or result.stdout != "DSO profile application CRT\n":
        raise ValueError(f"application CRT regression: {result.returncode}: {result.stdout}")
    report_path.write_text(json.dumps({"profile": str(profile), "native": observations,
                                      "tls_bytes": linked_tls_size(tls_target),
                                      "empty_module_bytes": empty_bytes,
                                      "exit_scope": scope,
                                      "application": result.stdout}, indent=2) + "\n")
    print(f"C/C++ DSO compiler profile and application CRT passed: {report_path}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
        sys.exit(f"DSO compiler profile: {error}")
