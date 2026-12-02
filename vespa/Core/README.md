# Shared VTK utilities (no CGAL)

`vtkVESPACore` sits next to `Algorithm/` (CGAL helpers). Non-CGAL filters that need remesh-style attribute mapping `DEPENDS vtkVESPACore` and call `vtkVESPAAttributeTransfer::Interpolate` / `Copy` — they do not inherit `vtkCGALPolyDataAlgorithm`.

## Batch nearest-cell queries

Cell attribute mapping keeps the nearest-input-cell rule. `vtkVESPAClosestCellQuery.h`
is a private adapter based on VTK 9.5.2's static cell locator grid and distance
arithmetic. It builds a compact read-only bin index once and gives each worker
reusable weights, a heap and a queued-bin bitset. Only touched bitset words are
cleared between queries, avoiding an allocation and full-grid clear per output
cell. The stock locator remains available for equal-distance candidates and
unsupported large indices, retaining its tie-breaking behavior. The additional
index trades some memory for fewer allocations and repeated memory writes.
Point probing and cell-array copying use the existing implementation.

Exact source-cell ID and copied-attribute regressions, including equal distances,
duplicated/degenerate cells, and Sequential/TBB execution, can be built with:

```text
cmake -S vespa/Core/Testing/AttributeTransfer -B build/attribute-transfer-tests -DVTK_DIR=<VTK config directory> -DTBB_DIR=<TBB config directory>
cmake --build build/attribute-transfer-tests --config Release
ctest --test-dir build/attribute-transfer-tests -C Release --output-on-failure
```

`TestClosestCellQuery <input.vtp> <remeshed-output.vtp> <report.json>` compares
**every** output-cell source ID against the stock locator on the same geometry.
An optional fourth argument limits the query count for sampling. Alternatively,
`--endpoint-wall` reconstructs the exact profile's transfer source: negative cell
EndpointIndex, AllScalars OFF, largest region ON, clean without point merging.
Use matching VTK runtime DLLs. `scripts/profile_shyx_remesh.py --output <new-file.vtp>` saves a
snapshot after timing the Apply, so this validation does not inflate Apply time.

## Shared diagnostic file logging

`vespaLog.h` provides `vespa::Log`, `LogRun`, and `LogScope`. The implementation is
compiled once in `vtkVESPACore`, with no Qt or CGAL dependency. Remesh, VMTK Opening
Centerlines (Voronoi), Clebsch, and Dye Transport use it. SnappyHexMesh keeps its
existing case log.

### Configuration

File logging is **on by default for every channel**, including CGAL progress
heartbeats. An unset `VESPA_LOG_ENABLED` is equivalent to `1`; no environment
variables are needed. Optional overrides before starting ParaView/pvserver/pvpython:

```powershell
$env:VESPA_LOG_ENABLED = '0' # optional: disable every channel
$env:VESPA_LOG_DIR = 'D:\VESPA-logs' # optional root directory
```

The default root is `%LOCALAPPDATA%\VESPA\logs` on Windows. On Linux/macOS it is
`$XDG_STATE_HOME/VESPA/logs`, or `~/.local/state/VESPA/logs`. If those environment
variables are unavailable, it falls back to the system temporary directory's
`VESPA/logs`. All files are local to the process executing the algorithm.

The first logger use establishes a process-session name from UTC time (including
milliseconds) and PID. Each enabled channel lazily opens one file:

```text
<root>/<UTC-time>_<PID>/
  remesh.log
  centerlines.log
  clebsch.log
  dye.log
```

There are at most four files per session; unused channels do not create empty
files. Repeated calculations append to the same file with distinct `run` IDs.
Disabled logging creates neither files nor directories. Files are not automatically
deleted or rotated.

`VESPA_LOG_ENABLED=1` enables every channel; `0` disables all of them, including
legacy Remesh logging. Other values are treated as disabled. A C++ caller can use
`Log::Configure({true, root})`; explicit C++ options override the environment.
An empty `LogOptions::Directory` selects the platform default. `ResetConfiguration()`
closes the streams and returns to environment configuration. Configuration and
writing are synchronized; configure at a calculation boundary for complete runs.
Environment configuration is read on use; callers must not mutate the process
environment concurrently with computation.

The old `VESPA_REMESH_TIMING` switch is no longer needed because all channels are
enabled by default. For compatibility, the `VESPA_REMESH_TIMING_LOG` full-file override is
honored only when both the new global switch and nonempty `VESPA_LOG_DIR` are
absent. Otherwise all channels use the shared session layout. The old automatic
temporary-file location and Remesh phase stderr mirror have been retired.
Normal VTK warnings/errors and centerline Output Messages remain independent of
the file switch.

### Records and API

Files contain UTF-8 single-line text records. Each physical line has UTC time,
level, PID, thread ID, run ID and escaped context. Timing uses `steady_clock` and
milliseconds regardless of the machine's locale:

```text
2026-11-19T08:12:34.567Z INFO pid=12345 tid=8 run=12 context="Extra_1/inlet_A" stage="Fast Marching" duration_ms=152.340 message=""
```

Messages containing line breaks become multiple independently prefixed records.
Quoted fields escape quotes, backslashes, tabs and line breaks. A mutex protects
each write and files flush after every call. Write failures produce one VTK warning
per channel/path until configuration or path changes; observers are notified after
releasing the lock. Failed logging never throws into an algorithm.

```cpp
#include "vespaLog.h"

vespa::LogRun run(vespa::LogChannel::Clebsch, "Clebsch Map");
run.Write("matrix ready");
{
  vespa::LogScope scope(run, "solve");
  // Solve the system.
}
// run records begin, total milliseconds and end (or end (exception)).
```

`LogRun` is noncopyable. Share a reference or `shared_ptr` with parallel workers
and keep it alive until they finish. `Write(message, context, level)` and
`Timing(stage, milliseconds, context)` are safe for concurrent workers; supply an
explicit context such as `Extra_1/inlet_A`. `Log::FilePath(channel)` resolves the
path without creating files. `Log::Enabled(channel)` checks a channel, while
`Log::Enabled()` checks the Centerlines channel (enabled by default).

`LogContext` binds a run to the current thread for lower-level helpers, restoring
any previous binding on scope exit (including exceptions). Workers need their own
binding if they add helper timings. Attribute transfer uses the Remesh binding to
report probing, cell preparation, locator construction, allocation, SMP lookup,
serial copying and workspace cleanup under the caller's run. Child timings are
included in the parent duration and must not be added to it.

Remesh's existing `RemeshPhaseTimer` is a thin adapter: outer and nested phases
share a thread-local run, while background previews have independent runs and
explicit preview names. Clebsch uses a run local to `RequestData`; no file is
truncated. VMTK shares one run across tree and Extra tasks.

### Validation

Standalone tests (CMake 3.22+, C++17, VTK CommonCore; pass dependency locations
such as `TBB_DIR` for the installed VTK when required):

```text
cmake -S vespa/Core/Testing -B build/unified-log-tests -DVTK_DIR=<VTK config directory>
cmake --build build/unified-log-tests --config Release
ctest --test-dir build/unified-log-tests -C Release --output-on-failure
```

They exercise defaults, switches, all three files, Unicode paths, append/flush,
record format, concurrent writes, legacy precedence, reentrant failure observers,
exception preservation, Remesh nested/preview contexts, and the VMTK log adapter.

For a built plugin, `Testing/test_plugin_logs.py` runs real Remesh, Clebsch and
Voronoi calculations, including parallel Extra tasks. Run it in fresh `pvpython`
processes with `--plugin <DLL> --root <fresh-directory> --enabled 1` and separately
with `--enabled 0`. It checks exactly three files in one session, common record
format, shared Extra run IDs, repeated-run append and global-disable precedence.
The disabled run must leave the specified root absent.
