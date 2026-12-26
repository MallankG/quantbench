#!/usr/bin/env python3
"""The same day in general-purpose compressors, for bench_tickdb.sh.

Two comparisons:
- the raw ITCH file as gzip (level 6) and zstd (levels 1 and 3) store it. The
  raw file has every message, but no quotes and no trades table.
- one stock's events as plain int64 columns, 65,536 rows at a time, in zstd.
  That is our layout with zstd in the place of our own codecs. The plain file
  is written by bench_tickdb.
"""
import json
import pathlib
import struct
import sys
import time
import zlib

import zstandard

PIECE = 1 << 24
BLOCK_ROWS, COLUMNS = 65536, 10


def gzip_size(path):
    c, size = zlib.compressobj(6, zlib.DEFLATED, 31), 0
    with open(path, "rb") as f:
        while data := f.read(PIECE):
            size += len(c.compress(data))
    return size + len(c.flush())


def zstd_size(path, level):
    """Size, and seconds to unpack it (one thread)."""
    c, parts = zstandard.ZstdCompressor(level=level).compressobj(), []
    with open(path, "rb") as f:
        while data := f.read(PIECE):
            parts.append(c.compress(data))
    parts.append(c.flush())
    packed = b"".join(parts)
    start = time.perf_counter()
    d = zstandard.ZstdDecompressor().decompressobj()
    for i in range(0, len(packed), PIECE):
        d.decompress(packed[i:i + PIECE])
    return len(packed), time.perf_counter() - start


def plain_blocks(path):
    """Every full block of a .qbt file without compression, as bytes of int64."""
    data = pathlib.Path(path).read_bytes()
    footer, _, _, _ = struct.unpack("<QIIQ", data[-24:])
    rows, columns, _ = struct.unpack_from("<QII", data, footer)
    assert columns == COLUMNS
    cell = 1 + BLOCK_ROWS * 8  # one byte says how the block is stored
    full = rows // BLOCK_ROWS * COLUMNS
    return [data[8 + i * cell + 1:8 + (i + 1) * cell] for i in range(full)]


def main(itch, day_folder, plain, template_file, out):
    run = json.loads(pathlib.Path(template_file).read_text())[0]["run"]
    raw = pathlib.Path(itch).stat().st_size
    ours = sum(f.stat().st_size for f in pathlib.Path(day_folder).rglob("*.qbt"))
    settings = f"zstandard {zstandard.__version__} for Python, one thread"
    rows = []

    def add(id, name, value, unit, better, metric="size", note=None):
        own = {"value": value, "error": None}
        if note:
            own["note"] = note
        rows.append({"id": id, "suite": "compression", "name": name, "metric": metric, "unit": unit,
                     "better": better, "published": None, "reproduced": None, "own": own, "status": "done",
                     "why": "", "run": run | {"settings": settings}})
        print(f"{id:34} {value:12.3f} {unit}", flush=True)

    add("file-raw", "Raw ITCH file, 20 stocks", raw / 1e6, "MB", "lower")
    add("file-ours", "The day in our database", ours / 1e6, "MB", "lower",
        note="events, quotes and trades")
    add("file-gzip", "Raw file, gzip level 6", gzip_size(itch) / 1e6, "MB", "lower")
    for level in (1, 3):
        size, seconds = zstd_size(itch, level)
        add(f"file-zstd-{level}", f"Raw file, zstd level {level}", size / 1e6, "MB", "lower")
        add(f"file-zstd-{level}-unpack", f"Raw file, zstd level {level}", raw / 1e9 / seconds, "GB/s", "higher",
            metric="unpacking speed", note="of raw messages, which still have to be read after that")
    blocks = plain_blocks(plain)
    events = len(blocks) // COLUMNS * BLOCK_ROWS
    for level in (1, 3):
        c, d = zstandard.ZstdCompressor(level=level), zstandard.ZstdDecompressor()
        packed = [c.compress(b) for b in blocks]
        start = time.perf_counter()
        for p in packed:
            d.decompress(p)
        seconds = time.perf_counter() - start
        where = f"The same stock's columns, zstd level {level} for each block"
        add(f"columns-zstd-{level}", where, sum(map(len, packed)) / events, "bytes per event", "lower")
        add(f"columns-zstd-{level}-unpack", where, events / 1e6 / seconds, "million rows/s", "higher",
            metric="decoding speed", note="all ten columns; compare with decode-all")
    pathlib.Path(out).write_text(json.dumps(rows, indent=1))


main(*sys.argv[1:])
