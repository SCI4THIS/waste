#!/usr/bin/env python3
"""Compile the guest provider sources as native ELF and record search order."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess

REPO = Path(__file__).resolve().parents[4]


def reference(output: Path) -> dict:
    output = output.resolve()
    if not output.is_relative_to(REPO / "build"):
        raise ValueError("Native reference outputs must be below build/")
    output.mkdir(parents=True, exist_ok=True)
    cc = os.environ.get("HOST_CC", "cc")
    provider = REPO / "src/vfs/root/test/system/java-runtime/lookup-scope-provider.c"
    observer = REPO / "src/engine/test/java-runtime/lookup-order-host.c"
    dependencies = {"leaf": [], "deep": ["leaf"], "left": ["deep"],
                    "right": ["leaf"], "top": ["left", "right"], "unrelated": []}
    commands = []

    def run(argv: list[str]) -> str:
        commands.append(argv)
        result = subprocess.run(argv, check=True, capture_output=True, text=True)
        return result.stdout

    for role, needed in dependencies.items():
        soname = "lookup-scope-" + role + ".so.wasm"
        run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-attributes", "-shared", "-fPIC",
             "-DSCOPE_" + role.upper(), str(provider), "-Wl,-soname," + soname,
             "-Wl,-rpath," + str(output), "-Wl,--no-as-needed", "-L" + str(output),
             *("-l:lookup-scope-" + name + ".so.wasm" for name in needed),
             "-o", str(output / soname)])
    binary = output / "lookup-order-host"
    run([cc, "-O2", "-Wall", "-Wextra", "-Werror", str(observer), "-ldl", "-o", str(binary)])
    cases = {name: json.loads(run([str(binary), str(output), name])) for name in
             ["fresh", "promotion", "earlier-left", "earlier-right-local", "earlier-unrelated"]}
    # The native reference validates the independently authored guest oracle;
    # assertions about guest behavior remain entirely in the canonical WAST.
    wast = REPO / "src/vfs/root/test/system/java-runtime/zero-lookup-global-order.wast"
    expected = {int(index): int(value) for index, value in re.findall(
        r'\(invoke \$lookup "value" \(i32.const (\d+)\)\) \(i32.const (\d+)\)', wast.read_text())}
    indices = {"fresh": [1, 2, 3], "promotion": [9, 10, 11, 13, 14],
               "earlier-left": [20, 21, 22], "earlier-right-local": [28, 29, 30],
               "earlier-unrelated": [39, 40, 37]}
    for name, positions in indices.items():
        if cases[name][:len(positions)] != [expected[index] for index in positions]:
            raise ValueError("Native search order disagrees with canonical guest expectations: " + name)
    if cases["earlier-unrelated"][5] != expected[38]:
        raise ValueError("Native data search order disagrees with guest expectations")
    relocation_provider = REPO / "src/vfs/root/test/system/java-runtime/relocation-provider.c"
    relocation_observer = REPO / "src/engine/test/java-runtime/lookup-relocation-host.c"
    relocation_root = REPO / "src/vfs/root/test/system/java-runtime/relocation-root.h"
    relocation_wast = REPO / "src/vfs/root/test/system/java-runtime/zero-lookup-relocation.wast"
    for role in ["provider", "rogue", "consumer", "minimal", "breadth", "bad-data", "bad-function"]:
        soname = "reloc-" + role + ".so.wasm"
        run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-attributes", "-shared", "-fPIC",
             "-DRELOC_" + ("CONSUMER" if role == "minimal" else role.upper().replace("-", "_")),
             *(["-DRELOC_MINIMAL"] if role == "minimal" else []), str(relocation_provider),
             "-Wl,-soname," + soname, "-Wl,-rpath," + str(output),
             "-Wl,--no-as-needed", "-L" + str(output),
             *([] if role in {"provider", "rogue"} else
               ["-l:lookup-scope-top.so.wasm"] if role == "breadth" else ["-l:reloc-provider.so.wasm"]),
             "-o", str(output / soname)])
    shutil.copyfile(output / "reloc-consumer.so.wasm", output / "reloc-consumer-later.so.wasm")
    relocation_binary = output / "lookup-relocation-host"
    run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-rdynamic",
         str(relocation_observer), "-ldl", "-o", str(relocation_binary)])
    relocations = {name: json.loads(run([str(relocation_binary), str(output), name]))
                   for name in ["minimal", "local", "global", "missing", "promotion", "breadth"]}
    relocation_expected = {int(index): int(value) for index, value in re.findall(
        r'\(invoke \$lookup "value" \(i32.const (\d+)\)\) \(i32.const (\d+)\)', relocation_wast.read_text())}
    for name, start in [("minimal", 0), ("local", 6), ("global", 37), ("missing", 72), ("promotion", 81), ("breadth", 97)]:
        if relocations[name] != [relocation_expected[start + i] for i in range(len(relocations[name]))]:
            raise ValueError("Native relocation behavior disagrees with canonical guest expectations: " + name)
    group_provider = REPO / "src/vfs/root/test/system/java-runtime/group-provider.c"
    group_paths = group_provider.with_name("group-paths.h")
    group_observer = REPO / "src/engine/test/java-runtime/lookup-group-host.c"
    group_wast = group_provider.with_name("zero-lookup-group.wast")
    group_binary = output / "lookup-group-host"
    run([cc, "-O2", "-Wall", "-Wextra", "-Werror", str(group_observer), "-ldl", "-o", str(group_binary)])
    groups = {}
    for case in ["fresh", "replacement"]:
        directory = output / ("group-" + case)
        if directory.exists():
            shutil.rmtree(directory)
        directory.mkdir()
        for role in ["alpha", "beta", "replacement", "declared"]:
            soname = "group-" + role + ".so.wasm"
            run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-attributes", "-shared", "-fPIC",
                 "-DGROUP_" + role.upper(), str(group_provider), "-Wl,-soname," + soname,
                 "-Wl,-rpath," + str(directory), "-Wl,--no-as-needed", "-L" + str(directory),
                 *(["-l:group-alpha.so.wasm", "-l:group-beta.so.wasm"] if role == "declared" else []),
                 "-o", str(directory / soname)])
        groups[case] = json.loads(run([str(group_binary), str(directory), case]))
    group_expected = {int(index): int(value, 0) for index, value in re.findall(
        r'\(invoke \$lookup "value" \(i32.const (\d+)\)\) \(i32.const (0x[0-9a-fA-F]+|\d+)\)', group_wast.read_text())}
    # ELF sibling constructor order may differ. Compare binding, identity,
    # constructor count and fresh-instance bytes, without imposing that order.
    for case, final_index in [("fresh", 6), ("replacement", 43)]:
        if groups[case] != [group_expected[i] for i in [1, 2, 3, 7, final_index]]:
            raise ValueError("Native group preparation disagrees with guest expectations: " + case)
    report = {"format": 1, "scope": "Native ELF global search order, not guest unload semantics",
              "compiler": subprocess.check_output([cc, "--version"], text=True).splitlines()[0],
              "libc": platform.libc_ver(), "cases": cases, "relocations": relocations,
              "groups": groups, "commands": commands,
              "sources": {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest()
                          for path in [provider, observer, wast, Path(__file__), relocation_provider,
                                       relocation_observer, relocation_root, relocation_wast,
                                       group_provider, group_paths, group_observer, group_wast]},
              "artifacts": {str(path.relative_to(output)): hashlib.sha256(path.read_bytes()).hexdigest()
                            for path in [binary, *(output / ("lookup-scope-" + role + ".so.wasm")
                                                   for role in dependencies), relocation_binary,
                                         *(output / ("reloc-" + role + ".so.wasm") for role in
                                           ["provider", "rogue", "consumer", "minimal", "breadth", "consumer-later", "bad-data", "bad-function"]),
                                         group_binary, *sorted(output.glob("group-*/*.so.wasm"))]}}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


if __name__ == "__main__":
    print(json.dumps(reference(REPO / "build/aux/java/zero/lookup-probes/host-reference"), indent=2))
