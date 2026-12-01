#!/usr/bin/env python3
"""Stage the pinned PlantUML source and build its self-contained JAR."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess

REPO = Path(__file__).resolve().parents[3]
PACKAGE = Path(__file__).resolve().parent


def checked_build(path: Path) -> Path:
    path = path.resolve()
    root = (REPO / "build").resolve()
    if not path.is_relative_to(root) or path == root:
        raise ValueError("PlantUML outputs must be inside repository build/")
    return path


def pinned_source() -> tuple[Path, str]:
    config = json.loads((REPO / "src/aux/java/sources.json").read_text())
    entry = config["sources"]["plantuml"]
    checkout = REPO / entry["path"]
    revision = subprocess.check_output(
        ["git", "-C", str(checkout), "rev-parse", "HEAD"], text=True).strip()
    if revision != entry["revision"]:
        raise ValueError(f"PlantUML source pin mismatch: expected {entry['revision']}, got {revision}")
    dirty = subprocess.check_output(
        ["git", "-C", str(checkout), "status", "--porcelain", "--untracked-files=normal"],
        text=True).strip()
    if dirty:
        raise ValueError("PlantUML checkout must be clean; build only from its staged snapshot")
    return checkout, revision


def stage(checkout: Path, revision: str, build: Path) -> Path:
    source = build / "repository"
    marker = build / ".waste-source-revision"
    if source.exists():
        actual = subprocess.check_output(
            ["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
        if marker.is_file() and marker.read_text().strip() == revision and actual == revision:
            inject_source_metadata(source, revision)
            return source
        raise ValueError(f"PlantUML staging has another revision: {source}")
    source.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "clone", "--quiet", "--shared", "--no-checkout",
                    str(checkout), str(source)], check=True)
    subprocess.run(["git", "-C", str(source), "checkout", "--quiet", "--detach", revision],
                   check=True)
    marker.write_text(revision + "\n")
    inject_source_metadata(source, revision)
    return source


def inject_source_metadata(source: Path, revision: str) -> None:
    """Patch build metadata in the staged checkout using the pinned revision."""
    props = {}
    for line in (source / "gradle.properties").read_text().splitlines():
        if "=" in line and not line.lstrip().startswith("#"):
            key, value = line.split("=", 1)
            props[key.strip()] = value.strip()
    version = props.get("version")
    if not version:
        raise ValueError("PlantUML gradle.properties does not declare its version")
    timestamp = subprocess.check_output(
        ["git", "-C", str(source), "show", "-s", "--format=%ct", revision],
        text=True).strip()
    target = source / "src/main/java/net/sourceforge/plantuml/version/CompilationInfo.java"
    content = target.read_text()
    replacements = {
        '"$version$"': f'"{version}"',
        '"$git.commit.id$"': f'"{revision}"',
        "COMPILE_TIMESTAMP = 000L": f"COMPILE_TIMESTAMP = {int(timestamp) * 1000}L",
    }
    for before, after in replacements.items():
        if before not in content:
            if after not in content:
                raise ValueError(f"PlantUML build metadata marker missing: {before}")
        else:
            content = content.replace(before, after)
    target.write_text(content)


def build(source: Path, build_dir: Path) -> Path:
    gradle_home = build_dir / "gradle-home"
    gradle_home.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env["GRADLE_USER_HOME"] = str(gradle_home)
    wrapper = source / "gradlew"
    if not wrapper.is_file():
        raise ValueError("staged PlantUML source does not include gradlew")
    wrapper.chmod(0o755)
    subprocess.run([str(wrapper), "--no-daemon", "--console=plain", "jar"],
                   cwd=source, env=env, check=True)
    candidates = sorted((source / "build/libs").glob("plantuml-*.jar"))
    candidates = [path for path in candidates if "sources" not in path.name and "javadoc" not in path.name]
    if len(candidates) != 1:
        raise ValueError(f"expected one PlantUML application JAR, found {candidates}")
    artifact = build_dir / "plantuml.jar"
    shutil.copy2(candidates[0], artifact)
    print(f"PlantUML JAR: {artifact} ({artifact.stat().st_size} bytes)")
    return artifact


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("stage", "build"))
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/plantuml")
    args = parser.parse_args()
    try:
        build_dir = checked_build(args.build_dir)
        checkout, revision = pinned_source()
        source = stage(checkout, revision, build_dir)
        if args.action == "stage":
            print(f"Staged PlantUML {revision}: {source}")
        else:
            build(source, build_dir)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"PlantUML {args.action}: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
