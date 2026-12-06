#!/usr/bin/env python3
"""Benchmark GPU texture reuse between chained placebo filters.

Runs two modes:
  CHAINED:     N consecutive placebo.shader filters (texture stays on GPU)
  INTERLEAVED: placebo.shader + brightness noop between each (forces RAM roundtrip)

The difference between the two shows the actual savings from texture reuse.

Usage:
    python benchmark_placebo.py [--melt PATH] [--frames 50] [--runs 3]
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
from statistics import median

PASSTHROUGH_HOOK = """\
//!HOOK MAIN
//!BIND HOOKED
vec4 hook() {
    return HOOKED_texOff(0);
}
"""

FILTER_COUNTS = [1, 5, 10, 15, 20, 30]
DEFAULT_FRAMES = 50
DEFAULT_RUNS = 3


def find_melt():
    """Try to locate melt executable."""
    candidates = [
        os.path.join(os.path.dirname(__file__), "build", "out", "melt.exe"),
        os.path.join(os.path.dirname(__file__), "build", "out", "melt"),
        r"C:\CraftRoot\bin\melt.exe",
        shutil.which("melt"),
    ]
    for c in candidates:
        if c and os.path.isfile(c):
            return c
    return None


def run_benchmark(melt_path, hook_path, num_filters, num_frames, interleave, size):
    """Run melt with N placebo.shader filters and return elapsed seconds.

    If interleave=True, insert a brightness (noop, level=100) filter between
    each placebo.shader to break the GPU texture chain and force RAM offload.
    """
    cmd = [melt_path, f"color:red", f"out={num_frames}", f"s={size}"]
    for i in range(num_filters):
        cmd.extend(["-filter", "placebo.shader", f"shader_path={hook_path}"])
        if interleave and i < num_filters - 1:
            # greyscale is a CPU filter that requests writable frame data,
            # forcing MLT to copy the buffer (new pointer). This invalidates
            # the cached GPU texture and forces a full RAM->GPU re-upload.
            # We undo the greyscale with a second one (double grey = still grey,
            # but the point is the buffer reallocation, not the pixel values).
            cmd.extend(["-filter", "greyscale"])
    cmd.extend(["-consumer", "null"])

    start = time.perf_counter()
    result = subprocess.run(cmd, capture_output=True, timeout=600)
    elapsed = time.perf_counter() - start

    if result.returncode != 0:
        stderr = result.stderr.decode(errors="replace")
        print(f"  WARNING: melt exited with code {result.returncode}", file=sys.stderr)
        if stderr.strip():
            print(f"  stderr: {stderr[:500]}", file=sys.stderr)

    return elapsed


def run_suite(melt_path, hook_path, num_frames, num_runs, interleave, label, size):
    """Run benchmark suite and return {N: median_time} dict."""
    print(f"\n{'=' * 60}")
    print(f"  {label}")
    print(f"{'=' * 60}")
    print(f"{'Filters':>8} | {'Median (s)':>10} | {'All runs (s)'}")
    print("-" * 55)

    results = {}
    for n in FILTER_COUNTS:
        times = []
        for r in range(num_runs):
            t = run_benchmark(melt_path, hook_path, n, num_frames, interleave, size)
            times.append(t)
            print(f"  N={n:>2} run {r+1}: {t:.3f}s")
        med = median(times)
        times_str = ", ".join(f"{t:.3f}" for t in times)
        print(f"{n:>8} | {med:>10.3f} | {times_str}")
        results[n] = med

    return results


def main():
    parser = argparse.ArgumentParser(description="Benchmark placebo filter chaining")
    parser.add_argument("--melt", help="Path to melt executable")
    parser.add_argument("--frames", type=int, default=DEFAULT_FRAMES, help="Number of frames")
    parser.add_argument("--runs", type=int, default=DEFAULT_RUNS, help="Runs per config (median)")
    parser.add_argument("--size", default="720x576", help="Frame size WxH (default 720x576)")
    args = parser.parse_args()

    melt_path = args.melt or find_melt()
    if not melt_path:
        print("ERROR: melt not found. Pass --melt PATH.", file=sys.stderr)
        sys.exit(1)
    print(f"Using melt: {melt_path}")
    print(f"Frames: {args.frames}, Size: {args.size}, Runs per config: {args.runs}")

    # Write passthrough hook to temp file
    tmpdir = tempfile.mkdtemp(prefix="placebo_bench_")
    hook_path = os.path.join(tmpdir, "passthrough.hook")
    with open(hook_path, "w") as f:
        f.write(PASSTHROUGH_HOOK)

    try:
        chained = run_suite(
            melt_path, hook_path, args.frames, args.runs,
            interleave=False, label="CHAINED (texture reuse active)",
            size=args.size)

        interleaved = run_suite(
            melt_path, hook_path, args.frames, args.runs,
            interleave=True, label="INTERLEAVED (RAM roundtrip between each)",
            size=args.size)

        # Summary table
        print(f"\n{'=' * 60}")
        print(f"  COMPARISON (median seconds, {args.frames} frames, {args.size})")
        print(f"{'=' * 60}")
        print(f"{'N':>4} | {'Chained':>9} | {'Interleaved':>12} | {'Speedup':>8}")
        print("-" * 45)
        for n in FILTER_COUNTS:
            c = chained[n]
            i = interleaved[n]
            speedup = i / c if c > 0 else 0
            print(f"{n:>4} | {c:>9.3f} | {i:>12.3f} | {speedup:>7.2f}x")

    finally:
        os.unlink(hook_path)
        os.rmdir(tmpdir)


if __name__ == "__main__":
    main()
