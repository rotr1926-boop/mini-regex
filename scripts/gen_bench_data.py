#!/usr/bin/env python3
"""Generate the deterministic synthetic log corpus used by benchmarks.

Usage: python3 scripts/gen_bench_data.py [OUTPUT] [--bytes N]

The corpus is a byte-for-byte deterministic function of the seed and target
size; no timestamps or host details leak into the data. Output defaults to
build/bench.log with a target size of 8 MiB.
"""
import argparse
import hashlib
import os
import random

SEED = 20261225
DEFAULT_BYTES = 8 * 1024 * 1024

LEVELS = [b"INFO"] * 60 + [b"WARN"] * 14 + [b"ERROR"] * 12 + [b"DEBUG"] * 6 + [b"FATAL"] * 2
METHODS = [b"GET"] * 55 + [b"POST"] * 20 + [b"PUT"] * 10 + [b"DELETE"] * 8 + [b"PATCH"] * 7
PATHS = [
    b"/api/v1/items/%d", b"/api/v1/users/%d", b"/api/v2/orders/%d",
    b"/api/v2/orders/%d/refund", b"/health", b"/static/app.js",
    b"/static/app.css", b"/api/v1/search?q=%d", b"/api/v1/sessions/%d",
]
STATUSES = (
    [200] * 40 + [201] * 10 + [204] * 6 + [301] * 4 + [302] * 2 +
    [400] * 5 + [401] * 3 + [403] * 4 + [404] * 9 + [409] * 2 +
    [500] * 6 + [502] * 3 + [503] * 4 + [504] * 2
)
USERS = [b"alice", b"bob", b"carol", b"dave", b"erin", b"frank", b"grace", b"heidi"]
MESSAGES = [
    b"request completed", b"cache miss", b"db query slow", b"retrying upstream",
    b"user login ok", b"session expired", b"connection reset", b"error budget exceeded",
    b"payload validated", b"rate limit near", b"queue drained", b"token refreshed",
]
DB_MSGS = [b"db query slow", b"cache miss", b"retrying upstream", b"connection reset"]


def generate(target_bytes, out_path):
    rng = random.Random(SEED)
    chunks = []
    total = 0
    line_no = 0
    while total < target_bytes:
        sec = line_no % 86400
        hh, rem = divmod(sec, 3600)
        mm, ss = divmod(rem, 60)
        ms = rng.randrange(1000)
        ts = b"2026-12-25T%02d:%02d:%02d.%03dZ" % (hh, mm, ss, ms)
        level = rng.choice(LEVELS)
        method = rng.choice(METHODS)
        path = rng.choice(PATHS)
        if b"%" in path:
            path = path % rng.randrange(1, 100000)
        # Bias status codes upward for 5xx on ERROR/DEBUG-ish lines occasionally.
        status = rng.choice(STATUSES)
        if level in (b"ERROR", b"FATAL") and rng.random() < 0.5:
            status = rng.choice([500, 502, 503, 504, 503])
        latency = rng.randrange(1, 400)
        if rng.random() < 0.12:
            latency = rng.randrange(400, 2500)
        user = rng.choice(USERS)
        msg = rng.choice(MESSAGES)
        if level in (b"ERROR", b"WARN") and rng.random() < 0.6:
            msg = rng.choice(DB_MSGS)
        line = (ts + b" " + level + b" " + method + b" " + path +
                b" status=%d latency=%dms user=%s@example.com msg=%s\n" %
                (status, latency, user, msg))
        chunks.append(line)
        total += len(line)
        line_no += 1
    data = b"".join(chunks)
    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    with open(out_path, "wb") as fh:
        fh.write(data)
    return data, line_no


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("output", nargs="?", default=os.path.join("build", "bench.log"))
    ap.add_argument("--bytes", type=int, default=DEFAULT_BYTES)
    args = ap.parse_args()
    data, lines = generate(args.bytes, args.output)
    digest = hashlib.sha256(data).hexdigest()
    print("generated %s: %d bytes, %d lines, sha256 %s"
          % (args.output, len(data), lines, digest), flush=True)


if __name__ == "__main__":
    main()
