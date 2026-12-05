"""Sample all time steps in parallel and write one compact .vtkhdf.

Everything is 32-bit and the geometry is stored once: the output holds the
small grid (points / connectivity / offsets / types) a single time plus one
``PointData`` block for the whole time series, with ``Steps/PointOffsets`` all
zero and ``Steps/PointDataOffsets`` pointing at each step.  That is the same
layout as the source file, but with only ``pressure`` and ``velocity`` written.

Layout / size for 480 steps on 1,391,862 points:

    Points float32            16.7 MB
    Connectivity int32        98.7 MB
    Offsets int32             24.7 MB
    Types uint8                6.2 MB
    pressure  (480*M, 1) f32   2.7 GB
    velocity  (480*M, 3) f32   8.0 GB
    -------------------------------------------------
    total                    ~10.8 GB

Workers take contiguous ranges of time steps, read those rows straight out of
the source HDF5 and write raw float32 shards; the parent then streams the
shards into the final file in order.  Shards are deleted afterwards.

Usage:
    python sample_all.py                    # all 480 steps, 8 processes
    python sample_all.py --limit 8 --procs 4
    python sample_all.py --out D:\\work\\wholebody-compact.vtkhdf --keep-shards
"""
from __future__ import annotations

import argparse
import os
import sys
import time
from concurrent.futures import ProcessPoolExecutor, as_completed

import h5py
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vtu_io import read_vtu  # noqa: E402

DEFAULT_SOURCE = r"C:\Users\18490\Downloads\vtkhdf6-final\wholebody-6cycle.vtkhdf"
DEFAULT_DEST = r"C:\Users\18490\Desktop\wholebody4resample_1.vtu"
DEFAULT_WORKDIR = os.path.join(os.environ.get("TEMP", "."), "wholebody_sampling")
COPY_CHUNK = 64 * 1024 * 1024


def _load_map(path):
    data = np.load(path)
    return data["idx"].astype(np.int32), data["w"].astype(np.float32)


def _blend(values, idx, w):
    out = np.zeros(len(idx), np.float32)
    for k in range(4):
        out += w[:, k] * values[idx[:, k]]
    return out


def _worker(rank, steps, source, map_path, shard_p, shard_v):
    idx, w = _load_map(map_path)
    t0 = time.time()
    with h5py.File(source, "r") as f:
        npoints = int(f["VTKHDF/NumberOfPoints"][0])
        pressure = f["VTKHDF/PointData/pressure"]
        velocity = f["VTKHDF/PointData/velocity"]
        with open(shard_p, "wb") as fp, open(shard_v, "wb") as fv:
            for step in steps:
                lo = step * npoints
                hi = lo + npoints
                p = _blend(pressure[lo:hi, 0], idx, w)
                v = np.stack([_blend(velocity[lo:hi, d], idx, w) for d in range(3)], axis=1)
                fp.write(p.tobytes())
                fv.write(v.tobytes())
    return rank, len(steps), time.time() - t0


def _write_geometry(group, dest, nsteps):
    """Write the 32-bit geometry, stored once."""
    info = read_vtu(dest)
    points = np.frombuffer(info["arrays"]["Points"][1], dtype="<f8").astype(np.float32)
    conn = np.frombuffer(info["arrays"]["connectivity"][1], dtype="<i8").astype(np.int32)
    offsets = np.frombuffer(info["arrays"]["offsets"][1], dtype="<i8").astype(np.int32)
    types = np.frombuffer(info["arrays"]["types"][1], dtype=np.uint8)

    ncells = info["ncells"]
    npoints = info["npoints"]
    if len(offsets) == ncells:            # end-offset convention in the .vtu
        offsets = np.concatenate(([0], offsets)).astype(np.int32)
    assert len(offsets) == ncells + 1, (len(offsets), ncells)
    assert int(offsets[-1]) == len(conn) == 4 * ncells, (offsets[-1], len(conn), ncells)

    group.create_dataset("Points", data=points.reshape(-1, 3))
    group.create_dataset("Connectivity", data=conn)
    group.create_dataset("Offsets", data=offsets)
    group.create_dataset("Types", data=types)
    group.create_dataset("NumberOfPoints", data=np.full(nsteps, npoints, np.int64))
    group.create_dataset("NumberOfCells", data=np.full(nsteps, ncells, np.int64))
    group.create_dataset("NumberOfConnectivityIds", data=np.full(nsteps, len(conn), np.int64))
    return npoints, ncells, len(conn)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", default=DEFAULT_SOURCE)
    parser.add_argument("--dest", default=DEFAULT_DEST)
    parser.add_argument("--map", default=None)
    parser.add_argument("--out", default=None)
    parser.add_argument("--workdir", default=DEFAULT_WORKDIR)
    parser.add_argument("--procs", type=int, default=8)
    parser.add_argument("--limit", type=int, default=0, help="only the first N steps (debug)")
    parser.add_argument("--keep-shards", action="store_true")
    args = parser.parse_args(argv)

    map_path = args.map or os.path.join(args.workdir, "map.npz")
    out = args.out or os.path.join(args.workdir, "wholebody-6cycle-Resample-compact.vtkhdf")
    shard_dir = os.path.join(args.workdir, "shards")
    os.makedirs(shard_dir, exist_ok=True)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)

    with h5py.File(args.source, "r") as f:
        nsteps = len(f["VTKHDF/Steps/Values"])
        npoints_src = int(f["VTKHDF/NumberOfPoints"][0])
        times = f["VTKHDF/Steps/Values"][:]
    if args.limit:
        nsteps = min(nsteps, args.limit)
        times = times[:nsteps]
    print("steps=%d  source points/step=%d  procs=%d" % (nsteps, npoints_src, args.procs), flush=True)

    # ---- metadata first: it fails fast on a bad destination file
    with h5py.File(out, "w") as f:
        group = f.create_group("VTKHDF")
        group.attrs["Type"] = np.bytes_("UnstructuredGrid")
        group.attrs["Version"] = np.array([2, 0], np.int64)
        npoints, ncells, nconn = _write_geometry(group, args.dest, nsteps)
        print("geometry: %d points, %d cells, %d connectivity ids" % (npoints, ncells, nconn), flush=True)

        steps = group.create_group("Steps")
        steps.attrs["NSteps"] = np.array([nsteps], np.int64)
        steps.create_dataset("Values", data=times.astype(np.float64))
        steps.create_dataset("PointOffsets", data=np.zeros(nsteps, np.int64))
        steps.create_dataset("CellOffsets", data=np.zeros(nsteps, np.int64))
        steps.create_dataset("ConnectivityIdOffsets", data=np.zeros(nsteps, np.int64))
        steps.create_dataset("PartOffsets", data=np.zeros(nsteps, np.int64))
        point_offsets = (np.arange(nsteps, dtype=np.int64)) * npoints
        pd_off = steps.create_group("PointDataOffsets")
        pd_off.create_dataset("pressure", data=point_offsets)
        pd_off.create_dataset("velocity", data=point_offsets)

        point_data = group.create_group("PointData")
        point_data.create_dataset("pressure", shape=(nsteps * npoints, 1), dtype="<f4")
        point_data.create_dataset("velocity", shape=(nsteps * npoints, 3), dtype="<f4")

    # ---- run workers over contiguous step ranges
    bounds = np.linspace(0, nsteps, args.procs + 1).astype(int)
    tasks = []
    for rank in range(args.procs):
        lo, hi = bounds[rank], bounds[rank + 1]
        if hi <= lo:
            continue
        tasks.append((rank, list(range(lo, hi)),
                      args.source, map_path,
                      os.path.join(shard_dir, "shard_%02d_p.bin" % rank),
                      os.path.join(shard_dir, "shard_%02d_v.bin" % rank)))

    t0 = time.time()
    print("sampling %d steps in %d shards ..." % (nsteps, len(tasks)), flush=True)
    results = []
    with ProcessPoolExecutor(max_workers=args.procs) as pool:
        futures = [pool.submit(_worker, *task) for task in tasks]
        for fut in as_completed(futures):
            rank, count, dt = fut.result()
            results.append((rank, count, dt))
            print("  shard %d: %d steps in %.1fs (%.2f s/step)"
                  % (rank, count, dt, dt / max(count, 1)), flush=True)
    print("sampling done in %.1fs" % (time.time() - t0), flush=True)

    # ---- stream shards into the final file, in step order
    t0 = time.time()
    print("assembling %s ..." % out, flush=True)
    with h5py.File(out, "a") as f:
        pressure = f["VTKHDF/PointData/pressure"]
        velocity = f["VTKHDF/PointData/velocity"]
        for rank, count, _ in sorted(results):
            row = 0
            with open(os.path.join(shard_dir, "shard_%02d_p.bin" % rank), "rb") as fp, \
                 open(os.path.join(shard_dir, "shard_%02d_v.bin" % rank), "rb") as fv:
                while True:
                    chunk = fp.read(COPY_CHUNK)
                    if not chunk:
                        break
                    values = np.frombuffer(chunk, dtype="<f4")
                    nrows = len(values) // 1
                    lo = int(bounds[rank] * npoints) + row
                    pressure[lo:lo + nrows, 0] = values
                    vchunk = np.frombuffer(fv.read(nrows * 3 * 4), dtype="<f4").reshape(nrows, 3)
                    velocity[lo:lo + nrows, :] = vchunk
                    row += nrows
            print("  shard %d -> rows %d..%d" % (rank, bounds[rank] * npoints,
                                                 bounds[rank + 1] * npoints), flush=True)
    if not args.keep_shards:
        for name in os.listdir(shard_dir):
            os.remove(os.path.join(shard_dir, name))
        os.rmdir(shard_dir)
    print("assembly done in %.1fs" % (time.time() - t0), flush=True)

    with h5py.File(out, "r") as f:
        g = f["VTKHDF"]
        print("result: %s (%.2f GB)" % (out, os.path.getsize(out) / 1e9))
        print("  Points %s %s / Connectivity %s %s / Offsets %s / Types %s"
              % (g["Points"].shape, g["Points"].dtype, g["Connectivity"].shape,
                 g["Connectivity"].dtype, g["Offsets"].shape, g["Types"].dtype))
        print("  pressure %s %s / velocity %s %s / steps=%d"
              % (g["PointData/pressure"].shape, g["PointData/pressure"].dtype,
                 g["PointData/velocity"].shape, g["PointData/velocity"].dtype,
                 len(g["Steps/Values"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
