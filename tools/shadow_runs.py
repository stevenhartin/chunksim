"""Roll the same seeded batches with the Python and the C++ `runs/` and compare what each wrote.

    python tools/shadow_runs.py [--map fray] [--runs 4] [--rolls 5] [--grind HOURS] [--jobs 1 4 16]

Python runs once, inline; C++ once at each `--jobs`. Every file of every run has
to hold the same data, clocks and ids aside. Exits 1 on any difference.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
import tempfile
import time
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
from typing import Any

from shadow import differences

from chunksim import _engine
from chunksim.runs import grind
from chunksim.runs.batch import run_batch, run_one
from chunksim.store import cache

#: What no two batches share. `chunkOrder` is keyed by the time of each roll.
CLOCKS = {"created_at", "fetched_at", "batch_id"}


def stripped(data: Any) -> Any:
    if isinstance(data, dict):
        kept = {key: stripped(value) for key, value in data.items() if key not in CLOCKS}
        if isinstance(kept.get("chunkOrder"), dict):
            kept["chunkOrder"] = list(kept["chunkOrder"].values())
        return kept
    return [stripped(entry) for entry in data] if isinstance(data, list) else data


def written(home: Path, name: str) -> dict[str, Any]:
    root = home / "cache" / "maps" / "simulated" / name
    return {str(path.relative_to(root)): stripped(json.loads(path.read_text(encoding="utf-8")))
            for path in sorted(root.rglob("*.json"))}


def home_for(source: Path, scratch: Path, label: str) -> Path:
    """A cache of its own that shares the reference data."""
    home = scratch / label
    (home / "cache").mkdir(parents=True)
    (home / "cache" / "reference").symlink_to(source / "cache" / "reference")
    return home


def roll(engine: str, home: Path, given: dict[str, Any], jobs: int) -> tuple[str, float, dict[str, Any]]:
    os.environ["CHUNKSIM_CACHE"] = str(home)
    start = time.perf_counter()
    if engine == "c++":
        _engine.run_batch({**given, "jobs": jobs})
    else:
        body = None if given["stop_over_hours"] is None else grind.run_grind
        run_batch(**given, jobs=1, body=body or run_one)
    spent = time.perf_counter() - start
    return f"{engine} --jobs {jobs}", spent, written(home, given["name"])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--map", default="fray")
    parser.add_argument("--runs", type=int, default=4)
    parser.add_argument("--rolls", type=int, default=5)
    parser.add_argument("--seed", type=int, default=7)
    parser.add_argument("--grind", type=float, default=None, metavar="HOURS")
    parser.add_argument("--jobs", type=int, nargs="+", default=[1, 4, 16])
    parser.add_argument("--no-carry-areas", action="store_true")
    args = parser.parse_args()
    source = cache.data_root()
    given = {"name": "shadow", "payload": cache.read_cache(args.map)["data"], "base_map": args.map, "rolls": args.rolls,
             "runs": args.runs, "seed": args.seed, "carry_areas": not args.no_carry_areas, "stop_over_hours": args.grind}
    scratch = Path(tempfile.mkdtemp(prefix="shadow-runs-"))
    try:
        with ProcessPoolExecutor(1) as beside:
            slow = beside.submit(roll, "python", home_for(source, scratch, "python"), given, 1)
            fast = [roll("c++", home_for(source, scratch, f"cpp{jobs}"), given, jobs) for jobs in args.jobs]
            wanted_label, spent, wanted = slow.result()
    finally:
        shutil.rmtree(scratch)
    failed = False
    print(f"{wanted_label}: {spent:.1f}s, {len(wanted)} files")
    for label, took, got in fast:
        found = [line for name in sorted({*wanted, *got})
                 for line in differences(wanted.get(name), got.get(name), name, ordered=False)]
        failed = failed or bool(found)
        print(f"{label}: {took:.2f}s ({spent / took:.0f}x), {len(found)} differences")
        for line in found[:12]:
            print("   ", line[:300])
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
