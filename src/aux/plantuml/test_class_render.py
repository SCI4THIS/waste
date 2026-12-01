#!/usr/bin/env python3
"""Capture a bounded verbose PlantUML class-render attempt in the native runner."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import subprocess
import time

REPO = Path(__file__).resolve().parents[3]
FIXTURE = REPO / "src/vfs/root/test/aux/plantuml/ClassSmetanaProbe.puml"
GRAPHVIZ_FIXTURE = REPO / "src/vfs/root/test/aux/plantuml/ClassGraphvizProbe.puml"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--vfs-root", type=Path, default=REPO / "src/vfs")
    parser.add_argument("--fixture", type=Path)
    parser.add_argument("--timeout-ms", type=int, default=600000)
    parser.add_argument("--layout", choices=("smetana", "graphviz"), default="smetana")
    args = parser.parse_args()
    try:
        runner = args.runner.resolve(strict=True)
        root = args.vfs_root.resolve(strict=True)
        fixture = (args.fixture or (GRAPHVIZ_FIXTURE if args.layout == "graphviz" else FIXTURE))
        fixture = fixture.resolve(strict=True)
        if not (root / "usr/bin/java").is_file() or not (
                root / "usr/bin/plantuml").is_file():
            raise ValueError("installed Java and PlantUML commands are required")
        if args.timeout_ms < 1:
            raise ValueError("--timeout-ms must be positive")
        staged_fixture = REPO / "build/aux/plantuml" / f"Class{args.layout.title()}Probe.puml"
        staged_fixture.parent.mkdir(parents=True, exist_ok=True)
        staged_fixture.write_bytes(fixture.read_bytes())
        result_file = REPO / "build/aux/plantuml" / (
            f"class-{args.layout}-result-{time.time_ns()}.json")
        command = [str(runner), "--vfs-root", str(root), "--timeout-ms",
                   str(args.timeout_ms), "--env", "WASTE_STACK_METRICS=1",
                   "--stage-file", "/tmp/plantuml-class.puml",
                   "644", str(staged_fixture), "--result-file", str(result_file),
                   "--trace-process", str(root / "usr/bin/bash"), "-c",
                   "cat /tmp/plantuml-class.puml | /usr/bin/plantuml -pipe -tsvg -verbose"]
        log = REPO / "build/aux/plantuml" / f"class-{args.layout}-verbose.log"
        log.parent.mkdir(parents=True, exist_ok=True)
        started = time.monotonic()
        peak_rss_kib = 0
        sample_ms = 100
        host_deadline = args.timeout_ms / 1000 + 60
        with log.open("w") as output_file:
            process = subprocess.Popen(command, cwd=REPO, text=True,
                                       stdout=output_file, stderr=subprocess.STDOUT)
            while process.poll() is None:
                try:
                    status_file = Path(f"/proc/{process.pid}/status").read_text()
                    for key in ("VmHWM", "VmRSS"):
                        value = next((line for line in status_file.splitlines()
                                      if line.startswith(key + ":")), None)
                        if value:
                            peak_rss_kib = max(peak_rss_kib,
                                               int(value.split()[1]))
                            if key == "VmHWM":
                                break
                except (OSError, StopIteration, ValueError):
                    pass
                if time.monotonic() - started >= host_deadline:
                    process.kill()
                    process.wait()
                    break
                time.sleep(sample_ms / 1000)
            returncode = process.wait()
        output = log.read_text(errors="replace")
        elapsed = time.monotonic() - started
        status = "host-timeout" if elapsed >= host_deadline and returncode < 0 else str(returncode)
        stack_samples = [
            {"tid": int(match[1]), "stack_span_bytes": int(match[2]),
             "observed_depth_bytes": int(match[3])}
            for match in re.finditer(
                r"WASTE_JAVA_STACK tid=(\d+) span=(\d+) observed=(\d+) ", output)
        ]
        report = REPO / "build/aux/plantuml" / f"class-{args.layout}-rss.json"
        report.write_text(json.dumps({
            "layout": args.layout,
            "fixture": str(fixture.relative_to(REPO)),
            "runner_pid": process.pid,
            "status": status,
            "elapsed_seconds": round(elapsed, 3),
            "sample_interval_ms": sample_ms,
            "runner_peak_rss_kib": peak_rss_kib or None,
            "java_thread_stack_samples": stack_samples,
            "stack_measurement": "Deepest stack pointer sampled by HotSpot WASTE stack queries; samples do not include unsampled excursions",
            "measurement": "Linux /proc/<pid>/status VmHWM, sampled while runner lives",
            "log": str(log.relative_to(REPO)),
        }, indent=2) + "\n")
        if status != "0":
            evidence = result_file.read_text() if result_file.is_file() else "missing"
            raise RuntimeError(f"render exited {status} after {elapsed:.1f}s; log: {log}; "
                               f"RSS report: {report}; runner result: {evidence}\n"
                               f"{output[-3000:]}")
        if not stack_samples:
            raise RuntimeError(f"render completed without sampled Java stack metadata; "
                               f"see {report} and {log}")
        svg_start = output.find("<?xml")
        if svg_start < 0:
            svg_start = output.find("<svg")
        svg_end = output.rfind("</svg>")
        if svg_start < 0 or svg_end < svg_start:
            raise RuntimeError(f"class SVG missing fixture content after {elapsed:.1f}s; log: {log}")
        svg = output[svg_start:svg_end + len("</svg>")] + "\n"
        if "Café Book" not in svg or "render SVG" not in svg:
            raise RuntimeError(f"class SVG missing fixture labels after {elapsed:.1f}s; log: {log}")
        svg_file = REPO / "build/aux/plantuml" / f"class-{args.layout}.svg"
        svg_file.write_text(svg)
        print(f"PlantUML {args.layout} class SVG passed in {elapsed:.1f}s; "
              f"runner peak RSS {peak_rss_kib} KiB; "
              f"Java stack samples {len(stack_samples)}; log: {log}; report: {report}")
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"PlantUML class render: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
