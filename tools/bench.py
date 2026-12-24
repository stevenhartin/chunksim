"""Time the commands that matter on the C++ program and on the Python reference.

    python tools/bench.py [--map fray] [--repeat 3] [--only TEXT]

Each runs alone, against a throwaway cache sharing the real reference data, and
the best of `--repeat` is kept. Nothing is asserted: `shadow_cli.py` says
whether the answers agree, and this says what they cost.
"""

from __future__ import annotations

import argparse
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from chunksim.store import cache

ROOT = Path(__file__).resolve().parent.parent
ENGINES = {"Python": [sys.executable, "-m", "chunksim.cli"], "C++": [str(ROOT / "build/engine/chunksim")]}
COMMANDS = (
    "show --map {map}",
    "tasks --map {map} --recompute",
    "estimate --map {map} --recompute",
    "estimate --map {map}",
    "training --map {map}",
    "simulate --map {map} --rolls 10 --seed 5 --jobs 1 --cache-behaviour none",
    "simulate --map {map} --rolls 10 --seed 5 --runs 16 --cache-map bench --cache-behaviour none",
)


def best(engine: list[str], line: str, root: Path, repeat: int) -> float:
    environment = {**os.environ, "CHUNKSIM_CACHE": str(root), "CHUNKSIM_NO_WATERMARK": "1"}
    times = []
    for _ in range(repeat):
        started = time.perf_counter()
        subprocess.run([*engine, *shlex.split(line)], env=environment, check=True, capture_output=True)
        times.append(time.perf_counter() - started)
    return min(times)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--map", default="fray")
    parser.add_argument("--repeat", type=int, default=3)
    parser.add_argument("--only", default="", help="commands containing this text")
    args = parser.parse_args()
    held = cache.cache_root()
    print(f"{'':84}{'Python':>9}{'C++':>9}{'':>8}")
    with tempfile.TemporaryDirectory(prefix="chunksim-bench-") as scratch:
        for name in ENGINES:
            root = Path(scratch) / name / "cache"
            (root / "maps" / "fetched").mkdir(parents=True)
            shutil.copytree(held / "reference", root / "reference")
            shutil.copy2(held / "maps" / "fetched" / f"{args.map}.json", root / "maps" / "fetched")
        for template in COMMANDS:
            line = template.format(map=args.map)
            if args.only not in line:
                continue
            python, native = (best(ENGINES[name], line, Path(scratch) / name, args.repeat) for name in ENGINES)
            print(f"{line:84}{python:8.2f}s{native:8.2f}s{python / native:7.1f}x")
    return 0


if __name__ == "__main__":
    sys.exit(main())
