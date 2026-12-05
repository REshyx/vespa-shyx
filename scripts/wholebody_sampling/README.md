# Whole-body flow field sampling (misc scripts, not built into the plugin)

Samples the 480-step `wholebody-6cycle.vtkhdf` field onto the coarse
`wholebody4resample_1.vtu` grid, replacing ParaView's
`ResampleWithDataset` + `SaveData` pipeline, which re-writes the full mesh at
every time step (332 MB/step, ~160 GB for 480 steps).

Here the source geometry is static, so the geometric work is done **once**:

```
build_map.py  (pvpython)   destination point -> source tetrahedron + weights
sample.py     (python)     read one step, blend, write .vtu
sample_all.py (python)     all steps, 8 processes -> one compact .vtkhdf
```

Per step the sampling itself costs ~0.4 s (read 165 MB at ~2.4 GB/s + blend),
against ~5 s/step for the ParaView pipeline.

## Usage

```powershell
# one-time, ~32 s: 1.39 M points -> containing tetrahedron + barycentric weights
& "C:\Program Files\ParaView 6.0.1\bin\pvpython.exe" scripts\wholebody_sampling\build_map.py

# sample a time step (0-based index into the 480 values)
python scripts\wholebody_sampling\sample.py --step 0
python scripts\wholebody_sampling\sample.py --steps 0,120,240 --outdir D:\work\out

# all 480 steps, 8 processes, one compact .vtkhdf (~10.8 GB)
python scripts\wholebody_sampling\sample_all.py --procs 8
```

`--source`, `--dest`, `--map`, `--out` override the defaults. The map and the
default output directory live in `%TEMP%\wholebody_sampling`.

## Full time series (`sample_all.py`)

Workers take contiguous ranges of time steps, read those rows straight out of
the source HDF5 and write raw float32 shards; the parent then streams the
shards into the final file in step order and deletes them.  Everything is
32-bit and the geometry is written once:

| dataset | shape | dtype |
|---|---|---|
| `VTKHDF/Points` | (1391862, 3) | float32 |
| `VTKHDF/Connectivity` | (24676392,) | int32 |
| `VTKHDF/Offsets` | (6169099,) | int32 |
| `VTKHDF/Types` | (6169098,) | uint8 |
| `VTKHDF/PointData/pressure` | (480 × 1391862, 1) | float32 |
| `VTKHDF/PointData/velocity` | (480 × 1391862, 3) | float32 |
| `VTKHDF/Steps/Values` | (480,) | float64 |

`Steps/PointOffsets`, `CellOffsets`, `ConnectivityIdOffsets` and `PartOffsets`
are all zero (static geometry); `Steps/PointDataOffsets/{pressure,velocity}`
carry `0, M, 2M, ...`.  That is the same layout as the source file, so
ParaView opens it as a 480-step time series.

Measured on the 24-core / 64 GB machine: **74 s wall** (58 s sampling with 8
processes, 15 s assembly), **10.84 GB**.  ParaView's own
`ResampleWithDataset` + `SaveData` produces ~160 GB for the same result.

## What the output contains

| array | type | meaning |
|---|---|---|
| `pressure` | float32 | sampled pressure |
| `velocity` | float32×3 | sampled velocity |
| `vtkValidPointMask` | uint8 | all 1: every point gets a value (Tolerance=0 + snap, as in the `.pvsm`) |
| `SampleStatus` | uint8 | 0 = point inside a source cell, 1 = outside, extrapolated from the nearest cell |
| `SnapDistance` | float32 | how far outside the source domain an extrapolated point was |

## Current status (step 0, t = 0.01)

* 1,391,862 points / 6,169,098 tetrahedra, 0 non-finite values.
* 93.04 % of points sit inside a source tetrahedron; they agree with
  ParaView's own `ResampleWithDataset` to 3e-3 (pressure) and 1e-3 (velocity) peak.
* 6.96 % (96,879 points) lie just outside the source domain - the coarse grid
  surface does not exactly coincide with the fine one (median 3.1e-4, max
  2.0e-2, i.e. below one cell). They are extrapolated from the nearest cell,
  matching what `SnapToCellWithClosestPoint` does; ParaView's own values for
  these points differ by 0.31 (pressure, mean) / 0.023 (velocity, mean) and, at
  a handful of wall points, by much more because its extrapolation is
  unbounded.
* 8,451 points have `|U| == 0` exactly (ParaView: 8,460); these are no-slip
  wall points, not artefacts.

## Not implemented yet

* Optional compression: the datasets are uncompressed on purpose, so writing is
  pure I/O. `velocity` compresses well if the 10.8 GB ever matters.
* The extrapolated (status 1) points are not marked in the compact file - only
  `pressure` / `velocity` are written, as requested.  Run `sample.py --step N`
  if the per-point `SampleStatus` / `SnapDistance` arrays are needed.
