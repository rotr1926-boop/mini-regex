#!/usr/bin/env python3
"""Measure Python's backtracking re engine on the classic (a+)+$ blow-up.

Prints wall-clock timings for small N where Python's re still completes.
Compare with `build/bench patho`, which runs mini-regex on much larger N.
"""
import argparse
import re
import time


def best_time(pattern, text, repeats):
    best = float("inf")
    for _ in range(repeats):
        t0 = time.perf_counter()
        m = re.search(pattern, text)
        dt = time.perf_counter() - t0
        if m is not None:
            raise AssertionError("pattern unexpectedly matched")
        if dt < best:
            best = dt
    return best


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--max-n", type=int, default=24)
    args = ap.parse_args()

    pattern = rb"(a+)+$"
    sizes = [n for n in (8, 10, 12, 14, 16, 18, 20, 22, 24) if n <= args.max_n]
    print('Python re: pattern "(a+)+$" on "a"*N + "!" (expected: no match)')
    print("%6s %14s %14s" % ("N", "best_ms", "ratio_vs_prev"))
    prev = None
    for n in sizes:
        repeats = 3 if n <= 18 else 1
        dt = best_time(pattern, b"a" * n + b"!", repeats)
        ratio = "" if prev is None else "%.2fx" % (dt / prev)
        print("%6d %14.3f %14s" % (n, dt * 1000.0, ratio))
        prev = dt
    print("(timings vary with machine load; growth is exponential in N)",
          flush=True)

    # The classic fixed-size bomb from Russ Cox's "Regular Expression
    # Matching: the Online Approach": Python re needs seconds here.
    bomb = rb"(a?){25}a{25}"
    text = b"a" * 25
    t0 = time.perf_counter()
    m = re.match(bomb, text)
    dt = time.perf_counter() - t0
    if m is None or m.span() != (0, 25):
        raise AssertionError("fixed bomb did not match")
    print('Python re: pattern "(a?){25}a{25}" on "a"*25 -> %.3f s (one run)'
          % dt, flush=True)


if __name__ == "__main__":
    main()
