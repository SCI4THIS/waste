#!/usr/bin/env python3
"""Render a PlantUML sequence through the installed WASTE Java runtime."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import xml.etree.ElementTree as ET

REPO = Path(__file__).resolve().parents[3]
FIXTURE = REPO / "src/vfs/root/test/aux/plantuml/PlantUmlSequenceProbe.java"
ACTIVITY_FIXTURE = REPO / "src/vfs/root/test/aux/plantuml/PlantUmlActivityProbe.puml"
FONT_FIXTURE = REPO / "src/vfs/root/test/aux/plantuml/PlantUmlFontFallbackProbe.java"


def extract_svg(output: str, source: str) -> tuple[str, ET.Element]:
    start = output.find("<?xml")
    if start < 0:
        start = output.find("<svg")
    end = output.rfind("</svg>")
    if start < 0 or end < start:
        raise RuntimeError(f"PlantUML produced no complete SVG for {source}:\n{output[-3000:]}")
    svg = output[start:end + len("</svg>")] + "\n"
    try:
        document = ET.fromstring(svg)
    except ET.ParseError as error:
        raise RuntimeError(f"PlantUML produced malformed SVG for {source}: {error}") from error
    return svg, document


def svg_geometry(document: ET.Element) -> tuple[float, float, float, float]:
    view_box = document.attrib.get("viewBox", "").split()
    if len(view_box) != 4:
        raise RuntimeError(f"SVG has no four-value viewBox: {document.attrib}")
    try:
        return tuple(float(value) for value in view_box)  # type: ignore[return-value]
    except ValueError as error:
        raise RuntimeError(f"SVG has an invalid viewBox: {view_box}") from error


def render_activity(runner: Path, root: Path, jar: Path, build: Path,
                    javac: Path, timeout_ms: int) -> None:
    activity = ACTIVITY_FIXTURE.read_bytes()
    java = javac.parent / "java"
    host = subprocess.run([str(java), "-Djava.awt.headless=true", "-jar", str(jar),
                           "-pipe", "-tsvg"], input=activity, cwd=REPO,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          check=False, timeout=timeout_ms / 1000 + 60)
    if host.returncode:
        raise RuntimeError(f"host JDK PlantUML activity render failed ({host.returncode}):\n"
                           f"{host.stdout.decode('utf-8', 'replace')[-3000:]}")
    host_svg, host_document = extract_svg(host.stdout.decode("utf-8", "replace"),
                                          "host activity fixture")

    activity_file = build / "PlantUmlActivityProbe.puml"
    activity_file.write_bytes(activity)
    guest = subprocess.run(
        [str(runner), "--vfs-root", str(root), "--timeout-ms", str(timeout_ms),
         "--stage-file", "/tmp/PlantUmlActivityProbe.puml", "644", str(activity_file),
         str(root / "usr/bin/bash"), "-c",
         "cat /tmp/PlantUmlActivityProbe.puml | /usr/bin/plantuml -pipe -tsvg"],
        cwd=REPO, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        check=False, timeout=timeout_ms / 1000 + 60)
    if guest.returncode:
        raise RuntimeError(f"WASTE PlantUML activity render failed ({guest.returncode}):\n"
                           f"{guest.stdout[-3000:]}")
    guest_svg, guest_document = extract_svg(guest.stdout, "WASTE activity fixture")

    expected_text = ['Validate "Café Ω Журнал 💣" & <input>', "valid?", "yes", "no",
                     "Render & review", "Reject"]
    for source, svg, document in (("host", host_svg, host_document),
                                  ("WASTE", guest_svg, guest_document)):
        text_nodes = [node.text or "" for node in document.iter()
                      if node.tag.rsplit("}", 1)[-1] == "text"]
        if text_nodes != expected_text:
            raise RuntimeError(f"{source} activity labels differ: {text_nodes!r}")
        if "&amp;" not in svg or "&lt;input>" not in svg:
            raise RuntimeError(f"{source} activity SVG did not XML-escape ampersand/less-than")
    host_geometry = svg_geometry(host_document)
    guest_geometry = svg_geometry(guest_document)
    for axis, host_value, guest_value in zip(("width", "height"), host_geometry[2:],
                                              guest_geometry[2:]):
        if abs(host_value - guest_value) / max(host_value, guest_value) > 0.1:
            raise RuntimeError(f"host/WASTE activity SVG {axis} differs by over 10%: "
                               f"{host_value} vs {guest_value}")
    def shape_count(document: ET.Element) -> int:
        return sum(1 for node in document.iter()
                   if node.tag.rsplit("}", 1)[-1] in {"path", "rect", "polygon"})

    host_shapes = shape_count(host_document)
    guest_shapes = shape_count(guest_document)
    if host_shapes != guest_shapes:
        raise RuntimeError(f"host/WASTE activity SVG shape counts differ: "
                           f"{host_shapes} vs {guest_shapes}")
    (build / "activity-host.svg").write_text(host_svg)
    (build / "activity-waste.svg").write_text(guest_svg)
    metrics = {
        "labels": expected_text,
        "host": {"viewBox": host_geometry, "shapes": host_shapes},
        "waste": {"viewBox": guest_geometry, "shapes": guest_shapes},
    }
    (build / "activity-render-metrics.json").write_text(json.dumps(metrics, indent=2) + "\n")
    print("WASTE PlantUML activity SVG passed: normalized Unicode labels, XML escaping and "
          f"control-flow shapes; host/WASTE viewBoxes {host_geometry} / {guest_geometry}")

    classes = build / "font-fallback-classes"
    classes.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(javac), "--release", "21", "-d", str(classes),
                    str(FONT_FIXTURE)], check=True)
    probe_class = classes / "PlantUmlFontFallbackProbe.class"
    expected_probe = ("AWT font fallback: base=missing, face=present, "
                      "logical=present, glyph=selected\n")
    host_probe = subprocess.run(
        [str(java), "-Djava.awt.headless=true", "-cp", str(classes),
         "PlantUmlFontFallbackProbe", "host"], cwd=REPO, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        timeout=timeout_ms / 1000 + 60)
    if host_probe.returncode or host_probe.stdout != "Host AWT base font: U+1F4A3 missing\n":
        raise RuntimeError(f"host JDK font fallback probe failed: {host_probe.stdout!r}")
    staged_probe = build / "PlantUmlFontFallbackProbe.class"
    shutil.copy2(probe_class, staged_probe)
    guest_probe = subprocess.run(
        [str(runner), "--vfs-root", str(root), "--timeout-ms", str(timeout_ms),
         "--stage-file", "/tmp/PlantUmlFontFallbackProbe.class", "644", str(staged_probe),
         str(root / "usr/bin/java"), "-Djava.awt.headless=true", "-cp", "/tmp",
         "PlantUmlFontFallbackProbe"], cwd=REPO, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        timeout=timeout_ms / 1000 + 60)
    if guest_probe.returncode or guest_probe.stdout != expected_probe:
        raise RuntimeError(f"WASTE AWT font fallback probe failed: {guest_probe.stdout!r}")
    print("WASTE PlantUML font fallback passed: base face misses U+1F4A3, "
          "Noto Sans Symbols 2 and logical SansSerif select its glyph")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", required=True, type=Path)
    parser.add_argument("--vfs-root", type=Path, default=REPO / "src/vfs")
    parser.add_argument("--plantuml-jar", type=Path, default=REPO / "build/aux/plantuml/plantuml.jar")
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/plantuml/test")
    parser.add_argument("--timeout-ms", type=int, default=600000,
                        help="guest execution deadline (default: 10 minutes)")
    parser.add_argument("--activity-only", action="store_true",
                        help="run the focused activity SVG host/WASTE comparison only")
    args = parser.parse_args()
    try:
        runner = args.runner.resolve(strict=True)
        root = args.vfs_root.resolve(strict=True)
        jar = args.plantuml_jar.resolve(strict=True)
        build = args.build_dir.resolve()
        if not build.is_relative_to((REPO / "build").resolve()):
            raise ValueError("PlantUML test outputs must be inside repository build/")
        if not (root / "usr/bin/java").is_file():
            raise ValueError("installed /usr/bin/java is missing; run install-java first")
        if not (root / "usr/bin/plantuml").is_file() or not (
                root / "usr/share/plantuml/plantuml.jar").is_file():
            raise ValueError("PlantUML is not installed; run install-plantuml first")
        javac_home = os.environ.get("WASTE_JAVA_BOOT_JDK")
        javac = Path(javac_home).expanduser() / "bin/javac" if javac_home else None
        if javac is None:
            found = shutil.which("javac")
            javac = Path(found).resolve() if found else None
        if javac is None or not javac.is_file():
            raise ValueError("host javac not found; run java-audit or set WASTE_JAVA_BOOT_JDK")
        if args.timeout_ms < 1:
            raise ValueError("--timeout-ms must be positive")
        if args.activity_only:
            render_activity(runner, root, jar, build, javac, args.timeout_ms)
            return 0
        classes = build / "classes"
        classes.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(javac), "--release", "21", "-cp", str(jar), "-d", str(classes),
                        str(FIXTURE)], check=True)
        probe = classes / "PlantUmlSequenceProbe.class"
        command = [str(runner), "--vfs-root", str(root), "--timeout-ms", str(args.timeout_ms),
                   "--stage-file", "/tmp/plantuml.jar", "644", str(jar),
                   "--stage-file", "/tmp/PlantUmlSequenceProbe.class", "644", str(probe),
                   str(root / "usr/bin/java"), "-cp", "/tmp/plantuml.jar:/tmp",
                   "PlantUmlSequenceProbe"]
        result = subprocess.run(command, cwd=REPO, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                check=False)
        if result.returncode:
            raise RuntimeError(f"WASTE PlantUML render failed ({result.returncode}):\n{result.stdout}")
        start = result.stdout.find("<?xml")
        if start < 0:
            start = result.stdout.find("<svg")
        end = result.stdout.rfind("</svg>")
        if start < 0 or end < start:
            raise RuntimeError(f"PlantUML produced no complete SVG:\n{result.stdout}")
        svg = result.stdout[start:end + len("</svg>")] + "\n"
        if not all(label in svg for label in ("Alice", "Bob", "hello from PlantUML")):
            raise RuntimeError("PlantUML SVG is missing expected sequence labels")
        output = build / "sequence.svg"
        output.write_text(svg)
        print(f"WASTE PlantUML sequence SVG passed: {output} ({len(svg.encode())} bytes)")
        cli = subprocess.run(
            [str(runner), "--vfs-root", str(root), str(root / "usr/bin/bash"), "-c",
             "printf '@startuml\\nAlice -> Bob : installed command\\n@enduml\\n' "
             "| /usr/bin/plantuml -pipe -tsvg"],
            cwd=REPO, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            check=False)
        if cli.returncode:
            raise RuntimeError(f"installed PlantUML command failed ({cli.returncode}):\n{cli.stdout}")
        if not all(label in cli.stdout for label in ("<svg", "Alice", "Bob", "installed command")):
            raise RuntimeError("installed PlantUML command returned no expected sequence SVG")
        print("WASTE installed PlantUML command passed: sequence SVG through guest pipe")

        render_activity(runner, root, jar, build, javac, args.timeout_ms)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"PlantUML runtime acceptance failed: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
