"""Sample the whole-body CFD field onto the small grid.

The heavy geometric work (which source tetrahedron contains which destination
point) is done once by ``build_map.py``.  Here we only read one time step of
``pressure`` / ``velocity`` out of the source ``.vtkhdf``, blend the four
corner values of each tetrahedron with the pre-computed barycentric weights,
and write the result as a ``.vtu`` on the small grid.

Usage:
    python sample.py                      # step 0 -> workdir/out/step_0000.vtu
    python sample.py --step 240
    python sample.py --steps 0,120,240
"""
from __future__ import annotations

import argparse
import os
import sys
import time

import h5py
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vtu_io import read_vtu, write_vtu  # noqa: E402

DEFAULT_SOURCE = r"C:\Users\18490\Downloads\vtkhdf6-final\wholebody-6cycle.vtkhdf"
DEFAULT_DEST = r"C:\Users\18490\Desktop\wholebody4resample_1.vtu"
DEFAULT_WORKDIR = os.path.join(os.environ.get("TEMP", "."), "wholebody_sampling")


def load_map(path):
    data = np.load(path)
    return data["idx"], data["w"], data["status"], data["sdist"]


def sample_step(fh, step, npoints, idx, w):
    """Blend the source fields of one time step onto the destination points."""
    lo = step * npoints
    hi = lo + npoints
    pressure = fh["VTKHDF/PointData/pressure"][lo:hi, 0]
    velocity = fh["VTKHDF/PointData/velocity"][lo:hi, :]

    npnt = len(idx)
    p_out = np.zeros(npnt, np.float32)
    v_out = np.zeros((npnt, 3), np.float32)
    for k in range(4):
        wk = w[:, k]
        p_out += wk * pressure[idx[:, k]]
        v_out += wk[:, None] * velocity[idx[:, k]]
    return p_out, v_out


def report(name, p_out, v_out, status, sdist):
    speed = np.linalg.norm(v_out, axis=1)
    nbad_p = int(np.count_nonzero(~np.isfinite(p_out)))
    nbad_v = int(np.count_nonzero(~np.isfinite(v_out)))
    nzero = int(np.count_nonzero(speed == 0.0))
    print("%s: %d points  snapped=%d (%.2f%%)  non-finite p=%d v=%d  |U|=0 at %d points"
          % (name, len(p_out), int(status.sum()), 100.0 * status.mean(), nbad_p, nbad_v, nzero))
    print("    pressure  min %+.6e  max %+.6e  mean %+.6e"
          % (np.nanmin(p_out), np.nanmax(p_out), np.nanmean(p_out)))
    print("    |U|       min %.6e  max %.6e  mean %.6e  p99 %.6e"
          % (speed.min(), speed.max(), speed.mean(), np.percentile(speed, 99)))
    if status.any():
        print("    snapped points: |U| mean %.6e (rest %.6e), snap distance max %.2e"
              % (speed[status == 1].mean(), speed[status == 0].mean(), sdist.max()))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", default=DEFAULT_SOURCE)
    parser.add_argument("--dest", default=DEFAULT_DEST)
    parser.add_argument("--map", default=None, help="map.npz from build_map.py")
    parser.add_argument("--step", type=int, default=0, help="time step index (0-based)")
    parser.add_argument("--steps", default=None, help="comma separated step indices")
    parser.add_argument("--out", default=None, help="output .vtu (single step only)")
    parser.add_argument("--outdir", default=None, help="output directory for --steps")
    args = parser.parse_args(argv)

    map_path = args.map or os.path.join(DEFAULT_WORKDIR, "map.npz")
    outdir = args.outdir or os.path.join(DEFAULT_WORKDIR, "out")
    steps = ([int(s) for s in args.steps.split(",")] if args.steps else [args.step])

    idx, w, status, sdist = load_map(map_path)
    print("map: %s  (%d points, %d snapped)" % (map_path, len(idx), int(status.sum())), flush=True)

    geometry = read_vtu(args.dest)
    npoints_dest = geometry["npoints"]
    if npoints_dest != len(idx):
        raise SystemExit("map has %d points but %s has %d" % (len(idx), args.dest, npoints_dest))

    os.makedirs(outdir, exist_ok=True)
    with h5py.File(args.source, "r") as fh:
        npoints_src = int(fh["VTKHDF/NumberOfPoints"][0])
        times = fh["VTKHDF/Steps/Values"][:]
        print("source: %d points/step, %d steps" % (npoints_src, len(times)), flush=True)

        for step in steps:
            if not 0 <= step < len(times):
                raise SystemExit("step %d out of range 0..%d" % (step, len(times) - 1))
            t0 = time.time()
            p_out, v_out = sample_step(fh, step, npoints_src, idx, w)
            dt = time.time() - t0
            report("step %d (t=%.3f)" % (step, times[step]), p_out, v_out, status, sdist)

            out = args.out if (args.out and len(steps) == 1) else \
                os.path.join(outdir, "step_%04d.vtu" % step)
            mask = np.ones(len(idx), np.uint8)
            write_vtu(out, npoints_dest, geometry["ncells"], geometry["arrays"],
                      [("pressure", p_out), ("velocity", v_out),
                       ("vtkValidPointMask", mask), ("SampleStatus", status),
                       ("SnapDistance", sdist)],
                      time_value=float(times[step]))
            print("    -> %s (%.1f MB, %.1fs read+blend)"
                  % (out, os.path.getsize(out) / 1e6, dt), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
