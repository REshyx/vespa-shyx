"""Read-only audit probes for the existing VESPA DLL; run with pvpython.

Example (PowerShell, from the repository root):
  & 'C:/Program Files/ParaView 6.0.1/bin/pvpython.exe' docs/audit_flow_client_probe_2026-11-19.py

No build, rendering, data export, or user state changes are performed. Results
describe the DLL passed to --plugin, which may differ from the current source.
"""

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import xml.etree.ElementTree as ET

import paraview
from paraview import servermanager
from paraview import simple


def emit(kind, **values):
    print(json.dumps({"probe": kind, **values}, ensure_ascii=False), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--plugin", type=Path)
    args = parser.parse_args()
    plugin = args.plugin or args.repo / "build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll"
    emit("binary", path=str(plugin), modified_utc=datetime.fromtimestamp(
        plugin.stat().st_mtime, timezone.utc).isoformat())
    # ParaView treats an empty ns dictionary as omitted, so keep it truthy.
    constructors = {"__name__": __name__}
    simple.LoadPlugin(str(plugin), remote=False, ns=constructors)
    pxm = servermanager.ProxyManager()

    # No proxy instances are created by the constructor-name inventory.
    for path in sorted((args.repo / "vespa/shyx").glob("*/*.xml")):
        for group in ET.parse(path).getroot().findall("ProxyGroup"):
            if group.get("name") not in ("filters", "sources"):
                continue
            for proxy in group:
                name = proxy.get("name")
                if not name:
                    continue
                python_name = paraview.make_name_valid(proxy.get("label", name))
                if python_name != name:
                    emit("constructor_name", sm_xml=name, python=python_name,
                         xml_callable=callable(constructors.get(name)),
                         python_callable=callable(constructors.get(python_name)))

    # Verify raw SM-key access without relying on label-derived dot attributes.
    geometry = pxm.GetPrototypeProxy("representations", "GeometryRepresentation")
    display = servermanager._getPyProxy(geometry)
    old_scale = display.GetPropertyValue("AS_TimeScale")
    display.SetPropertyWithName("AS_TimeScale", 0.625)
    emit("display_sm_key", raw_dot_class_property=isinstance(
             getattr(type(display), "AS_TimeScale", None), property),
         value=display.GetPropertyValue("AS_TimeScale"))
    display.SetPropertyWithName("AS_TimeScale", old_scale)

    # Linear steady field u=(x,-y,0): exact interior FTLE is 1 for nonzero T.
    source = simple.ProgrammableSource()
    source.OutputDataSetType = "vtkImageData"
    source.Script = """
from vtkmodules.vtkCommonCore import vtkDoubleArray
out = self.GetOutput()
out.SetDimensions(5, 5, 5)
out.SetOrigin(-1, -1, -1)
out.SetSpacing(0.5, 0.5, 0.5)
velocity = vtkDoubleArray()
velocity.SetName('Velocity')
velocity.SetNumberOfComponents(3)
for i in range(out.GetNumberOfPoints()):
    x, y, z = out.GetPoint(i)
    velocity.InsertNextTuple3(x, -y, 0)
out.GetPointData().SetVectors(velocity)
"""
    source.UpdatePipeline()
    ftle = constructors["SHYXFTLEFilter"](Input=source)
    ftle.SetPropertyWithName("VelocityArrayName", "Velocity")
    ftle.SetPropertyWithName("IntegrationTime", 0.2)
    ftle.SetPropertyWithName("StepSize", 0.01)
    ftle.UpdatePipeline()
    data = servermanager.Fetch(ftle)
    result = data.GetPointData().GetArray("FTLE")
    emit("ftle_linear_field", points=data.GetNumberOfPoints(),
         expected_center=1.0, actual_center=result.GetTuple1(62) if result else None,
         range=result.GetRange() if result else None,
         raw_velocity_dot_attribute=hasattr(ftle, "VelocityArrayName"),
         generated_velocity_dot_attribute=hasattr(ftle, "VelocityArray"))

    tracer = constructors["SHYXInteractiveStreamTracer"](FlowField=source)
    tracer.SetPropertyWithName("SelectInputVectors", ["POINTS", "Velocity"])
    tracer.SetPropertyWithName("SeedShape", 0)
    tracer.SetPropertyWithName("LinePoint1", [-0.5, 0.0, -0.5])
    tracer.SetPropertyWithName("LinePoint2", [0.5, 0.0, 0.5])
    tracer.SetPropertyWithName("LineSnapPoint1", 0)
    tracer.SetPropertyWithName("LineSnapPoint2", 0)
    tracer.SetPropertyWithName("LineResolution", 20)
    tracer.UpdatePipeline()
    emit("interactive_line_seeds", expected=21,
         actual=tracer.GetDataInformation(1).GetNumberOfPoints())
    simple.Delete(tracer)
    simple.Delete(ftle)
    simple.Delete(source)


if __name__ == "__main__":
    main()
