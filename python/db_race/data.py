"""Hands our rows to the other engines: one Parquet file per table, sorted the
same way as our own files (by stock, then by place in the day)."""
from __future__ import annotations

import pathlib
import subprocess
import tempfile

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq

# Compact types, as a careful user would choose them. Prices stay whole numbers.
TYPES = {"seq": "i8", "ts": "i8", "order_id": "i8", "aux": "i8", "qty": "i8", "bid_qty": "i8", "ask_qty": "i8",
         "price": "i4", "bid": "i4", "ask": "i4", "type": "i1", "side": "i1", "flag": "i1", "code": "i1",
         "aggressor": "i1", "kind": "i1", "cross": "i1"}
PRICES = {"price", "bid", "ask"}
TABLES = {"events": ["seq", "ts", "order_id", "aux", "qty", "price", "type", "side", "flag", "code"],
          "quotes": ["seq", "ts", "bid", "ask", "bid_qty", "ask_qty"],
          "trades": ["seq", "ts", "qty", "price", "aggressor", "kind", "cross"]}
ROW_GROUP = 122_880  # what DuckDB writes itself and works best with


def export(program: str, db: str, day: str, symbols: list[str], out: pathlib.Path) -> dict[str, int]:
    """Writes <out>/<table>.parquet for each table. Returns the number of rows."""
    out.mkdir(parents=True, exist_ok=True)
    counts = {}
    for table, names in TABLES.items():
        target, part = out / f"{table}.parquet", out / f"{table}.part"
        if target.exists():
            counts[table] = pq.ParquetFile(target).metadata.num_rows
            continue
        writer, counts[table] = None, 0
        for symbol in symbols:
            with tempfile.TemporaryDirectory(dir=out) as raw:
                rows = int(subprocess.run([program, "--db", db, "--day", day, "--symbol", symbol, "--table", table, "--out", raw],
                                          check=True, capture_output=True, text=True).stdout)
                columns = {"symbol": pa.DictionaryArray.from_arrays(pa.array(np.full(rows, symbols.index(symbol), "i1")), symbols)}
                for name in names:
                    values = np.fromfile(f"{raw}/{name}.i64", dtype="<i8")
                    # 0 means "no price" in our files; the others get their own word for it.
                    columns[name] = pa.array(values.astype(TYPES[name]), mask=values <= 0 if name in PRICES else None)
                    if (columns[name].to_numpy(zero_copy_only=False)[values > 0] != values[values > 0]).any():
                        raise ValueError(f"{name} of {symbol} does not fit in {TYPES[name]}")
                block = pa.table(columns)
            writer = writer or pq.ParquetWriter(part, block.schema, compression="zstd", write_statistics=True)
            writer.write_table(block, row_group_size=ROW_GROUP)
            counts[table] += rows
        writer.close()
        part.rename(target)
    return counts
