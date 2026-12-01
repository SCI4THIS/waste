"""Compare executable and DSO forward bindings with native ELF."""
import argparse
import json
import os
import struct
import subprocess
import sys
from pathlib import Path

from build import REPO, Reader, inspect, lookup_got_imports, lookup_needed_libraries

WEAK_ROLES = {"strong": ["-DREQUIRE_OPTIONAL"], "consumer": [], "provider": ["-DPROVIDE_OPTIONAL"]}


def run(*args, **options):
    return subprocess.run(args, check=True, **options)


def executable_probe(output, prefix, config, env, providers, source, runner, reference, startup=False):
    stem = f"{prefix}-{'startup' if startup else 'exec'}"
    obj = output / (stem + ".o")
    binary = output / (stem + ".wasm")
    direct = providers[:2] if startup else providers
    run(config["cc"], *config["flags"], "-O2", "-Wall", "-Wextra", "-Werror",
        *(["-DFORWARD_STARTUP"] if startup else []), "-c", source, "-o", obj)
    run(config["ld"], "--Bdynamic", "--import-memory", "--import-table", "--export=_start",
        "--export=__stack_pointer", "--export=__heap_base", "--export=__data_end",
        *(["--export=forward_data"] if startup else []),
        "--allow-undefined", *([] if prefix == "legacy" else ["--shared-memory", "--max-memory=4294967296"]),
        obj, *direct, "-o", binary, env=env)
    got = {"GOT.func:forward_fn": [127, 1]}
    if not startup:
        got["GOT.mem:executable_data"] = [127, 1]
    if (lookup_needed_libraries(binary) != [path.name for path in direct] or
            not inspect(binary)["imports"].get("env:forward_fn") or
            lookup_got_imports(binary) != got):
        raise ValueError(f"{stem} lost its linker dependencies or GOT imports")
    libdir = "/usr/lib/" if prefix == "legacy" else "/usr/lib/waste/shared-v1/"
    argv = ["--vfs-root", str(REPO / "src/vfs")]
    for path in providers:
        argv.extend(["--stage-file", libdir + path.name, "644", str(path)])
    observed = run(runner, *argv, binary, stdout=subprocess.PIPE).stdout
    if observed != reference:
        raise ValueError(f"{stem} executable binding disagrees with native ELF: {observed.hex()}")
    (output / (stem + ".bin")).write_bytes(observed)
    print(f"PASS {stem} executable NEEDED, data and function bindings agree with ELF")


def build_provider(config, env, legacy, source, directory, stem, defines, dependencies=()):
    obj, wasm = directory / (stem + ".o"), directory / (stem + ".so.wasm")
    run(config["cc"], *config["flags"], "-O2", "-Wall", "-Wextra", "-Werror",
        *defines, "-c", source, "-o", obj)
    run(config["ld"], "--shared", "--import-memory", "--import-table", "--export-all",
        "--allow-undefined", "--soname=" + stem,
        *([] if legacy else ["--shared-memory", "--max-memory=4294967296"]),
        obj, *dependencies, "-o", wasm, env=env)
    return wasm


def weak_imports(path):
    reader = Reader(path.read_bytes()[8:])
    result = {}
    while reader.at < len(reader.data):
        kind = reader.byte()
        section = Reader(reader.take(reader.integer()))
        if kind or section.name() != "dylink.0":
            continue
        while section.at < len(section.data):
            kind = section.byte()
            subsection = Reader(section.take(section.integer()))
            if kind != 4:
                continue
            for _ in range(subsection.integer()):
                key = (subsection.name(), subsection.name())
                flags = subsection.integer()
                if key in result:
                    raise ValueError("duplicate test import metadata")
                result[key] = flags
            if subsection.at != len(subsection.data):
                raise ValueError("trailing test import metadata")
    return result


def weak_probe(output, config, config_path, env, prefix, tests, runner, reference):
    providers = output / prefix
    argv = ["--vfs-root", str(REPO / "src/vfs")]
    expected = {("env", "optional_data"): 17, ("env", "optional_function"): 17}
    for role, defines in WEAK_ROLES.items():
        provider = build_provider(config, env, prefix == "legacy", tests / "weak-link-provider.c",
                                  providers, "weak-link-" + role, defines)
        if weak_imports(provider) != (expected if role == "consumer" else {}):
            raise ValueError(f"{provider} lost the compiler's weak/strong metadata distinction")
        if role != "provider" and lookup_got_imports(provider) != {
            "GOT.mem:optional_data": [127, 1], "GOT.func:optional_function": [127, 1]
        }:
            raise ValueError(f"{provider} lost its optional function and data address relocations")
        argv.extend(["--stage-file", "/tmp/" + provider.name, "644", str(provider)])
    binary = output / f"{prefix}-weak.wasm"
    run(sys.executable, Path(__file__).with_name("compiler.py"), config_path, "cc",
        "-O2", "-Wall", "-Wextra", "-Werror", tests / "weak-link-probe.c", "-o", binary)
    observed = run(runner, *argv, binary, stdout=subprocess.PIPE).stdout
    if observed != reference:
        raise ValueError(f"{prefix} weak import behavior disagrees with native ELF: {observed.hex()}")
    (output / f"{prefix}-weak.bin").write_bytes(observed)
    print(f"PASS {prefix} weak function and data addresses, ownership and reload agree with ELF")


def cycle_reference(output, elf, tests):
    stub_dir = output / "elf-cycle-stub"
    stub_dir.mkdir(exist_ok=True)
    source = tests / "cycle-link-provider.c"
    name_a, name_b = "cycle-a.so.wasm", "cycle-b.so.wasm"
    for directory, name, defines, dependency in (
        (stub_dir, name_a, [], []),
        (elf, name_b, ["-DCYCLE_B"], [stub_dir / name_a]),
        (elf, name_a, ["-DCYCLE_A"], [elf / name_b]),
    ):
        run("cc", "-fPIC", "-shared", "-Werror", *defines, source, "-Wl,-soname," + name,
            "-Wl,-rpath,$ORIGIN", *dependency, "-o", directory / name)
    run("cc", "-rdynamic", "-Wall", "-Wextra", "-Werror", tests / "cycle-link-probe.c",
        "-Wl,-rpath,$ORIGIN", "-ldl", "-o", elf / "cycle")
    reference = run(elf / "cycle", stdout=subprocess.PIPE).stdout
    if reference != struct.pack("<14I", 25, 31, 34, 1, 1, 24, 17, 25, 31, 34, 2, 2, 24, 17):
        raise ValueError("ELF declared-cycle lifecycle disagrees with the expected observations")
    return reference


def cycle_probe(output, config, config_path, env, prefix, tests, runner, reference):
    providers = output / prefix
    stub_dir = providers / "cycle-stub"
    stub_dir.mkdir(exist_ok=True)
    source = tests / "cycle-link-provider.c"
    legacy = prefix == "legacy"
    stub = build_provider(config, env, legacy, source, stub_dir, "cycle-a", [])
    b = build_provider(config, env, legacy, source, providers, "cycle-b", ["-DCYCLE_B"], [stub])
    a = build_provider(config, env, legacy, source, providers, "cycle-a", ["-DCYCLE_A"], [b])
    if lookup_needed_libraries(a) != [b.name] or lookup_needed_libraries(b) != [a.name]:
        raise ValueError(f"{prefix} fixture lost its mutually declared dependencies")
    binary = output / f"{prefix}-cycle.wasm"
    run(sys.executable, Path(__file__).with_name("compiler.py"), config_path, "cc",
        "-O2", "-Wall", "-Wextra", "-Werror", "-Wl,--export=cycle_note",
        tests / "cycle-link-probe.c", "-o", binary)
    libdir = "/usr/lib/" if legacy else "/usr/lib/waste/shared-v1/"
    argv = ["--vfs-root", str(REPO / "src/vfs")]
    for path in (a, b):
        argv.extend(["--stage-file", libdir + path.name, "644", str(path)])
    observed = run(runner, *argv, binary, stdout=subprocess.PIPE).stdout
    if observed != reference:
        raise ValueError(f"{prefix} declared-cycle lifecycle disagrees with native ELF: {observed.hex()}")
    (output / f"{prefix}-cycle.bin").write_bytes(observed)
    print(f"PASS {prefix} declared cycle, peer calls, constructors, final close and reload agree with ELF")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/java/zero")
    parser.add_argument("--output", type=Path, default=REPO / "build/aux/java/zero/forward-probes")
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    tests = REPO / "src/engine/test/java-runtime"
    provider = tests / "forward-provider.c"
    probe = tests / "forward-probe.c"
    executable_source = tests / "executable-link.c"
    roles = ("leaf", "sibling", "rogue", "root")
    expected = struct.pack("<6I", 108, 108, 1, 268, 268, 1)
    elf = output / "elf"
    elf.mkdir(exist_ok=True)
    for role in roles:
        run("cc", "-fPIC", "-shared", "-Werror", "-DFORWARD_" + role.upper(), provider,
            "-Wl,-soname,forward-" + role + ".so.wasm",
            *(["-Wl,-rpath,$ORIGIN", "-Wl,--no-as-needed", elf / "forward-leaf.so.wasm",
               elf / "forward-sibling.so.wasm"] if role == "root" else []),
            "-o", elf / f"forward-{role}.so.wasm")
    run("cc", "-Wall", "-Wextra", "-Werror", probe, "-ldl", "-o", elf / "probe")
    reference = run(elf / "probe", cwd=elf, stdout=subprocess.PIPE).stdout
    if reference != expected:
        raise ValueError("ELF did not match the constructor, forwarding and interposition oracle")
    run("cc", "-Wall", "-Wextra", "-Werror", executable_source, elf / "forward-sibling.so.wasm",
        "-Wl,-rpath,$ORIGIN", "-o", elf / "executable")
    executable_reference = run(elf / "executable", cwd=elf, stdout=subprocess.PIPE).stdout
    if executable_reference != struct.pack("<4I", 82, 13, 13, 1):
        raise ValueError("ELF executable did not match the direct, indirect and data binding oracle")
    elf_descendant = elf / "forward-descendant.so.wasm"
    elf_leaf = elf / "forward-startup-leaf.so.wasm"
    run("cc", "-fPIC", "-shared", "-Werror", "-DFORWARD_DESCENDANT", provider,
        "-Wl,-soname," + elf_descendant.name, "-o", elf_descendant)
    run("cc", "-fPIC", "-shared", "-Werror", "-DFORWARD_LEAF", "-DFORWARD_STARTUP", provider,
        "-Wl,-soname," + elf_leaf.name, "-Wl,-rpath,$ORIGIN", elf_descendant, "-o", elf_leaf)
    run("cc", "-Wall", "-Wextra", "-Werror", "-DFORWARD_STARTUP", "-rdynamic", executable_source,
        elf_leaf, elf / "forward-sibling.so.wasm", "-Wl,-rpath,$ORIGIN", "-o", elf / "startup")
    startup_reference = run(elf / "startup", cwd=elf, stdout=subprocess.PIPE).stdout
    if startup_reference != struct.pack("<6I", 109, 109, 1, 13, 13, 1):
        raise ValueError("ELF startup group disagrees with the executable and breadth-first scope oracle")
    for role, defines in WEAK_ROLES.items():
        library = f"weak-link-{role}.so.wasm"
        run("cc", "-fPIC", "-shared", "-Werror", *defines, tests / "weak-link-provider.c",
            "-Wl,-soname," + library, "-o", elf / library)
    run("cc", "-Wall", "-Wextra", "-Werror", tests / "weak-link-probe.c", "-ldl", "-o", elf / "weak")
    weak_reference = run(elf / "weak", cwd=elf, stdout=subprocess.PIPE).stdout
    if weak_reference != struct.pack("<9I", 1, 0, 0, 1, 1, 37, 26, 0, 0):
        raise ValueError("ELF weak import behavior disagrees with the scope and lifetime oracle")
    cycle_observations = cycle_reference(output, elf, tests)

    for legacy in (False, True):
        prefix = "legacy" if legacy else "shared"
        config_path = args.build_dir / ("lookup-probes/legacy-compiler.json" if legacy
                                        else "toolchain/compiler.json")
        config = json.loads(config_path.read_text())
        env = os.environ.copy()
        fallback = REPO / "build/engine/toolchain/usr"
        if Path(config["ld"]).is_relative_to(fallback):
            env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
                ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
        providers = output / prefix
        providers.mkdir(exist_ok=True)
        for role in roles:
            build_provider(config, env, legacy, provider, providers, "forward-" + role,
                ["-DFORWARD_" + role.upper()],
                [providers / "forward-leaf.so.wasm", providers / "forward-sibling.so.wasm"]
                if role == "root" else [])
        leaf = providers / "forward-leaf.so.wasm"
        if (not inspect(leaf)["imports"].get("env:forward_fn") or
                lookup_got_imports(leaf) != {"GOT.func:forward_fn": [127, 1],
                                             "GOT.mem:forward_data": [127, 1]}):
            raise ValueError(f"{prefix} fixture lost its direct or GOT forward imports")
        if lookup_needed_libraries(providers / "forward-root.so.wasm") != [
            "forward-leaf.so.wasm", "forward-sibling.so.wasm"
        ]:
            raise ValueError(f"{prefix} fixture lost the real linker dependency order")
        executable = output / (prefix + ".wasm")
        run(sys.executable, Path(__file__).with_name("compiler.py"), config_path, "cc",
            "-O2", "-Wall", "-Wextra", "-Werror", probe, "-o", executable)
        libdir = "/usr/lib/" if legacy else "/usr/lib/waste/shared-v1/"
        argv = ["--vfs-root", str(REPO / "src/vfs")]
        for role in roles:
            name = f"forward-{role}.so.wasm"
            guest = (libdir if role in ("leaf", "sibling") else "/tmp/") + name
            argv.extend(["--stage-file", guest, "644", str(providers / name)])
        observed = run(args.runner, *argv, executable, stdout=subprocess.PIPE).stdout
        if observed != reference:
            raise ValueError(f"{prefix} forward binding disagrees with native ELF: {observed.hex()}")
        (output / (prefix + ".bin")).write_bytes(observed)
        print(f"PASS {prefix} forward binding and constructor interposition agree with ELF")
        sibling = providers / "forward-sibling.so.wasm"
        executable_probe(output, prefix, config, env, [sibling], executable_source,
                         args.runner, executable_reference)
        descendant = build_provider(config, env, legacy, provider, providers,
                                    "forward-descendant", ["-DFORWARD_DESCENDANT"])
        startup_leaf = build_provider(config, env, legacy, provider, providers, "forward-startup-leaf",
                                     ["-DFORWARD_LEAF", "-DFORWARD_STARTUP"], [descendant])
        if lookup_needed_libraries(startup_leaf) != [descendant.name]:
            raise ValueError(f"{prefix} startup leaf lost its real transitive dependency")
        if (not inspect(startup_leaf)["imports"].get("env:forward_fn") or
                lookup_got_imports(startup_leaf) != lookup_got_imports(leaf)):
            raise ValueError(f"{prefix} startup leaf lost its direct or GOT forward imports")
        executable_probe(output, prefix, config, env, [startup_leaf, sibling, descendant],
                         executable_source, args.runner, startup_reference, startup=True)
        weak_probe(output, config, config_path, env, prefix, tests, args.runner, weak_reference)
        cycle_probe(output, config, config_path, env, prefix, tests, args.runner, cycle_observations)


if __name__ == "__main__":
    main()
