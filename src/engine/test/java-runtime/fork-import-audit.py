#!/usr/bin/env python3
"""Require an explicit clone rule for each installed shared-libc host import."""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[4]
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPO / "src/html-rt/tools"))
from wasm_signatures import inspect


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must remain under repository build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "host-import-audit.json").unlink(missing_ok=True)
    policy_path = Path(__file__).with_name("fork-import-policy.json")
    policy = json.loads(policy_path.read_text())
    owners = {}
    for family, entry in policy.items():
        if not entry["clone_rule"]:
            raise ValueError(f"{family}: missing clone rule")
        for identity in entry["imports"]:
            if identity in owners:
                raise ValueError(f"{identity}: multiple ownership families")
            owners[identity] = family
    provider = REPO / "src/vfs/lib/waste/shared-v1/libc.so.wasm"
    imports = inspect(provider)["imports"]
    if set(imports) != set(owners):
        raise ValueError(f"host import inventory changed: unassigned={sorted(set(imports) - set(owners))}, "
                         f"absent={sorted(set(owners) - set(imports))}")
    paths = [provider, policy_path, Path(__file__), REPO / "src/engine/lib/kernel.c",
             REPO / "src/engine/process.c", REPO / "src/engine/guest_posix.c"]
    report = {"scope": "finite installed host-import assignment; does not close open libc schedules or resource classes",
              "families": policy, "imports": {name: {"family": owners[name], "signature": signature}
                                              for name, signature in imports.items()},
              "sources_and_provider": {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest()
                                       for path in paths}}
    (build / "host-import-audit.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Fork host-import inventory: {len(imports)} imports assigned to {len(policy)} explicit clone rules")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError) as error:
        sys.exit(f"fork host-import audit: {error}")
