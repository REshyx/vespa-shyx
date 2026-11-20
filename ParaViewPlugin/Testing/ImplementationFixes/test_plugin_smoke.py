"""Validate the rebuilt plugin in a fresh pvpython process without rendering or WSL."""
import argparse
import builtins
import hashlib
import json
from pathlib import Path

from paraview import servermanager
from paraview import simple as pv
from vtkmodules.vtkCommonCore import vtkDoubleArray, vtkPoints
from vtkmodules.vtkCommonDataModel import (
    vtkCompositeDataSet, vtkImageData, vtkPolyData, vtkUnstructuredGrid, VTK_HEXAHEDRON,
)


def producer(data):
    proxy = pv.TrivialProducer()
    proxy.GetClientSideObject().SetOutput(data)
    return proxy


def static_field():
    image = vtkImageData()
    image.SetDimensions(9, 9, 9)
    image.SetOrigin(-2, -2, -2)
    image.SetSpacing(.5, .5, .5)
    velocity = vtkDoubleArray()
    velocity.SetName("Velocity")
    velocity.SetNumberOfComponents(3)
    for i in range(image.GetNumberOfPoints()):
        x, y, _ = image.GetPoint(i)
        velocity.InsertNextTuple3(x, -y, 0)
    image.GetPointData().SetVectors(velocity)
    return producer(image)


def ftle_value(proxy):
    proxy.UpdatePipeline()
    output = servermanager.Fetch(proxy)
    center = output.GetNumberOfPoints() // 2
    assert output.GetPointData().GetArray("FTLEValid").GetValue(center) == 1
    assert output.GetPointData().GetArray("Velocity") is not None
    return output.GetPointData().GetArray("FTLE").GetValue(center)


def check_close(value, expected, name):
    if builtins.abs(value - expected) > 2e-6:
        raise AssertionError(f"{name}: {value} != {expected}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plugin", type=Path, required=True)
    args = parser.parse_args()
    namespace = {"__name__": __name__}
    pv.LoadPlugin(str(args.plugin.resolve()), remote=False, ns=namespace)

    ftle = namespace["SHYXFTLEFilter"](Input=static_field())
    ftle.SetPropertyWithName("VelocityArrayName", "Velocity")
    ftle.IntegrationTime = .2
    ftle.StepSize = .01
    forward = ftle_value(ftle)
    check_close(forward, 1, "steady forward FTLE")
    ftle.IntegrationTime = -.2
    backward = ftle_value(ftle)
    check_close(backward, 1, "steady backward FTLE")

    temporal = pv.ProgrammableSource(OutputDataSetType="vtkImageData")
    temporal.ScriptRequestInformation = '''
from vtkmodules.vtkCommonExecutionModel import vtkStreamingDemandDrivenPipeline as S
info = self.GetOutputInformation(0)
times = [0., .5, 1., 1.5, 2.]
info.Set(S.TIME_STEPS(), times, len(times))
info.Set(S.TIME_RANGE(), [0., 2.], 2)
'''
    temporal.Script = '''
from vtkmodules.vtkCommonCore import vtkDoubleArray
from vtkmodules.vtkCommonDataModel import vtkDataObject
from vtkmodules.vtkCommonExecutionModel import vtkStreamingDemandDrivenPipeline as S
info = self.GetOutputInformation(0)
t = info.Get(S.UPDATE_TIME_STEP()) if info.Has(S.UPDATE_TIME_STEP()) else 0.
output = self.GetOutputDataObject(0)
output.Initialize()
output.SetDimensions(9, 9, 9)
output.SetOrigin(-2, -2, -2)
output.SetSpacing(.5, .5, .5)
velocity = vtkDoubleArray()
velocity.SetName('Velocity')
velocity.SetNumberOfComponents(3)
for i in range(output.GetNumberOfPoints()):
    x, y, z = output.GetPoint(i)
    velocity.InsertNextTuple3((1+t)*x, -(1+t)*y, 0)
output.GetPointData().SetVectors(velocity)
output.GetInformation().Set(vtkDataObject.DATA_TIME_STEP(), t)
'''
    pathline = namespace["SHYXFTLEFilter"](Input=temporal)
    pathline.SetPropertyWithName("VelocityArrayName", "Velocity")
    pathline.SetPropertyWithName("AdvectionMode", 1)
    pathline.StartTime = .25
    pathline.IntegrationTime = .5
    pathline.StepSize = .01
    time_first = ftle_value(pathline)
    check_close(time_first, 1.5, "temporal FTLE at .25")
    pathline.StartTime = 1
    time_second = ftle_value(pathline)
    check_close(time_second, 2.25, "temporal FTLE at 1")

    points = vtkPoints()
    corners = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0),
               (0, 0, 1), (1, 0, 1), (1, 1, 1), (0, 1, 1)]
    for point in corners:
        points.InsertNextPoint(point)
    volume = vtkUnstructuredGrid()
    volume.SetPoints(points)
    volume.InsertNextCell(VTK_HEXAHEDRON, 8, list(range(8)))
    partition = namespace["SHYXDataSetToPartitionedCollection"](Input=producer(volume))
    partition.SetPropertyWithName("PartitionPointArrayName", "")
    assert partition.GetPropertyValue("RequireExodusCompatibility") == 1
    partition.UpdatePipeline()
    # Fetch's composite merge can discard vtkDataAssembly. Inspect the actual
    # local pipeline result here; the separate C++ suite checks IOSS serialization.
    collection = partition.GetClientSideObject().GetOutputDataObject(0)
    assembly = collection.GetDataAssembly()
    assert assembly.SelectNodes(["/IOSS/element_blocks/hexahedra"])
    assert collection.GetMetaData(0).Get(vtkCompositeDataSet.NAME()) == "hexahedra"
    # Exodus truth is expressed in physical cube planes, independent of VTK face ordering.
    plane_side = {(1, 0): 1, (0, 1): 2, (1, 1): 3, (0, 0): 4, (2, 0): 5, (2, 1): 6}
    seen = set()
    for block_index in range(collection.GetNumberOfPartitionedDataSets()):
        block = collection.GetPartitionedDataSet(block_index)
        for index in range(block.GetNumberOfPartitions()):
            surface = block.GetPartition(index)
            sides = surface.GetCellData().GetArray("element_side")
            if sides is None:
                continue
            for cell_index in range(surface.GetNumberOfCells()):
                cell = surface.GetCell(cell_index)
                coordinates = [surface.GetPoint(cell.GetPointId(j)) for j in range(cell.GetNumberOfPoints())]
                plane = [(axis, bound) for axis in range(3) for bound in (0, 1)
                         if builtins.all(builtins.abs(point[axis] - bound) < 1e-10 for point in coordinates)]
                assert len(plane) == 1
                expected = plane_side[plane[0]]
                assert sides.GetComponent(cell_index, 0) == 1
                assert sides.GetComponent(cell_index, 1) == expected
                seen.add(expected)
    assert seen == set(range(1, 7))

    # Pure coordinates, without vertex cells, must survive the default hull cleaning.
    cloud = vtkPolyData()
    cloud_points = vtkPoints()
    for point in [(0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 1)]:
        cloud_points.InsertNextPoint(point)
    cloud.SetPoints(cloud_points)
    hull = namespace["SHYXConvexHull"](Input=producer(cloud))
    hull.UpdatePipeline()
    assert servermanager.Fetch(hull).GetNumberOfPolys() == 4

    pxm = servermanager.ProxyManager()
    wsl = servermanager._getPyProxy(pxm.GetPrototypeProxy("filters", "SHYXPartitionedCollectionWslSimulation"))
    assert wsl.GetPropertyValue("WorkDirectory") == r"\\wsl.localhost\Ubuntu-24.04\home\shyx\Test"
    geometry = pxm.GetPrototypeProxy("representations", "GeometryRepresentation")
    assert geometry.GetProperty("GR_ShowVertex") is not None

    print("PLUGIN_SMOKE_PASS " + json.dumps({
        "plugin_sha256": hashlib.sha256(args.plugin.read_bytes()).hexdigest(),
        "steady_forward": forward, "steady_backward": backward,
        "pathline_start_025": time_first, "pathline_start_1": time_second,
        "hex_sides": sorted(seen), "pure_point_hull_faces": 4,
        "wsl_default": "normal UNC", "graph_exposed": True,
    }))


if __name__ == "__main__":
    main()
