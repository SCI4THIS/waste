#!/usr/bin/env python3
"""Compile and run late-loaded TLS with already suspended pthread peers."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from build import REPO, PACKAGE, command, toolchain
from compiler import linked_tls_size
from prepare import output_path
from wasm_signatures import inspect
from test_runtime import javac_path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--ld", default="wasm-ld")
    args = parser.parse_args()
    output = output_path(args.build_dir)
    output.mkdir(parents=True, exist_ok=True)
    report = output / "report.json"
    report.unlink(missing_ok=True)
    config = toolchain(output, args) / "compiler.json"
    inputs = REPO / "src/vfs/root/test/system/java-runtime"
    driver = [sys.executable, PACKAGE / "compiler.py", config]
    library = output / "late-tls.so.wasm"
    application = output / "late-tls.wasm"
    command([*driver, "cxx", "-shared", "-x", "c++", "-std=c++17", "-fno-exceptions",
             "-fno-rtti", "-O2", "-DWASTE_LATE_TLS_DSO", inputs / "late-tls.c", "-o", library])
    command([*driver, "cc", "-O2", inputs / "late-tls.c", "-o", application])
    controller = output / "late-tls-jni.so.wasm"
    command([*driver, "cc", "-shared", "-O2", "-DWASTE_LATE_TLS_JNI",
             inputs / "late-tls.c", "-o", controller])
    command([javac_path(), "--release", "21", "-d", output,
             REPO / "src/vfs/root/test/aux/java/JavaLateTlsProbe.java"])
    info = inspect(library)
    if linked_tls_size(library) < 4 or "__wasm_init_tls" not in info["exports"]:
        raise ValueError("compiled late TLS fixture lost its TLS template")
    files = [("/tmp/late-tls.wasm", application, "755"),
             ("/tmp/late-tls.so.wasm", library, "644"),
             ("/tmp/late-tls.wast", inputs / "late-tls.wast", "644"),
             ("/tmp/late-tls-jni.so.wasm", controller, "644"),
             ("/tmp/JavaLateTlsProbe.class", output / "JavaLateTlsProbe.class", "644")]
    script = ('/tmp/late-tls.wasm > /tmp/late-tls.bin; '
              'printf \'%s\\n\' "$?" > /tmp/late-tls.status; '
              '/bin/wast --verbose /tmp/late-tls.wast || exit "$?"; '
              '/usr/bin/java -cp /tmp JavaLateTlsProbe; exit "$?"\n')
    expected = "Java late TLS: existing peers isolated, new thread initialized, reload reset\n"
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 14,
                "hostTimeoutMs": 240000,
                "exitStatus": 0, "files": [{"path": path, "mode": int(mode, 8), "source": str(source)}
                                          for path, source, mode in files],
                "events": [{"after": "# ", "text": script}], "contains": [expected.strip()]}
    (output / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    run = Path(tempfile.mkdtemp(prefix="native-run-", dir=output))
    results = run / "results.json"
    argv = [str(args.runner.resolve(strict=True)), "--vfs-root", str(REPO / "src/vfs"),
            "--timeout-ms", "180000", "--result-file", str(results)]
    for path, source, mode in files:
        argv += ["--stage-file", path, mode, str(source)]
    result = subprocess.run([*argv, str(REPO / "src/vfs/usr/bin/bash"), "--norc"],
                            input=script, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=210, check=False)
    (output / "native.log").write_text(result.stdout)
    if result.returncode or "13 PASS, 0 FAIL" not in result.stdout or expected not in result.stdout:
        raise ValueError(f"late TLS probe: {result.returncode}: {result.stdout}")
    report.write_text(json.dumps({"assertions": 13, "tls_bytes": linked_tls_size(library),
                                  "library": str(library), "application": str(application),
                                  "native_results": str(results), "java": expected.strip()}, indent=2) + "\n")
    print(f"Compiled late TLS pthread probe passed: {report}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"late TLS: {error}")
