#!/usr/bin/env python3
"""Render the time series of a ParaView state file (.pvsm) to PNG images.

The state file is the recipe: readers, filters, camera, transfer functions and
the representation settings all come from it, so every frame matches what you
see in the GUI.  Frames are independent, so several workers can run at the same
time - IndeX style volume rendering is single threaded per frame and leaves a
lot of CPU cores idle.

Single worker (all frames):

  pvpython index_render_steps.py --state scene.pvsm --outdir frames

Parallel (6 workers, each takes every 6th time step):

  pvpython index_render_steps.py --state scene.pvsm --outdir frames --workers 6

Restrict the range and/or resolution:

  ... --first 0 --last 239 --width 1920 --height 1080

Plugins used by the state (e.g. pvNVIDIAIndeX) must be loaded before the state
is restored; pass them with --plugin (repeatable), or put them in
PV_PLUGIN_PATH and pass --load-default-plugins.

Re-running is cheap: --skip-existing leaves already written frames alone.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import time


def _pv():
    from paraview import simple

    return simple


def _load_plugins(paths):
    s = _pv()
    for path in paths:
        print("loading plugin: %s" % path, flush=True)
        s.LoadPlugin(path, ns=globals())


def _time_values():
    s = _pv()
    try:
        return list(s.GetTimeKeeper().TimestepValues)
    except Exception:
        return []


def render_worker(args):
    s = _pv()
    _load_plugins(args.plugin)

    print("loading state: %s" % args.state, flush=True)
    s.LoadState(args.state)

    views = list(s.GetRenderViews())
    if not views:
        print("no render view in the state", file=sys.stderr)
        return 1
    view = views[min(args.view, len(views) - 1)]

    if args.width and args.height:
        view.ViewSize = [args.width, args.height]
    size = list(view.ViewSize)
    shot_kwargs = {"ImageResolution": size} if size and size[0] > 0 and size[1] > 0 else {}

    # A headless session resets the camera on the very first render of a freshly
    # loaded state. Keep the camera the state restored, consume that one reset,
    # then put it back so every written frame matches the view.
    camera = {
        "CameraPosition": list(view.CameraPosition),
        "CameraFocalPoint": list(view.CameraFocalPoint),
        "CameraViewUp": list(view.CameraViewUp),
        "CameraViewAngle": view.CameraViewAngle,
        "CameraParallelScale": view.CameraParallelScale,
        "CameraParallelProjection": view.CameraParallelProjection,
    }
    s.Render(view)
    for key, value in camera.items():
        setattr(view, key, value)

    os.makedirs(args.outdir, exist_ok=True)

    times = _time_values()
    if not times:
        # Static scene: one frame, index 0.
        if args.parts > 1 and args.part > 0:
            return 0
        path = os.path.join(args.outdir, "%s_%04d.png" % (args.prefix, 0))
        if not (args.skip_existing and os.path.exists(path)):
            s.Render(view)
            s.SaveScreenshot(path, view, **shot_kwargs)
            print("frame 0 (static) -> %s" % path, flush=True)
        return 0

    last = len(times) - 1 if args.last < 0 else min(args.last, len(times) - 1)
    mine = [i for i in range(max(0, args.first), last + 1) if i % args.parts == args.part]
    print(
        "worker %d/%d: %d of %d time steps, image %dx%d"
        % (args.part, args.parts, len(mine), len(times), size[0], size[1]),
        flush=True,
    )

    failures = 0
    for i in mine:
        path = os.path.join(args.outdir, "%s_%04d.png" % (args.prefix, i))
        if args.skip_existing and os.path.exists(path):
            continue
        t0 = time.perf_counter()
        try:
            s.GetTimeKeeper().Time = times[i]
            s.Render(view)
            s.SaveScreenshot(path, view, **shot_kwargs)
        except Exception as exc:  # keep going, report at the end
            failures += 1
            print("frame %d failed: %s" % (i, exc), file=sys.stderr, flush=True)
            continue
        print(
            "frame %4d  t=%.4f  %.2f s  -> %s"
            % (i, times[i], time.perf_counter() - t0, os.path.basename(path)),
            flush=True,
        )

    if failures:
        print("worker %d: %d failures" % (args.part, failures), file=sys.stderr)
        return 1
    print("worker %d done" % args.part, flush=True)
    return 0


def spawn_workers(args):
    """Run one child per part and wait for all of them."""
    children = []
    for part in range(args.workers):
        cmd = [
            sys.executable,
            os.path.abspath(__file__),
            "--state", os.path.abspath(args.state),
            "--outdir", os.path.abspath(args.outdir),
            "--parts", str(args.workers),
            "--part", str(part),
            "--prefix", args.prefix,
            "--first", str(args.first),
            "--last", str(args.last),
            "--view", str(args.view),
        ]
        if args.width and args.height:
            cmd += ["--width", str(args.width), "--height", str(args.height)]
        if args.skip_existing:
            cmd.append("--skip-existing")
        if args.load_default_plugins:
            cmd.append("--load-default-plugins")
        for plugin in args.plugin:
            cmd += ["--plugin", plugin]
        print("start worker %d: %s" % (part, " ".join(cmd[:3]) + " ..."), flush=True)
        children.append(subprocess.Popen(cmd))

    t0 = time.perf_counter()
    codes = [child.wait() for child in children]
    print("all workers finished in %.1f s, exit codes %s" % (time.perf_counter() - t0, codes))
    return 0 if all(c == 0 for c in codes) else 1


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--state", required=True, help=".pvsm state file to replay")
    ap.add_argument("--outdir", required=True, help="directory for the PNG files")
    ap.add_argument("--prefix", default="frame", help="file name prefix")
    ap.add_argument("--first", type=int, default=0, help="first time step index")
    ap.add_argument("--last", type=int, default=-1, help="-1 = last available")
    ap.add_argument("--width", type=int, default=0, help="0 = keep the state's size")
    ap.add_argument("--height", type=int, default=0, help="0 = keep the state's size")
    ap.add_argument("--view", type=int, default=0, help="index of the render view to use")
    ap.add_argument("--plugin", action="append", default=[], help="plugin DLL/SO to load first")
    ap.add_argument("--load-default-plugins", action="store_true")
    ap.add_argument("--skip-existing", action="store_true")
    ap.add_argument("--workers", type=int, default=1,
                    help="number of parallel processes; each renders every Nth frame")
    # internal, used by the spawned children
    ap.add_argument("--parts", type=int, default=1, help=argparse.SUPPRESS)
    ap.add_argument("--part", type=int, default=0, help=argparse.SUPPRESS)
    args = ap.parse_args(argv)

    if args.width and not args.height:
        args.height = int(round(args.width * 9.0 / 16.0))
    if args.height and not args.width:
        args.width = int(round(args.height * 16.0 / 9.0))

    if args.workers > 1:
        return spawn_workers(args)

    args.parts = max(1, args.parts)
    args.part = max(0, args.part)
    if args.load_default_plugins:
        _load_plugins([])
    return render_worker(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))



