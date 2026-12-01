#!/usr/bin/env python3
"""Verify default SDK declarations, unavailable APIs and compiled Wasm signatures."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import guest_sdk
from guest_providers import ProviderError, inspect_sdk
import vfs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=vfs.REPO / "build/engine/guest-sdk/providers.json")
    parser.add_argument("--profile", choices=("legacy", "shared-v1"), default="legacy")
    args = parser.parse_args()
    try:
        sdk = guest_sdk.audit(vfs.ROOT)
        report = inspect_sdk(vfs.REPO, vfs.ROOT, sdk, profile=args.profile)
    except ProviderError as error:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(error.report, indent=2, sort_keys=True) + "\n")
        print(f"{error}; full report: {args.output}", file=sys.stderr)
        return 1
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        # Missing/malformed input or a failed compiler must also replace any
        # earlier successful report. The command's failure is authoritative.
        report = dict(format=1, profile=args.profile, status="failed", stage="input",
                      errors=[str(error)])
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
        print(f"SDK input gate: {error}; full report: {args.output}", file=sys.stderr)
        return 1
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    available = sum(not e["unavailable"] for e in report["functions"].values())
    unavailable = len(report["functions"]) - available
    print(f"Guest provider gate: {available} available functions; {unavailable} unavailable; "
          f"{len(report['variables'])} globals; Wasm signatures verified; {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
