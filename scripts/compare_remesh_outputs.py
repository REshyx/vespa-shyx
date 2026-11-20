"""Compare complete saved remesh geometry, connectivity and numeric attributes (pvpython)."""
import argparse
import json
from pathlib import Path

import numpy as np
from vtkmodules.vtkIOXML import vtkXMLPolyDataReader
from vtkmodules.util.numpy_support import vtk_to_numpy


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', required=True)
    parser.add_argument('--after', required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    readers = []
    for filename in (args.before, args.after):
        reader = vtkXMLPolyDataReader()
        reader.SetFileName(str(Path(filename).resolve()))
        reader.Update()
        readers.append(reader)
    before, after = (reader.GetOutput() for reader in readers)
    if not before.GetNumberOfCells() or not after.GetNumberOfCells():
        raise RuntimeError('Missing output geometry')
    a, b = (vtk_to_numpy(mesh.GetPoints().GetData()) for mesh in (before, after))
    same_shape = a.shape == b.shape
    points_equal = same_shape and np.array_equal(a, b, equal_nan=True)
    max_delta = float(np.max(np.abs(a.astype(np.float64) - b))) if same_shape else None
    connectivity = {}
    for name, accessor in (('verts', 'GetVerts'), ('lines', 'GetLines'),
                           ('polys', 'GetPolys'), ('strips', 'GetStrips')):
        ca, cb = (getattr(mesh, accessor)() for mesh in (before, after))
        connectivity[name] = all(np.array_equal(vtk_to_numpy(getattr(ca, field)()),
                                                vtk_to_numpy(getattr(cb, field)()))
                                 for field in ('GetOffsetsArray', 'GetConnectivityArray'))
    attributes = {}
    for name, accessor in (('point', 'GetPointData'), ('cell', 'GetCellData')):
        da, db = (getattr(mesh, accessor)() for mesh in (before, after))
        names_a = {da.GetArrayName(i) for i in range(da.GetNumberOfArrays())}
        names_b = {db.GetArrayName(i) for i in range(db.GetNumberOfArrays())}
        attributes[name + '_array_names'] = names_a == names_b
        for array_name in sorted(names_a | names_b):
            aa, ab = da.GetArray(array_name), db.GetArray(array_name)
            attributes[name + '/' + array_name] = bool(aa is not None and ab is not None and
                aa.GetDataType() == ab.GetDataType() and
                np.array_equal(vtk_to_numpy(aa), vtk_to_numpy(ab), equal_nan=True))
    exact = points_equal and all(connectivity.values()) and all(attributes.values())
    report = {
        'before': str(Path(args.before).resolve()), 'after': str(Path(args.after).resolve()),
        'points_before': before.GetNumberOfPoints(), 'points_after': after.GetNumberOfPoints(),
        'cells_before': before.GetNumberOfCells(), 'cells_after': after.GetNumberOfCells(),
        'points_exact': bool(points_equal), 'maximum_point_coordinate_difference': max_delta,
        'connectivity_exact': connectivity, 'attributes_exact': attributes,
        'exact': bool(exact),
    }
    Path(args.report).write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report, indent=2), flush=True)
    if not exact:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
