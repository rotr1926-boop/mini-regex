#!/usr/bin/env python3
"""Run all mini-regex benchmarks: library throughput, pathological scaling,
CLI end-to-end throughput and the Python backtracking comparison.

Usage: python3 scripts/bench.py [--bench PATH] [--rx-bin PATH] [--data PATH]
"""
import argparse
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run(cmd):
    subprocess.run(cmd, check=True)


def main():
    sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bench", default="build/bench")
    ap.add_argument("--rx-bin", default="./mini-regex")
    ap.add_argument("--data", default="build/bench.log")
    ap.add_argument("--skip-python", action="store_true")
    args = ap.parse_args()

    os.chdir(ROOT)
    run([sys.executable, "scripts/gen_bench_data.py", args.data])

    print("\n== library throughput (line scan via public API) ==")
    # Header is printed by the benchmark binary itself.
    run([args.bench, "throughput", args.data])

    print("== end-to-end CLI throughput (best of 3) ==")
    data_bytes = os.path.getsize(args.data)
    for pattern in ("status=503", "WARN|ERROR|FATAL"):
        best = None
        count = 0
        for _ in range(3):
            t0 = time.perf_counter()
            proc = subprocess.run([args.rx_bin, "-c", pattern, args.data],
                                  stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, check=True)
            dt = time.perf_counter() - t0
            count = int(proc.stdout.strip())
            if best is None or dt < best:
                best = dt
        mbps = (data_bytes / (1024.0 * 1024.0)) / best
        print("mini-regex -c %-22r matches=%d  best=%.3f ms  %.1f MB/s"
              % (pattern, count, best * 1000.0, mbps))

    print("\n== pathological patterns in mini-regex (linear time) ==")
    run([args.bench, "patho"])

    if not args.skip_python:
        print("== Python re on the same exponential family (small N) ==")
        run([sys.executable, "scripts/bench_vs_python.py"])


if __name__ == "__main__":
    main()
