"""Run with pvpython: compare the two accelerated backends on a capped vessel mesh.

Example: pvpython --no-mpi test_delaunay_backends.py --plugin VESPAPlugin.dll
  --input medium.vtp --output results --max-outlets 3
All centerline post-process options are enabled. The outlet limit keeps tracing
and branch extraction bounded; use --max-outlets 0 to include every opening.
"""
import argparse
import json
import os
import re
import time
from pathlib import Path

import numpy as np
from paraview import servermanager
from paraview import simple as pv
from vtkmodules.util.numpy_support import vtk_to_numpy
from vtkmodules.vtkCommonCore import vtkSMPTools
from vtkmodules.vtkIOXML import vtkXMLPolyDataReader, vtkXMLPolyDataWriter


def create(source):
    sm = servermanager.ProxyManager().NewProxy("filters", "SHYXVmtkOpeningCenterlines")
    assert sm is not None
    result = servermanager._getPyProxy(sm)
    result.SetPropertyWithName("Input", source)
    result.SetPropertyWithName("ThresholdArrayName", ["CELLS", "EndpointIndex"])
    result.UpdatePipeline()
    result.UpdatePropertyInformation()
    return result


def validate(data):
    assert data.GetNumberOfLines() > 0, "No centerlines"
    coordinates = vtk_to_numpy(data.GetPoints().GetData())
    assert np.isfinite(coordinates).all(), "Non-finite centerline coordinates"
    for name in ["MaximumInscribedSphereRadius", "Abscissas", "ParallelTransportNormals",
                 "Curvature", "Torsion", "FrenetTangent", "FrenetNormal", "FrenetBinormal"]:
        array = data.GetPointData().GetArray(name)
        assert array is not None, ("missing point array", name)
        assert np.isfinite(vtk_to_numpy(array)).all(), ("non-finite point array", name)
    for name in ["CenterlineIds", "TractIds", "GroupIds", "Blanking",
                 "Length", "Tortuosity"]:
        array = data.GetCellData().GetArray(name)
        assert array is not None, ("missing cell array", name)
        assert np.isfinite(vtk_to_numpy(array)).all(), ("non-finite cell array", name)
    radius = vtk_to_numpy(data.GetPointData().GetArray("MaximumInscribedSphereRadius"))
    assert (radius > 0).all(), "Non-positive centerline radius"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plugin", type=Path, required=True)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--max-outlets", type=int, default=3)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    os.environ["VESPA_LOG_ENABLED"] = "1"
    os.environ["VESPA_LOG_DIR"] = str((args.output / "logs").resolve())
    pv.LoadPlugin(str(args.plugin.resolve()), remote=False)

    reader = vtkXMLPolyDataReader()
    reader.SetFileName(str(args.input.resolve()))
    reader.Update()
    mesh = reader.GetOutput()
    assert mesh.GetNumberOfPolys() > 0
    source = pv.XMLPolyDataReader(FileName=[str(args.input.resolve())])
    source.UpdatePipeline()
    preview = create(source)
    assert preview.GetPropertyValue("CGALParallelDelaunayAvailable") == 1
    assert preview.SMProxy.GetProperty("DelaunayBackend").GetElement(0) == 1, "New proxy did not default to CGAL"
    names = list(preview.GetProperty("InletStatus").Available)
    assert len(names) >= 2, names
    seed_ids = [int(re.search(r"SeedPoint: (\d+)", name).group(1)) for name in names]
    # Choose an inlet on the largest cap (by cap triangle area), then the farthest
    # requested outlet seeds. The same roles are used for both backends.
    cells = vtk_to_numpy(mesh.GetPolys().GetConnectivityArray()).reshape(-1, 3)
    xyz = vtk_to_numpy(mesh.GetPoints().GetData())
    labels = vtk_to_numpy(mesh.GetCellData().GetArray("EndpointIndex"))
    areas = np.linalg.norm(np.cross(xyz[cells[:, 1]] - xyz[cells[:, 0]],
                                   xyz[cells[:, 2]] - xyz[cells[:, 0]]), axis=1) / 2
    cap_areas = {label: float(areas[labels == label].sum()) for label in np.unique(labels) if label > 0}
    def score(seed):
        incident = labels[np.any(cells == seed, axis=1)]
        return max((cap_areas.get(label, 0) for label in incident), default=0)
    inlet = max(range(len(names)), key=lambda i: score(seed_ids[i]))
    candidates = [i for i in range(len(names)) if i != inlet]
    candidates.sort(key=lambda i: float(np.linalg.norm(xyz[seed_ids[i]] - xyz[seed_ids[inlet]])), reverse=True)
    outlets = candidates[:args.max_outlets] if args.max_outlets > 0 else candidates
    removed = [names[i] for i in candidates if i not in outlets]
    pv.Delete(preview)
    report = {"input": str(args.input.resolve()), "points": mesh.GetNumberOfPoints(),
              "triangles": mesh.GetNumberOfPolys(), "detected_openings": len(names),
              "inlet": names[inlet], "outlets": [names[i] for i in outlets],
              "smp_backend": vtkSMPTools.GetBackend(),
              "smp_estimated_threads": vtkSMPTools.GetEstimatedNumberOfThreads(),
              "post_process": {"attributes": True, "branches": True, "geometry": True}, "runs": []}
    print("INPUT " + json.dumps(report), flush=True)

    for backend, label in [(0, "VTK_octree"), (1, "CGAL_parallel")]:
        f = create(source)
        for key, value in [("InletStatus", [names[inlet]]), ("ExcludedStatus", removed),
                           ("CalculateCenterline", 1), ("UseOctreeDelaunay", 1),
                           ("DelaunayBackend", backend), ("AppendEndPointsToCenterlines", 1),
                           ("ComputeCenterlineAttributes", 1), ("ExtractCenterlineBranches", 1),
                           ("ComputeCenterlineGeometry", 1)]:
            f.SetPropertyWithName(key, value)
        begin = time.perf_counter()
        f.UpdatePipeline()
        elapsed = time.perf_counter() - begin
        data = servermanager.Fetch(f)
        validate(data)
        writer = vtkXMLPolyDataWriter()
        writer.SetFileName(str((args.output / (label + ".vtp")).resolve()))
        writer.SetInputData(data)
        assert writer.Write() == 1
        result = {"backend": label, "seconds": elapsed,
                  "centerline_points": data.GetNumberOfPoints(), "centerline_cells": data.GetNumberOfCells()}
        report["runs"].append(result)
        print("RESULT " + json.dumps(result), flush=True)
        if backend == 1:
            servermanager.ProxyManager().RegisterProxy("sources", "CGAL_parallel_centerlines", f.SMProxy)
            view = pv.GetActiveViewOrCreate("RenderView")
            surface_display = pv.Show(source, view)
            surface_display.Opacity = 0.25
            line_display = pv.Show(f, view)
            line_display.LineWidth = 3
            line_display.DiffuseColor = [1.0, 0.2, 0.05]
            pv.SetActiveSource(f)
            pv.ResetCamera(view)
            pv.SaveState(str((args.output / "CGAL_parallel.pvsm").resolve()))
        # Exercise the public cache key on the same filter instance. New runs
        # must reuse geometry; switching the actual backend must rebuild it.
        if backend == 1:
            f.SetPropertyWithName("UseOctreeDelaunay", 0)
            f.UpdatePipeline()
            validate(servermanager.Fetch(f))
            f.SetPropertyWithName("DelaunayBackend", 0)
            f.SetPropertyWithName("UseOctreeDelaunay", 1)
            f.UpdatePipeline()
            validate(servermanager.Fetch(f))
        else:
            f.SetPropertyWithName("AppendEndPointsToCenterlines", 0)
            f.UpdatePipeline()
            validate(servermanager.Fetch(f))
        pv.Delete(f)

    logs = list((args.output / "logs").glob("*/centerlines.log"))
    assert len(logs) == 1, logs
    text = logs[0].read_text(encoding="utf-8")
    assert "CGAL parallel insertion" in text and "backend=CGAL_parallel" in text
    assert text.count("Starting Delaunay backend=VTK octree") == 2, "VTK cache or backend switch failed"
    assert text.count("Starting Delaunay backend=CGAL parallel") == 1, "CGAL cache was rebuilt unnecessarily"
    assert text.count("cache=hit") >= 2, "Voronoi geometry was not reused"
    geometry_times = re.findall(r'stage="Delaunay" duration_ms=([0-9.]+)', text)
    for result, milliseconds in zip(report["runs"], geometry_times):
        result["delaunay_seconds"] = float(milliseconds) / 1000
    report["cache_checks"] = "passed"
    report["log"] = str(logs[0].resolve())
    (args.output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("DELAUNAY_BACKENDS_PASS", flush=True)


if __name__ == "__main__":
    main()
