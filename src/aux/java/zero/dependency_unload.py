#!/usr/bin/env python3
"""Build the JNI dependency teardown fixture with checked peer imports."""
import argparse
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
from build import command, inspect, REPO


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    compiler = Path(__file__).with_name("compiler.py")
    source = REPO / "src/engine/test/java-runtime/external-jni-unload.c"
    flags = ["-shared", "-x", "c++", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-O2"]
    provider = output / "java-unload-provider.so.wasm"
    command([sys.executable, compiler, args.config, "cxx", *flags,
             "-DWASTE_JNI_UNLOAD_TARGET", "-DWASTE_JNI_UNLOAD_PROVIDER", source, "-o", provider])
    signature = inspect(provider)["exports"]["loader_dependency_value"]
    if signature != {"params": [], "results": [127]}:
        raise ValueError("dependency fixture lost its typed provider export")
    # Keep this fixture's peer import outside the production OpenJDK profile.
    config = json.loads(args.config.read_text())
    config["runtime_imports"]["java-unload-provider:loader_dependency_value"] = signature
    peer_config = output / "peer-compiler.json"
    peer_config.write_text(json.dumps(config, indent=2) + "\n")
    target = output / "java-unload-target.so.wasm"
    command([sys.executable, compiler, peer_config, "cxx", *flags,
             "-DWASTE_JNI_UNLOAD_TARGET", "-DWASTE_JNI_UNLOAD_DEPENDENCY", source, "-o", target])
    if inspect(target)["imports"].get("java-unload-provider:loader_dependency_value") != signature:
        raise ValueError("dependency fixture lost its explicit typed provider import")
    command([sys.executable, compiler, args.config, "cc", "-shared", "-O2", source,
             "-o", output / "java-jni-unload.so.wasm"])


if __name__ == "__main__":
    main()
