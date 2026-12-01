#!/usr/bin/env python3
"""Link the reviewed compact JDK module image for PlantUML's SVG profile."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

REPO = Path(__file__).resolve().parents[4]
JAVA_PACKAGE = Path(__file__).resolve().parents[1]


def under_build(path: Path) -> Path:
    path = path.resolve()
    build = (REPO / "build").resolve()
    if not path.is_relative_to(build) or path == build:
        raise ValueError("PlantUML image outputs must stay under build/")
    return path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jlink", required=True, type=Path)
    parser.add_argument("--module-path", required=True, type=Path)
    parser.add_argument("--work-dir", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    module_path = args.module_path.resolve(strict=True)
    work_dir = under_build(args.work_dir)
    output = under_build(args.output)
    profile = json.loads((JAVA_PACKAGE / "plantuml/modules.json").read_text())
    if profile.get("format") != 1:
        raise ValueError("unsupported PlantUML module profile")
    sources = json.loads((JAVA_PACKAGE / "sources.json").read_text())
    pinned_revision = sources["sources"]["plantuml"]["revision"]
    if profile.get("plantuml_revision") != pinned_revision:
        raise ValueError("PlantUML module profile does not match the pinned JAR source")

    output.parent.mkdir(parents=True, exist_ok=True)
    shutil.rmtree(output, ignore_errors=True)
    command = [sys.executable, str(JAVA_PACKAGE / "zero/jlink.py"),
               "--jlink", str(args.jlink.resolve(strict=True)),
               "--work-dir", str(work_dir),
               "--module-roots", ",".join(profile["roots"]), "--",
               "--module-path", str(module_path), "--add-modules", "ALL-MODULE-PATH",
               "--output", str(output)]
    subprocess.run(command, check=True, cwd=REPO)

    release = output / "release"
    match = re.search(r'^MODULES="([^"]*)"$', release.read_text(), re.M)
    if not match:
        raise ValueError(f"linked image has no module list: {release}")
    actual = set(match[1].split())
    expected = set(profile["resolved_modules"])
    if actual != expected:
        raise ValueError(f"PlantUML module closure mismatch: expected {sorted(expected)}, "
                         f"got {sorted(actual)}")
    module_image = output / "lib/modules"
    print(f"PlantUML Java image passed: {len(actual)} modules, "
          f"{module_image.stat().st_size} module-image bytes, output {output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, KeyError, json.JSONDecodeError,
            subprocess.CalledProcessError) as error:
        raise SystemExit(f"PlantUML Java image: {error}")
