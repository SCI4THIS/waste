#!/usr/bin/env python3
"""Stage pinned upstream pthread/JDK tests and execute their original expectations.

Source acquisition is explicit: supply the archive documented in upstream-tests.md.
This runner never downloads sources or writes into a dependency checkout.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

REPO = Path(__file__).resolve().parents[4]
JAVA = REPO / "src/aux/java"
sys.path.insert(0, str(JAVA))
from test_runtime import javac_path


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--run", action="store_true")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must stay below repository build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "report.json").write_text(json.dumps({"passed": False, "state": "preparing"}) + "\n")
    policy = json.loads((JAVA / "upstream-tests.json").read_text())
    archive = args.archive.resolve(strict=True)
    if digest(archive) != policy["ltp"]["archive_sha256"]:
        parser.error("LTP archive differs from the reviewed source pin")
    staged = build / "source"
    staged.mkdir(exist_ok=True)
    with tarfile.open(archive) as source_tar:
        source_tar.extractall(staged, filter="data")
    ltp = staged / ("ltp-" + policy["ltp"]["revision"])
    posix = ltp / "testcases/open_posix_testsuite"
    adapted = build / "adapted-posix"
    shutil.copytree(posix, adapted, dirs_exist_ok=True)
    patch = JAVA / "upstream-posix-wasm.patch"
    subprocess.run(["patch", "--batch", "-p1", "-i", str(patch)], cwd=adapted, check=True)
    pins = json.loads((JAVA / "sources.json").read_text())["sources"]
    jdk = REPO / pins["jdk21u"]["path"]
    revision = subprocess.check_output(["git", "-C", str(jdk), "rev-parse", "HEAD"], text=True).strip()
    if revision != pins["jdk21u"]["revision"]:
        parser.error("OpenJDK checkout differs from the reviewed source pin")
    java_source = build / "jdk-tests"
    java_source.mkdir(exist_ok=True)
    shutil.copy2(jdk / "LICENSE", java_source / "LICENSE")
    commands = []
    report = {"format": 1, "scope": "Six Open POSIX and two standalone jtreg main tests; no full POSIX/jtreg certification claim",
              "policy": policy, "jdk_revision": revision, "commands": commands,
              "sources": {str(patch.relative_to(REPO)): digest(patch)}, "artifacts": {}, "passed": False}
    environment = os.environ.copy()
    environment.setdefault("ASAN_OPTIONS", "detect_leaks=0")
    environment.setdefault("UBSAN_OPTIONS", "halt_on_error=1")

    def run(label: str, argv: list, *, input_text=None, timeout=300):
        result = subprocess.run([str(v) for v in argv], cwd=REPO, env=environment,
                                input=input_text, text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=timeout)
        (build / (label + ".log")).write_text(result.stdout)
        commands.append({"label": label, "argv": [str(v) for v in argv], "status": result.returncode})
        if result.returncode:
            raise RuntimeError(f"{label}: {result.stdout}")
        return result

    try:
        files = []
        cases = []
        driver = [sys.executable, JAVA / "zero/compiler.py", REPO / "build/aux/java/zero/toolchain/compiler.json", "cc"]
        for case in policy["ltp"]["cases"]:
            source = adapted / "conformance/interfaces" / case
            original = posix / "conformance/interfaces" / case
            label = case.removesuffix(".c").replace("/", "-")
            executable = build / (label + ".wasm")
            flags = ["-std=c11", "-O2", "-Dtest_main=main", "-I", posix / "include"]
            run(label + "-compile", [*driver, *flags, source, "-o", executable])
            host = build / (label + "-host")
            run(label + "-host-compile", ["cc", "-pthread", "-D_POSIX_C_SOURCE=200809L", *flags, source, "-o", host])
            run(label + "-host", [host])
            guest = "/tmp/upstream-" + str(len(cases)) + ".wasm"
            files.append({"path": guest, "mode": 0o755, "source": str(executable)})
            cases.append({"upstream": case, "command": guest, "expected_status": 0})
            report["sources"][str(source.relative_to(REPO))] = digest(source)
            report["sources"][str(original.relative_to(REPO))] = digest(original)
            assertions = source.parent / "assertions.xml"
            report["sources"][str(assertions.relative_to(REPO))] = digest(assertions)
            report["artifacts"][str(executable.relative_to(REPO))] = digest(executable)
        javac = Path(javac_path()).resolve()
        for case in policy["jdk"]["cases"]:
            original = jdk / "test/jdk" / case
            source = java_source / original.name
            shutil.copy2(original, source)
            run(source.stem + "-compile", [javac, "--release", "21", "-d", java_source, source])
            run(source.stem + "-host", [javac.parent / "java", "-cp", java_source, source.stem])
            compiled = java_source / (source.stem + ".class")
            for product in java_source.glob(source.stem + "*.class"):
                files.append({"path": "/tmp/" + product.name, "mode": 0o644, "source": str(product)})
            cases.append({"upstream": case, "command": "/usr/bin/java -cp /tmp " + source.stem, "expected_status": 0})
            report["sources"][str(original.relative_to(REPO))] = digest(source)
            report["artifacts"][str(compiled.relative_to(REPO))] = digest(compiled)
        wast = REPO / "src/vfs/root/test/system/java-runtime/upstream-conformance.wast"
        files.append({"path": "/tmp/upstream-conformance.wast", "mode": 0o644, "source": str(wast)})
        script = ""
        for i, case in enumerate(cases):
            script += (case["command"] + f" > /tmp/upstream-{i}.out 2>&1; "
                       f"printf '%s\\n' \"$?\" > /tmp/upstream-{i}.status; cat /tmp/upstream-{i}.out; ")
        script += '/bin/wast --verbose /tmp/upstream-conformance.wast; exit "$?"\n'
        scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 9,
                    "hostTimeoutMs": 300000, "exitStatus": 0, "files": files,
                    "events": [{"after": "# ", "text": script}]}
        (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
        report["cases"] = cases
        for path in [posix / "COPYING", posix / "include/posixtest.h", JAVA / "upstream-tests.json", wast, Path(__file__)]:
            report["sources"][str(path.relative_to(REPO))] = digest(path)
        if args.run:
            results = Path(tempfile.mkdtemp(prefix="native-run-", dir=build)) / "results.json"
            argv = [args.runner.resolve(), "--vfs-root", REPO / "src/vfs", "--timeout-ms", "300000", "--result-file", results]
            for file in files:
                argv += ["--stage-file", file["path"], format(file["mode"], "o"), file["source"]]
            run("native", [*argv, REPO / "src/vfs/usr/bin/bash", "--norc"], input_text=script)
            observed = json.loads(results.read_text())
            if observed["passed"] != 8 or observed["total"] != 8 or observed["exitStatus"] != 0:
                raise RuntimeError("upstream result/status matrix is incomplete")
            report["native_results"] = str(results)
            report["passed"] = True
        print(f"Upstream conformance: {len(cases)} original test bodies/expectations staged; native={report['passed']}; {build / 'report.json'}")
    finally:
        (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
