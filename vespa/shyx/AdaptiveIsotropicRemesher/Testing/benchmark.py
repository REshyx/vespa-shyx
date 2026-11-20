"""Compare the same benchmark executable built against old and new sources."""
import argparse
import json
import os
from pathlib import Path
import re
import statistics
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("baseline", type=Path)
    parser.add_argument("optimized", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--cold-apply", action="store_true",
                        help="Apply on a fresh filter, independent of the preview cache")
    args = parser.parse_args()
    samples = {"regular": {"baseline": [], "optimized": []},
               "dense": {"baseline": [], "optimized": []}}
    environment = dict(os.environ)
    environment.pop("VESPA_REMESH_TIMING", None)
    for scenario, configurations in samples.items():
        for repetition in range(args.repeats):
            # Alternate executables to reduce order-dependent thermal effects.
            order = ["baseline", "optimized"] if repetition % 2 == 0 else ["optimized", "baseline"]
            for configuration in order:
                command = [str(getattr(args, configuration).resolve()), "--benchmark"]
                if scenario == "dense":
                    command.append("--dense")
                if args.cold_apply:
                    command.append("--cold-apply")
                run = subprocess.run(command, env=environment, capture_output=True,
                                     text=True, encoding="utf-8", errors="replace", timeout=180)
                if run.returncode:
                    raise RuntimeError(f"{command} failed:\n{run.stdout}\n{run.stderr}")
                values = {name: float(value) for name, value in
                          re.findall(r"TIMING (\S+) ([\d.eE+-]+) ms", run.stdout)}
                configurations[configuration].append(values)
    report = {"unit": "ms", "repeats": args.repeats,
              "apply_mode": "cold (independent preview)" if args.cold_apply else "warm (same filter as preview)",
              "input_sphere_triangles": 64512, "input_tube_triangles": 8192,
              "note": "Synthetic sphere and two-opening tube; includes full Apply and preview paths.",
              "scenarios": {}}
    for scenario, configurations in samples.items():
        rows = {}
        for metric in configurations["baseline"][0]:
            old = statistics.median(run[metric] for run in configurations["baseline"])
            new = statistics.median(run[metric] for run in configurations["optimized"])
            rows[metric] = {"baseline": old, "optimized": new, "speedup": old / new}
        report["scenarios"][scenario] = rows
    report["samples"] = samples
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({key: value for key, value in report.items() if key != "samples"}, indent=2))


if __name__ == "__main__":
    main()
