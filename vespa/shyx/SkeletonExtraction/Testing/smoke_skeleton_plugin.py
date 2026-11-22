"""Load the rebuilt plugin in a fresh pvpython process and exercise its proxy."""
import argparse
import json
from pathlib import Path

from paraview import servermanager, simple

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--plugin", type=Path, required=True)
parser.add_argument("--output", type=Path, required=True)
args = parser.parse_args()
args.output.mkdir(parents=True, exist_ok=True)
simple.LoadPlugin(str(args.plugin.resolve()), remote=False)
sphere = simple.Sphere(ThetaResolution=32, PhiResolution=24)
surface = simple.Transform(Input=sphere)
surface.Transform.Scale = [1, 1, 4]
surface.UpdatePipeline()
simple.SaveData(str((args.output / "input.vtp").resolve()), proxy=surface)
skeleton = servermanager.filters.SHYXSkeletonExtraction(Input=surface)
expected = dict(MaxTriangleAngle=110, MinEdgeLength=0, MaxIterations=500,
                AreaThreshold=1e-4, QualitySpeedTradeoff=0.1,
                MediallyCentered=1, MediallyCenteredSpeedTradeoff=0.2,
                AppendCapEndpoints=0)
for name, value in expected.items():
    actual = skeleton.GetPropertyValue(name)
    if actual != value:
        raise AssertionError(f"Default changed: {name}={actual}, expected {value}")
skeleton.UpdatePipeline()
data = servermanager.Fetch(skeleton)
if data.GetNumberOfPoints() == 0 or data.GetNumberOfLines() == 0:
    raise AssertionError("Plugin proxy returned an empty skeleton")
simple.SaveData(str((args.output / "optimized.vtp").resolve()), proxy=skeleton,
                DataMode="Ascii")
report = dict(plugin=str(args.plugin.resolve()), defaults=expected,
              output_points=data.GetNumberOfPoints(), output_lines=data.GetNumberOfLines())
(args.output / "smoke.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
print("SKELETON_PLUGIN_PASS", json.dumps(report))
