"""Compare tree -> add two Extras using one capped medium mesh and a real plugin.

Run baseline and optimized DLLs in separate pvpython processes. Optimized mode
also checks cache invalidation, raw-tree isolation and parallel/serial equality.
"""
import argparse
import hashlib
import json
import os
import re
import time
from pathlib import Path

import numpy as np
from paraview import servermanager
from paraview import simple as pv
from vtkmodules.util.numpy_support import vtk_to_numpy
from vtkmodules.vtkCommonCore import vtkIdList, vtkSMPTools
from vtkmodules.vtkCommonDataModel import vtkPolyData
from vtkmodules.vtkIOXML import vtkXMLPolyDataReader


def create(source):
    sm = servermanager.ProxyManager().NewProxy("filters", "SHYXVmtkOpeningCenterlines")
    f = servermanager._getPyProxy(sm)
    f.SetPropertyWithName("Input", source)
    f.SetPropertyWithName("ThresholdArrayName", ["CELLS", "EndpointIndex"])
    f.UpdatePipeline()
    f.UpdatePropertyInformation()
    return f


def signatures(data):
    """Compare each ordered path independently of append's global point IDs."""
    xyz = vtk_to_numpy(data.GetPoints().GetData())
    radius = vtk_to_numpy(data.GetPointData().GetArray("MaximumInscribedSphereRadius"))
    assert np.isfinite(xyz).all() and np.isfinite(radius).all() and (radius > 0).all()
    ids = vtkIdList()
    result = []
    for cell in range(data.GetNumberOfLines()):
        data.GetCellPoints(cell, ids)
        indices = [ids.GetId(i) for i in range(ids.GetNumberOfIds())]
        digest = hashlib.sha256(xyz[indices].tobytes())
        for i in range(data.GetPointData().GetNumberOfArrays()):
            array = data.GetPointData().GetArray(i)
            digest.update((array.GetName() or str(i)).encode())
            digest.update(vtk_to_numpy(array)[indices].tobytes())
        result.append(digest.hexdigest())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plugin", type=Path, required=True)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--mode", choices=["baseline", "optimized"], required=True)
    parser.add_argument("--repetitions", type=int, default=3)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    os.environ["VESPA_LOG_ENABLED"] = "1"
    os.environ["VESPA_LOG_DIR"] = str((args.output / "logs").resolve())
    pv.LoadPlugin(str(args.plugin.resolve()), remote=False)
    reader = vtkXMLPolyDataReader()
    reader.SetFileName(str(args.input.resolve()))
    reader.Update()
    mesh = reader.GetOutput()
    source = pv.TrivialProducer()
    source.GetClientSideObject().SetOutput(mesh)
    preview = create(source)
    names = list(preview.GetProperty("InletStatus").Available)
    assert len(names) == 22, names
    inlet = next(name for name in names if "SeedPoint: 131547" in name)
    others = [name for name in names if name != inlet]
    pv.Delete(preview)
    roles1 = ["0", others[0], "in", "0", others[1], "out"]
    roles2 = ["1", others[2], "in", "1", others[3], "out"]
    settings = {"InletStatus": [inlet], "ExcludedStatus": [], "CalculateCenterline": 1,
                "DelaunayBackend": 1, "AppendEndPointsToCenterlines": 1,
                "StopFastMarchingOnReachingTarget": 0, "FlipNormals": 0,
                "ComputeCenterlineAttributes": 0, "ExtractCenterlineBranches": 0,
                "ComputeCenterlineGeometry": 0}
    report = {"mode": args.mode, "input_sha256": hashlib.sha256(args.input.read_bytes()).hexdigest(),
              "plugin_sha256": hashlib.sha256(args.plugin.read_bytes()).hexdigest(),
              "points": mesh.GetNumberOfPoints(), "cells": mesh.GetNumberOfCells(),
              "smp_backend": vtkSMPTools.GetBackend(), "settings": settings,
              "extra_roles": roles1 + roles2, "runs": []}
    consumed = 0

    def apply(f, label, repetition):
        nonlocal consumed
        start = time.perf_counter()
        f.UpdateVTKObjects()
        f.UpdatePipeline()
        data = vtkPolyData()
        data.DeepCopy(servermanager.Fetch(f))
        # Native TrivialProducer data edits can be noticed only when Fetch drives
        # the VTK pipeline, so include result delivery in the wall measurement.
        seconds = time.perf_counter() - start
        paths = signatures(data)
        logs = list((args.output / "logs").glob("*/centerlines.log"))
        assert len(logs) == 1, logs
        text = logs[0].read_text(encoding="utf8")
        new = text[consumed:]
        consumed = len(text)
        row = {"label": label, "repetition": repetition, "seconds": seconds,
               "paths": len(paths), "points": data.GetNumberOfPoints(), "stages": []}
        for line in new.splitlines():
            match = re.search(r'context="([^"]*)" stage="([^"]*)" duration_ms=([\d.]+)', line)
            if match:
                row["stages"].append({"context": match[1], "stage": match[2],
                                      "seconds": float(match[3]) / 1000})
        row["main_tree_cache_hit"] = "main_tree_cache=hit" in new
        row["delaunay_builds"] = new.count("Starting Delaunay backend=")
        row["main_fast_marching"] = sum(s["stage"] == "Fast Marching" and
          s["context"] == "VMTK Opening Centerlines" for s in row["stages"])
        row["extra_fast_marching"] = sum(s["stage"] == "Fast Marching" and
          s["context"].startswith("Extra_") for s in row["stages"])
        peaks = re.findall(r"peak_active_solves=(\d+)", new)
        row["peak_active_solves"] = int(peaks[-1]) if peaks else None
        report["runs"].append(row)
        print(json.dumps(row), flush=True)
        return data, paths, row

    for repetition in range(args.repetitions):
        f = create(source)
        for key, value in settings.items():
            f.SetPropertyWithName(key, value)
        _, tree, cold = apply(f, "tree_initial", repetition)
        assert len(tree) == 21 and cold["delaunay_builds"] == 1
        f.SetPropertyWithName("ExtraColumnCount", 2)
        f.SetPropertyWithName("ExtraRoles", roles1 + roles2)
        _, combined, added = apply(f, "add_two_extras", repetition)
        assert len(combined) == 23 and combined[:21] == tree, "Main paths changed after adding Extras"
        assert added["delaunay_builds"] == 0 and added["extra_fast_marching"] == 2
        if args.mode == "optimized":
            assert added["main_tree_cache_hit"] and added["main_fast_marching"] == 0
            assert added["peak_active_solves"] == 2, "The two Extra jobs did not overlap"
        else:
            assert added["main_fast_marching"] == 1
        if args.mode == "optimized" and repetition == 0:
            # Each single Extra is a serial reference using exactly the SAME
            # Voronoi geometry, avoiding independent CGAL tie/order differences.
            f.SetPropertyWithName("ExtraRoles", roles1)
            _, one, row = apply(f, "serial_extra_1", repetition)
            assert one == combined[:22] and row["main_tree_cache_hit"]
            f.SetPropertyWithName("ExtraRoles", roles2)
            _, two, row = apply(f, "serial_extra_2", repetition)
            assert two[:21] == tree and two[-1] == combined[-1] and row["main_tree_cache_hit"]
            f.SetPropertyWithName("ExtraRoles", [])
            f.SetPropertyWithName("ComputeCenterlineAttributes", 1)
            data, _, row = apply(f, "postprocess_on", repetition)
            assert row["main_tree_cache_hit"] and data.GetPointData().GetArray("Abscissas") is not None
            f.SetPropertyWithName("ComputeCenterlineAttributes", 0)
            _, unprocessed, row = apply(f, "postprocess_off", repetition)
            assert row["main_tree_cache_hit"] and unprocessed == tree, "Postprocess polluted raw cache"
            f.SetPropertyWithName("AppendEndPointsToCenterlines", 0)
            _, _, row = apply(f, "append_changed", repetition)
            assert not row["main_tree_cache_hit"] and row["main_fast_marching"] == 1 and row["delaunay_builds"] == 0
            f.SetPropertyWithName("AppendEndPointsToCenterlines", 1)
            _, restored, row = apply(f, "append_restored", repetition)
            assert restored == tree and row["main_fast_marching"] == 1
            f.SetPropertyWithName("StopFastMarchingOnReachingTarget", 1)
            _, _, row = apply(f, "stop_changed", repetition)
            assert not row["main_tree_cache_hit"] and row["main_fast_marching"] == 1
            f.SetPropertyWithName("InletStatus", [others[4]])
            _, _, row = apply(f, "inlet_changed", repetition)
            assert not row["main_tree_cache_hit"] and row["main_fast_marching"] == 1 and row["delaunay_builds"] == 0
            f.SetPropertyWithName("ExcludedStatus", [others[5]])
            _, excluded, row = apply(f, "target_changed", repetition)
            assert len(excluded) == 20 and not row["main_tree_cache_hit"] and row["delaunay_builds"] == 0
            if repetition + 1 == args.repetitions:
                # Last test only: mutate real geometry and verify both caches fail.
                point = list(mesh.GetPoint(0))
                point[0] += 1e-5
                mesh.GetPoints().SetPoint(0, point)
                mesh.GetPoints().Modified()
                mesh.Modified()
                source.GetClientSideObject().Modified()
                _, _, row = apply(f, "geometry_changed", repetition)
                assert not row["main_tree_cache_hit"] and row["delaunay_builds"] == 1
        pv.Delete(f)
    # Geometry invalidation is also exercised for multi-repetition benchmarks,
    # after timing runs, so their input point coordinates remain identical.
    if args.mode == "optimized" and args.repetitions > 1:
        f = create(source)
        for key, value in settings.items(): f.SetPropertyWithName(key, value)
        apply(f, "geometry_reference", -1)
        point = list(mesh.GetPoint(0)); point[0] += 1e-5
        mesh.GetPoints().SetPoint(0, point); mesh.GetPoints().Modified(); mesh.Modified()
        source.GetClientSideObject().Modified()
        _, _, row = apply(f, "geometry_changed", -1)
        assert not row["main_tree_cache_hit"] and row["delaunay_builds"] == 1
        pv.Delete(f)
    (args.output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf8")
    print("EXTRA_CACHE_PASS", flush=True)


if __name__ == "__main__":
    main()
