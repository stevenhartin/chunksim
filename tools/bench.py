"""Time the commands that matter, on the program just built and on another.

    python tools/bench.py [--against PROGRAM] [--map fray] [--repeat 3] [--only TEXT]

`--against` is an earlier build to compare with, which is how a change shows it
costs nothing: copy `build/engine/chunksim` aside before making it. Each command
runs alone, against a throwaway cache sharing the real reference data, and the
best of `--repeat` is kept. Nothing is asserted.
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

from chunksim.gui import cache

ROOT = Path(__file__).resolve().parent.parent
BUILT = ROOT / "build/engine/chunksim"
COMMANDS = (
    "show --map {map}",
    "tasks --map {map} --recompute",
    "estimate --map {map} --recompute",
    "estimate --map {map}",
    "training --map {map}",
    "simulate --map {map} --rolls 10 --seed 5 --jobs 1 --cache-behaviour none",
    "simulate --map {map} --rolls 10 --seed 5 --runs 16 --cache-map bench --cache-behaviour none",
)


def best(program: Path, line: str, root: Path, repeat: int) -> float:
    environment = {**os.environ, "CHUNKSIM_CACHE": str(root), "CHUNKSIM_NO_WATERMARK": "1"}
    times = []
    for _ in range(repeat):
        started = time.perf_counter()
        subprocess.run([str(program), *shlex.split(line)], env=environment, check=True, capture_output=True)
        times.append(time.perf_counter() - started)
    return min(times)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--against", type=Path, metavar="PROGRAM", help="an earlier build of it")
    parser.add_argument("--map", default="fray")
    parser.add_argument("--repeat", type=int, default=3)
    parser.add_argument("--only", default="", help="commands containing this text")
    args = parser.parse_args()
    held = cache.cache_root()
    programs = [BUILT, *([args.against.resolve()] if args.against else [])]
    print(f"{'':84}{'built':>9}" + (f"{'against':>9}" if args.against else ""))
    with tempfile.TemporaryDirectory(prefix="chunksim-bench-") as scratch:
        for at in range(len(programs)):
            root = Path(scratch) / str(at) / "cache"
            (root / "maps" / "fetched").mkdir(parents=True)
            shutil.copytree(held / "reference", root / "reference")
            shutil.copy2(held / "maps" / "fetched" / f"{args.map}.json", root / "maps" / "fetched")
        for template in COMMANDS:
            line = template.format(map=args.map)
            if args.only not in line:
                continue
            times = [best(program, line, Path(scratch) / str(at), args.repeat) for at, program in enumerate(programs)]
            print(f"{line:84}" + "".join(f"{taken:8.2f}s" for taken in times))
    return 0


if __name__ == "__main__":
    sys.exit(main())
