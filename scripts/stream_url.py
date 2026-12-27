#!/usr/bin/env python3
"""Download one big file and write it to stdout, in order, using several
connections at once. Nothing but a few pieces is ever held in memory, so a
12 GB day never touches the disk.

    stream_url.py URL [--sha-out FILE] | gunzip -c | le_itch_cut ...

The SHA-256 of the compressed file goes to --sha-out: it is the "data version"
that the benchmark results refer to.
"""
import argparse
import hashlib
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

PIECE = 32 * 1024 * 1024


def size_of(url: str) -> int:
    # One byte is enough to learn the size, and works where HEAD hangs.
    for attempt in range(8):
        out = subprocess.run(["curl", "-sf", "-m", "60", "-r", "0-0", "-D", "-", "-o", "/dev/null", url],
                             capture_output=True, text=True).stdout
        for line in out.splitlines():
            if line.lower().startswith("content-range"):
                return int(line.rsplit("/", 1)[1])
        time.sleep(2 * (attempt + 1))
    raise SystemExit(f"cannot learn the size of {url}")


def piece(url: str, start: int, end: int) -> bytes:
    for attempt in range(8):
        r = subprocess.run(
            ["curl", "-sf", "--speed-limit", "100000", "--speed-time", "20", "-m", "600",
             "-r", f"{start}-{end}", url], capture_output=True)
        if r.returncode == 0 and len(r.stdout) == end - start + 1:
            return r.stdout
        time.sleep(2 * (attempt + 1))
    raise SystemExit(f"gave up on bytes {start}-{end}")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("url")
    ap.add_argument("--sha-out")
    ap.add_argument("--connections", type=int, default=10)
    a = ap.parse_args()
    total, digest, t0, done = size_of(a.url), hashlib.sha256(), time.time(), 0
    starts = iter(range(0, total, PIECE))
    with ThreadPoolExecutor(a.connections) as pool:
        pending = []
        while True:
            while len(pending) < a.connections + 2:  # never far ahead of the reader
                s = next(starts, None)
                if s is None:
                    break
                pending.append(pool.submit(piece, a.url, s, min(s + PIECE, total) - 1))
            if not pending:
                break
            data = pending.pop(0).result()
            digest.update(data)
            sys.stdout.buffer.write(data)
            done += len(data)
            mb = done / 1e6
            print(f"\r{mb:.0f} of {total / 1e6:.0f} MB, {mb / (time.time() - t0):.1f} MB/s",
                  end="", file=sys.stderr, flush=True)
    sys.stdout.buffer.flush()
    if a.sha_out:
        with open(a.sha_out, "w") as f:
            f.write(f"{digest.hexdigest()}  {a.url.rsplit('/', 1)[1]}\n")


if __name__ == "__main__":
    main()
