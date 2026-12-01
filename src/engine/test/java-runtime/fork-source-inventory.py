#!/usr/bin/env python3
"""Discover libc file/static state using the production shared-v1 C profile."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess
import sys

REPO = Path(__file__).resolve().parents[4]
LIBC = REPO / "src/aux/libc"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must remain under repository build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "source-audit.json").unlink(missing_ok=True)
    recipe = (".PHONY: waste-fork-inventory-sources\n"
              "waste-fork-inventory-sources:\n\t@printf '%s\\n' $(LIBC_SOURCES)")
    listing = subprocess.run(["make", "-s", "--no-print-directory", "-C", str(REPO / "src/aux"),
        "LIBC_PROFILE=shared-v1", "--eval=" + recipe, "waste-fork-inventory-sources"],
        cwd=REPO, capture_output=True, text=True, check=True)
    sources = listing.stdout.splitlines()
    if not sources or len(sources) != len(set(sources)):
        raise ValueError("missing or duplicate libc translation units")
    first = str(LIBC / sources[0])
    discovery = subprocess.run(["make", "-n", "--no-print-directory", "-C", str(REPO / "src/aux"),
        "LIBC_PROFILE=shared-v1", "--assume-new=" + first, "libc"],
        cwd=REPO, capture_output=True, text=True, check=True)
    commands = [shlex.split(line) for line in discovery.stdout.replace("\\\n", " ").splitlines()
                if first in line and " -c " in line]
    if len(commands) != 1:
        raise ValueError("expected one production C compilation")
    production = commands[0]
    command = [item for item in production[:production.index("-c")] if item not in {"-MMD", "-MP"}]
    if "-DWASTE_SHARED_MEMORY_V1" not in command:
        raise ValueError("source inventory needs the shared-v1 profile")
    globals_ = {}
    for source in sources:
        path = (LIBC / source).resolve()
        if not path.is_relative_to(LIBC) or not path.is_file():
            raise ValueError(f"invalid libc source: {source}")
        result = subprocess.run([*command, "-fsyntax-only", "-Xclang", "-ast-dump=json", str(path)],
                                cwd=REPO, capture_output=True, text=True, check=True)
        (build / (source.replace("/", "-") + "-ast.log")).write_text(result.stderr)
        ast = json.loads(result.stdout)
        found = []

        def visit(node, parent=""):
            location = node.get("loc", {})
            location = location.get("expansionLoc", location)
            in_source = "includedFrom" not in location and (
                "file" not in location or Path(location["file"]).resolve() == path)
            if (node.get("kind") == "VarDecl" and in_source and "offset" in location and
                node.get("storageClass") != "extern" and
                (parent == "TranslationUnitDecl" or node.get("storageClass") == "static" or node.get("tls"))):
                offset = location["offset"]
                line = path.read_bytes()[:offset].count(b"\n") + 1
                found.append({"name": node["name"], "type": node["type"]["qualType"],
                              "tls": node.get("tls"), "storage": node.get("storageClass"), "line": line})
            for child in node.get("inner", []):
                visit(child, node.get("kind", ""))

        visit(ast)
        globals_[source] = found
    (build / "globals.json").write_text(json.dumps(globals_, indent=2) + "\n")
    paths = [LIBC / source for source in sources] + [LIBC / "sources.mk", Path(__file__)]
    report = {"scope": "source discovery; each mutation still needs its documented snapshot/admission/repair evidence",
              "production_command": production, "c_translation_units": len(sources),
              "file_static_variables": sum(map(len, globals_.values())),
              "sources": {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}}
    (build / "source-audit.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Fork source inventory: {len(sources)} C translation units, {report['file_static_variables']} file/static variables")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, subprocess.SubprocessError) as error:
        sys.exit(f"fork source inventory: {error}")
