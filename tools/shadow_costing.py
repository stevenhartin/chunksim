"""Price worlds with the Python and the C++ `costing/` and compare the layers.

    python tools/shadow_costing.py [--map fray] [--grind fray-grind] [--jobs 8] [--fuzz 20]

Each layer is compared as it is built rather than only at the end, so a
difference names the module it came from. Exits 1 on any difference.
"""

from __future__ import annotations

import argparse
import sys
import time
from concurrent.futures import ProcessPoolExecutor
from dataclasses import fields, is_dataclass
from typing import Any

from shadow import differences, worlds

from chunksim import _engine
from chunksim.costing import gathering, inputs
from chunksim.derive import pipeline
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.model.firebase import reverse_tasks_map
from chunksim.store import cache


def plain(value: Any) -> Any:
    """A dataclass as the tuple of its fields, which is what the binding hands back."""
    if is_dataclass(value):
        return tuple(plain(getattr(value, field.name)) for field in fields(value))
    if isinstance(value, dict):
        return {key: plain(entry) for key, entry in value.items()}
    return tuple(plain(entry) for entry in value) if isinstance(value, (list, tuple)) else value


def compare(share: list[tuple[str, dict[str, Any]]]) -> list[tuple[str, list[str], float, float]]:
    export = ChunkInfo(cache.read_chunkinfo())
    tasks = reverse_tasks_map(cache.read_blob(cache.TASKS_MAP_BLOB_NAME)["data"])
    base = _engine.chunk_info(export.data)
    blobs = inputs.load_reference()
    tables = _engine.GatheringTables(cache.read_gathering())
    out = []
    for name, payload in share:
        found: list[str] = []
        state, unlocked = pipeline.load_map_state(payload, export, tasks)
        mine, _ = _engine.load_map_state(base, payload, tasks)
        try:
            ours = pipeline.derive(state, unlocked)
        except (pipeline.ConvergenceError, NotImplementedError):
            continue  # shadow_derive's business
        theirs, _ = _engine.derive(mine, unlocked)
        start = time.perf_counter()
        priced, seen = gathering.priced_methods(
            export, ours.challenges.valid, blobs.gathering, frozenset(ours.challenges.available_items))
        banded = gathering.banded_methods(priced)
        slow = time.perf_counter() - start
        start = time.perf_counter()
        got = _engine.gathering(tables, base, theirs)
        fast = time.perf_counter() - start
        wanted = (plain(priced), seen.skills, seen.no_curve, seen.no_experience, seen.refused, plain(banded))
        for layer, left, right in zip(("rates", "skills", "no_curve", "no_experience", "refused", "banded"), wanted, got):
            found += differences(left, right, f"gathering {layer}")
        out.append((name, found, slow, fast))
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare the C++ costing layers with the Python ones.")
    parser.add_argument("--map", default="fray")
    parser.add_argument("--grind", default="fray-grind")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--fuzz", type=int, default=20, help="how many randomised worlds")
    parser.add_argument("--only", default=None, help="substring of a world's name")
    args = parser.parse_args()
    export = ChunkInfo(cache.read_chunkinfo())
    grind = args.grind if args.grind != "none" else None
    chosen = [w for w in worlds(args.map, export, grind, args.fuzz) if args.only is None or args.only in w[0]]
    bad = priced = 0
    slow = fast = 0.0
    with ProcessPoolExecutor(args.jobs) as pool:
        for part in pool.map(compare, [chosen[i :: args.jobs] for i in range(args.jobs)]):
            for name, found, python, engine in part:
                priced += 1
                bad += bool(found)
                slow, fast = slow + python, fast + engine
                if found:
                    print(f"{name}: {len(found)}")
                    for line in found[:6]:
                        print(f"  {line[:300]}")
    print(f"{priced} of {len(chosen)} worlds priced, {bad} differ; "
          f"Python {slow:.1f}s, C++ {fast:.2f}s ({slow / max(fast, 1e-9):.1f}x)")
    return 1 if bad or not priced else 0


if __name__ == "__main__":
    sys.exit(main())
