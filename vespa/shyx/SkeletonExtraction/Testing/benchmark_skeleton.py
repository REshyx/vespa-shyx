"""Alternate fresh baseline/optimized processes; compare every saved VTK array exactly.

Run with the ParaView/VTK and TBB DLL directories on PATH, for example:
  python benchmark_skeleton.py --bin build/skeleton-performance/Release \
    --output build/skeleton-performance/results --repeats 5
Input preparation, precondition checks and output writing are outside Update() timing.
"""
import argparse
import csv
import json
from pathlib import Path
import re
import statistics
import subprocess
import xml.etree.ElementTree as ET


def arrays(path):
    root = ET.parse(path).getroot()
    piece = root.find("./PolyData/Piece")
    result = {"counts": piece.attrib}
    for section in piece:
        for index, array in enumerate(section.findall("DataArray")):
            key = f"{section.tag}/{array.get('Name', str(index))}"
            convert = float if array.get("type").startswith("Float") else int
            result[key] = [convert(x) for x in (array.text or "").split()]
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--input", type=Path, help="Use one existing closed connected triangle mesh")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    cases = [(str(args.input.resolve()), 0)] if args.input else [
        ("tube", 64), ("bent", 128), ("branch", 72)]
    summaries = []
    for case, resolution in cases:
        label = Path(case).stem
        samples = {"baseline": [], "optimized": []}
        reference = None
        rows = []
        for repeat in range(-1, args.repeats):  # One unreported warmup pair per case.
            order = ["baseline", "optimized"] if repeat % 2 == 0 else ["optimized", "baseline"]
            for variant in order:
                prefix = args.output / f"{label}-{variant}-{repeat}"
                command = [str(args.bin.resolve() / f"TestSkeleton{variant.title()}.exe"),
                           case, str(prefix.with_suffix(".vtp").resolve()), str(resolution)]
                completed = subprocess.run(command, text=True, capture_output=True)
                prefix.with_suffix(".log").write_text(completed.stdout + completed.stderr, encoding="utf-8")
                if completed.returncode:
                    raise RuntimeError(f"{variant} failed: {completed.stdout}\n{completed.stderr}")
                match = re.search(r"RESULT seconds=(\S+) points=(\d+) lines=(\d+)", completed.stdout)
                mesh = re.search(r"BEGIN .* points=(\d+) faces=(\d+)", completed.stdout)
                seconds = float(match[1])
                current = arrays(prefix.with_suffix(".vtp"))
                if reference is None:
                    reference = current
                if current != reference:
                    raise AssertionError(f"Saved output differs: {prefix}")
                if repeat >= 0:
                    samples[variant].append(seconds)
                    rows.append({"repeat": repeat, "variant": variant, "seconds": seconds})
                print(f"{label} repeat={repeat} {variant}: {seconds:.6f}s exact=1", flush=True)
        before = statistics.median(samples["baseline"])
        after = statistics.median(samples["optimized"])
        summary = dict(case=case, resolution=resolution, input_points=int(mesh[1]),
                       input_faces=int(mesh[2]), output_points=int(match[2]), output_lines=int(match[3]),
                       repeats=args.repeats, baseline_seconds=samples["baseline"],
                       optimized_seconds=samples["optimized"], baseline_median=before,
                       optimized_median=after, speedup=before / after,
                       reduction_percent=100 * (1 - after / before), all_arrays_exact=True)
        summaries.append(summary)
        with (args.output / f"{label}.csv").open("w", newline="", encoding="utf-8") as stream:
            writer = csv.DictWriter(stream, fieldnames=["repeat", "variant", "seconds"])
            writer.writeheader()
            writer.writerows(rows)
        (args.output / "summary.json").write_text(json.dumps(summaries, indent=2), encoding="utf-8")
        print(json.dumps(summary), flush=True)


if __name__ == "__main__":
    main()
