"""Run with pvpython; exercise all three production log channels in one process."""
import argparse
import json
import os
import re
from pathlib import Path

from paraview import servermanager
from paraview import simple as pv
from vtkmodules.vtkCommonCore import vtkDoubleArray, vtkPoints
from vtkmodules.vtkCommonDataModel import vtkCellArray, vtkPolyData, vtkUnstructuredGrid, VTK_TETRA
from vtkmodules.vtkFiltersCore import vtkCleanPolyData, vtkTriangleFilter, vtkTubeFilter


def producer(data):
    source = pv.TrivialProducer()
    source.GetClientSideObject().SetOutput(data)
    return source


def create(xml_name, source):
    sm = servermanager.ProxyManager().NewProxy("filters", xml_name)
    assert sm is not None, xml_name
    proxy = servermanager._getPyProxy(sm)
    proxy.SetPropertyWithName("Input", source)
    return proxy


def tetrahedron():
    points = vtkPoints()
    for point in [(0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 1)]:
        points.InsertNextPoint(*point)
    grid = vtkUnstructuredGrid()
    grid.SetPoints(points)
    grid.InsertNextCell(VTK_TETRA, 4, [0, 1, 2, 3])
    velocity = vtkDoubleArray()
    velocity.SetName("Velocity")
    velocity.SetNumberOfComponents(3)
    for _ in range(4):
        velocity.InsertNextTuple3(1, 0.1, 0)
    grid.GetPointData().SetVectors(velocity)
    return grid


def vessel():
    points = vtkPoints()
    for i in range(9):
        points.InsertNextPoint(0.04 * i * i, 0, i * 0.5)
    cells = vtkCellArray()
    cells.InsertNextCell(9)
    for i in range(9):
        cells.InsertCellPoint(i)
    line = vtkPolyData()
    line.SetPoints(points)
    line.SetLines(cells)
    tube = vtkTubeFilter()
    tube.SetInputData(line)
    tube.SetRadius(0.3)
    tube.SetNumberOfSides(16)
    tube.CappingOn()
    tube.Update()
    raw = tube.GetOutput()
    # Capping creates separate end-ring points; mark its polygons before cleaning.
    caps = vtkDoubleArray()
    caps.SetName("EndpointIndex")
    for i in range(raw.GetNumberOfCells()):
        caps.InsertNextValue(1 if i >= raw.GetNumberOfCells() - 2 else 0)
    raw.GetCellData().AddArray(caps)
    clean = vtkCleanPolyData()
    clean.SetInputData(raw)
    triangle = vtkTriangleFilter()
    triangle.SetInputConnection(clean.GetOutputPort())
    triangle.Update()
    result = vtkPolyData()
    result.DeepCopy(triangle.GetOutput())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plugin", type=Path, required=True)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--enabled", choices=["0", "1", "default"], required=True)
    args = parser.parse_args()
    assert not args.root.exists(), "use a fresh output root"
    if args.enabled == "default":
        os.environ.pop("VESPA_LOG_ENABLED", None)
        os.environ.pop("VESPA_REMESH_TIMING", None)
    else:
        os.environ["VESPA_LOG_ENABLED"] = args.enabled
        os.environ["VESPA_REMESH_TIMING"] = "1"  # explicit global disable must win
    os.environ["VESPA_LOG_DIR"] = str(args.root.resolve())
    pv.LoadPlugin(str(args.plugin.resolve()), remote=False)

    clebsch = create("SHYXClebschMapFilter", producer(tetrahedron()))
    clebsch.SetPropertyWithName("MaxIterations", 1)
    clebsch.SetPropertyWithName("OuterLoops", 1)
    clebsch.SetPropertyWithName("UseMKL", 0)
    clebsch.UpdatePipeline()
    assert servermanager.Fetch(clebsch).GetPointData().GetArray("Clebsch_Psi_S3") is not None

    sphere = pv.Sphere(ThetaResolution=12, PhiResolution=10)
    remesh = create("SHYXAdaptiveIsotropicRemesher", sphere)
    remesh.SetPropertyWithName("MinEdgeLength", 0.1)
    remesh.SetPropertyWithName("MaxEdgeLength", 0.3)
    remesh.SetPropertyWithName("NumberOfIterations", 1)
    remesh.UpdatePipeline()
    assert servermanager.Fetch(remesh).GetNumberOfCells() > 0

    centerlines = create("SHYXVmtkOpeningCenterlines", producer(vessel()))
    centerlines.SetPropertyWithName("ThresholdArrayName", ["CELLS", "EndpointIndex"])
    centerlines.UpdatePipeline()
    centerlines.UpdatePropertyInformation()
    names = centerlines.GetProperty("InletStatus").Available
    assert len(names) == 2, names
    centerlines.SetPropertyWithName("InletStatus", [names[0]])
    centerlines.SetPropertyWithName("CalculateCenterline", 1)
    centerlines.SetPropertyWithName("ExtraColumnCount", 2)
    centerlines.SetPropertyWithName("ExtraRoles", [
        "0", names[0], "in", "0", names[1], "out",
        "1", names[0], "in", "1", names[1], "out",
    ])
    centerlines.UpdatePipeline()
    assert servermanager.Fetch(centerlines).GetNumberOfCells() > 0

    # A second calculation must append to the same file with a fresh run ID.
    clebsch.SetPropertyWithName("RandomSeed", 43)
    clebsch.UpdatePipeline()
    if args.enabled == "0":
        assert not args.root.exists(), "global disable created diagnostic files"
        print("PLUGIN_LOG_DISABLED_PASS")
        return

    sessions = list(args.root.iterdir())
    assert len(sessions) == 1, sessions
    files = {p.name: p for p in sessions[0].iterdir()}
    assert set(files) == {"remesh.log", "centerlines.log", "clebsch.log"}, files
    pattern = re.compile(r'^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z '
                         r'(INFO|WARN|ERROR) pid=\d+ tid=\S+ run=\d+ context=".*" .*$')
    ids = {}
    for name, path in files.items():
        text = path.read_text(encoding="utf-8")
        assert all(pattern.fullmatch(line) for line in text.splitlines()), path
        assert "duration_ms=" in text, path
        ids[name] = sorted(set(re.findall(r' run=(\d+) ', text)))
    assert len(ids["clebsch.log"]) == 2, ids
    centerline_text = files["centerlines.log"].read_text(encoding="utf-8")
    assert 'context="Extra_1 inlet=' in centerline_text, centerline_text
    assert 'context="Extra_2 inlet=' in centerline_text, centerline_text
    assert len(ids["centerlines.log"]) == 1, ids
    assert len({item for items in ids.values() for item in items}) == sum(map(len, ids.values())), ids
    print(json.dumps({"session": str(sessions[0]), "run_ids": ids}, ensure_ascii=False))
    print("PLUGIN_LOG_ENABLED_PASS")


if __name__ == "__main__":
    main()
