"""Minimal reader/writer for the legacy VTK XML ``UnstructuredGrid`` format.

Only the "appended raw" layout is supported, which is what ParaView writes and
what this tool needs: a small grid geometry is read once from an existing
``.vtu`` and re-emitted with new point data.  Reading keeps every array as raw
bytes so the geometry can be copied through untouched.
"""
from __future__ import annotations

import re
import struct

import numpy as np

# VTK type name -> numpy dtype used for writing
_VTK_TO_NP = {
    "Float32": "<f4",
    "Float64": "<f8",
    "Int32": "<i4",
    "Int64": "<i8",
    "UInt8": "u1",
    "UInt32": "<u4",
    "UInt64": "<u8",
}


def read_vtu(path):
    """Return ``{npoints, ncells, arrays}`` with arrays as ``{name: (attrs, bytes)}``."""
    with open(path, "rb") as fh:
        raw = fh.read()
    pos = raw.find(b"<AppendedData")
    if pos < 0:
        raise ValueError("%s: not an appended-format .vtu" % path)
    head = raw[:pos].decode("ascii", "replace")
    underscore = raw.find(b"_", pos) + 1

    arrays = {}
    for match in re.finditer(r"<DataArray([^>]*?)/>", head):
        attrs = dict(re.findall(r'(\w+)="([^"]*)"', match.group(1)))
        offset = int(attrs["offset"])
        nbytes = struct.unpack_from("<Q", raw, underscore + offset)[0]
        payload = raw[underscore + offset + 8: underscore + offset + 8 + nbytes]
        if len(payload) != nbytes:
            raise ValueError("%s: truncated array %r" % (path, attrs.get("Name")))
        arrays[attrs["Name"]] = (attrs, payload)

    npoints = int(re.search(r'NumberOfPoints="(\d+)"', head).group(1))
    ncells = int(re.search(r'NumberOfCells="(\d+)"', head).group(1))
    return {"npoints": npoints, "ncells": ncells, "arrays": arrays}


def write_vtu(path, npoints, ncells, geometry, point_arrays, time_value=None):
    """Write an appended-format .vtu.

    ``geometry``      : dict produced by :func:`read_vtu` (``arrays`` of the source mesh)
    ``point_arrays``  : list of ``(name, ndarray)``; dtype decides the VTK type
    ``time_value``    : float written into FieldData as ``TimeValue``
    """
    blocks = []  # (section, name, vtk_type, ncomp, ntuples, payload)

    if time_value is not None:
        blocks.append(("FieldData", "TimeValue", "Float64", 0, 1,
                       np.asarray([time_value], dtype="<f8").tobytes()))

    for name, arr in point_arrays:
        arr = np.ascontiguousarray(arr)
        vtk_type, ncomp = _np_to_vtk(arr)
        flat = arr.reshape(len(arr), -1) if arr.ndim > 1 else arr.reshape(len(arr), 1)
        blocks.append(("PointData", name, vtk_type, ncomp, len(arr), np.ascontiguousarray(flat).tobytes()))

    blocks.append(("Points", "Points", "Float64", 3, npoints, geometry["Points"][1]))
    blocks.append(("Cells", "connectivity", "Int64", 0, 0, geometry["connectivity"][1]))
    blocks.append(("Cells", "offsets", "Int64", 0, 0, geometry["offsets"][1]))
    blocks.append(("Cells", "types", "UInt8", 0, 0, geometry["types"][1]))

    offset = 0
    offsets = []
    for block in blocks:
        offsets.append(offset)
        offset += 8 + len(block[5])

    def tag(section, name, vtk_type, ncomp, ntuples, off):
        extra = ""
        if ncomp:
            extra += ' NumberOfComponents="%d"' % ncomp
        if section == "FieldData":
            extra += ' NumberOfTuples="%d"' % ntuples
        return ('        <DataArray type="%s" Name="%s"%s format="appended" offset="%d"/>\n'
                % (vtk_type, name, extra, off))

    xml = ['<?xml version="1.0"?>\n',
           '<VTKFile type="UnstructuredGrid" version="1.0" byte_order="LittleEndian" header_type="UInt64">\n',
           "  <UnstructuredGrid>\n"]
    field = [(b, o) for b, o in zip(blocks, offsets) if b[0] == "FieldData"]
    if field:
        xml.append("    <FieldData>\n")
        for b, o in field:
            xml.append(tag(*b[:5], o))
        xml.append("    </FieldData>\n")
    xml.append('    <Piece NumberOfPoints="%d" NumberOfCells="%d">\n' % (npoints, ncells))
    xml.append("      <PointData>\n")
    for b, o in zip(blocks, offsets):
        if b[0] == "PointData":
            xml.append(tag(*b[:5], o))
    xml.append("      </PointData>\n")
    xml.append("      <CellData>\n      </CellData>\n")
    xml.append("      <Points>\n")
    for b, o in zip(blocks, offsets):
        if b[0] == "Points":
            xml.append(tag(*b[:5], o))
    xml.append("      </Points>\n")
    xml.append("      <Cells>\n")
    for b, o in zip(blocks, offsets):
        if b[0] == "Cells":
            xml.append(tag(*b[:5], o))
    xml.append("      </Cells>\n")
    xml.append("    </Piece>\n  </UnstructuredGrid>\n")
    xml.append('  <AppendedData encoding="raw">\n   _')

    with open(path, "wb") as fh:
        fh.write("".join(xml).encode("ascii"))
        for block in blocks:
            fh.write(struct.pack("<Q", len(block[5])))
            fh.write(block[5])
        fh.write(b"\n  </AppendedData>\n</VTKFile>\n")


def _np_to_vtk(arr):
    kind = arr.dtype.str[1:]
    table = {"f4": "Float32", "f8": "Float64", "i4": "Int32", "i8": "Int64",
             "u1": "UInt8", "u4": "UInt32", "u8": "UInt64"}
    if kind not in table:
        raise TypeError("unsupported dtype %s" % arr.dtype)
    ncomp = 1 if arr.ndim == 1 else arr.shape[1]
    return table[kind], ncomp
