"""Run the whole C++ derivation beside the Python one and compare every field.

`shadow.py` holds the two hot passes to each other call by call; this holds
what they add up to: the payload decoding, the area loop, best in slot, task
classification, the synthesised challenges and the roll candidates. Each world
is derived twice, the second time with a neighbour added and the first answer
carried in, which is what a roll of a simulation does.

    CHUNKSIM_CACHE=... .venv/bin/python tools/shadow_derive.py [--map fray] [--jobs 8]

Developer tool. It needs the Python implementation, so it goes when that does.
"""

from __future__ import annotations

import argparse
import random
import sys
import time
from collections.abc import Mapping
from concurrent.futures import ProcessPoolExecutor
from typing import Any

from chunksim import _engine
from chunksim.derive import pipeline
from chunksim.derive.challenges import _PROCESSING_SKILLS
from chunksim.derive.delta import compare as compare_derived
from chunksim.derive.neighbours import eligible_neighbours
from chunksim.derive.search import build_world_index, search
from chunksim.derive.sections import describe_sections
from chunksim.derive.unlock import delta_from
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.model.firebase import reverse_tasks_map
from chunksim.store import cache

from shadow import differences, worlds

_REFUSED = (NotImplementedError, pipeline.ConvergenceError, _engine.ConvergenceError)


def fields(derived: pipeline.Derived) -> dict[str, Any]:
    """The Python answer in the shape the binding gives its own."""
    index, challenges, bis = derived.source_index, derived.challenges, derived.bis
    return {
        "reachable_sections": derived.reachable_sections,
        "expanded_chunks": derived.expanded_chunks,
        "source_index": {name: getattr(index, name) for name in index.as_dict()},
        "challenges": {
            "valid": challenges.valid,
            "available_items": challenges.available_items,
            "available_objects": challenges.available_objects,
        },
        "bis": {
            name: getattr(bis, name)
            for name in ("picks", "tasks", "completed", "active", "outdated", "slots", "current_chunk")
        },
        "skills": {
            skill: (t.active, t.obsolete, t.completed, t.primary)
            for skill, t in derived.task_classification.skills.items()
        },
        "other": {
            name: ([(g.name, g.active, g.completed) for g in t.groups], t.active_total, t.completed_total, t.current_chunk)
            for name, t in derived.other_tasks.categories.items()
        },
        "injected": derived.injected,
    }


def unlike(ours: Mapping[str, Any], theirs: Mapping[str, Any]) -> list[str]:
    found: list[str] = []
    for name in ours:
        if name in ("reachable_sections", "skills", "injected"):
            # Merged over a Python set of keys, so the order is not an answer.
            found += differences(ours[name], theirs[name], name, ordered=False)
        elif name == "challenges":
            found += differences(ours[name]["valid"], theirs[name]["valid"], "valid", ordered=False)
            fixed = [s for s in ours[name]["valid"] if s not in _PROCESSING_SKILLS]
            if fixed != [s for s in theirs[name]["valid"] if s not in _PROCESSING_SKILLS]:
                found.append("valid: category order differs")
            for part in ("available_items", "available_objects"):
                found += differences(ours[name][part], theirs[name][part], part)
        else:
            found += differences(ours[name], theirs[name], name)
    return found


def unordered(ours: Any, theirs: Any, path: str) -> list[str]:
    """Equal as data, for a report whose names came out of a Python set."""
    return [] if ours == theirs else list(differences(ours, theirs, path)) or [f"{path} differs"]


def compare(share: list[tuple[str, dict[str, Any]]]) -> list[tuple[str, list[str], float, float]]:
    export = ChunkInfo(cache.read_chunkinfo())
    tasks = reverse_tasks_map(cache.read_blob(cache.TASKS_MAP_BLOB_NAME)["data"])
    base = _engine.chunk_info(export.data)
    graph = _engine.SectionGraph(base)
    world, engine_world = build_world_index(export), _engine.WorldIndex(base)
    names = [*world.item_sources, *(n for table in world.locations.values() for n in table),
             *(n for entries in export.challenges.values() for n in entries)]
    out = []
    for name, payload in share:
        state, unlocked = pipeline.load_map_state(payload, export, tasks)
        mine, held = _engine.load_map_state(base, payload, tasks)
        found = [] if held == unlocked and list(held) == list(unlocked) else ["unlocked differs"]
        rng = random.Random(name)
        carry: dict[str, Any] = {}
        previous: tuple[Any, ...] | None = None
        slow = fast = 0.0
        for step in range(2):
            start = time.perf_counter()
            try:
                ours = pipeline.derive(state, unlocked, **carry)
            except _REFUSED as refused:
                try:
                    _engine.derive(mine, unlocked, **carry)
                except _REFUSED as also:
                    if str(refused).split("(")[0] != str(also).split("(")[0]:
                        found.append(f"refusals differ: {refused} / {also}")
                    break
                found.append(f"only Python refused: {refused}")
                break
            slow += time.perf_counter() - start
            try:
                theirs, seconds = _engine.derive(mine, unlocked, **carry)
            except _REFUSED as refused:
                found.append(f"only C++ refused: {refused}")
                break
            fast += seconds
            found += [f"step {step}: {line}" for line in unlike(fields(ours), theirs.as_python())]
            pool = eligible_neighbours(state, unlocked, ours)
            made = [(n.number, n.chunk_id, n.nickname, n.via_section, n.via_ref) for n in pool]
            if made != _engine.neighbours(mine, unlocked, theirs, graph):
                found.append(f"step {step}: neighbours differ")
            if previous is not None:
                held_ours, held_theirs, held, chunk = previous
                delta = delta_from(held_ours, ours, chunk, state=state).as_dict()
                found += unordered(delta, _engine.unlock_delta(held_theirs, theirs, chunk, mine), "unlock")
                changed = compare_derived(held_ours, ours, unlocked=(held, unlocked)).as_dict()
                found += unordered(changed, _engine.compare(held_theirs, theirs, held, unlocked), "delta")
                # Python's fuzzy ranking takes seconds a query, so a few worlds ask.
                asked = rng.sample(names, 2) if rng.random() < 0.12 else []
                for query in [*asked, *(q[: len(q) // 2] + q[len(q) // 2 + 1 :] for q in asked)]:
                    hits = [h.as_dict() for h in search(world, query, unlocked=unlocked, derived=ours, limit=8)]
                    if hits != (got := _engine.search(engine_world, query, unlocked, theirs, 8)):
                        found.append(f"search {query!r}: {hits} / {got}"[:900])
            described = [s.as_dict() for s in describe_sections(unlocked, ours.reachable_sections, export)]
            if described != _engine.describe_sections(unlocked, theirs, base):
                found.append(f"step {step}: described sections differ")
            if not pool:
                break
            chunk = rng.choice(pool).chunk_id
            previous = (ours, theirs, unlocked, chunk)
            unlocked = {**unlocked, chunk: True}
            carry = {"carry_areas": ours.expanded_chunks, "carry_valid": ours.challenges.valid}
        out.append((name, found, slow, fast))
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare the whole C++ derivation with the Python one.")
    parser.add_argument("--map", default="fray")
    parser.add_argument("--grind", default="fray-grind")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--fuzz", type=int, default=150, help="how many randomised worlds")
    parser.add_argument("--only", default=None, help="substring of a world's name")
    args = parser.parse_args()
    export = ChunkInfo(cache.read_chunkinfo())
    grind = args.grind if args.grind != "none" else None
    chosen = [w for w in worlds(args.map, export, grind, args.fuzz) if args.only is None or args.only in w[0]]
    bad = 0
    slow = fast = 0.0
    with ProcessPoolExecutor(args.jobs) as pool:
        for part in pool.map(compare, [chosen[i :: args.jobs] for i in range(args.jobs)]):
            for name, found, python, engine in part:
                bad += bool(found)
                slow, fast = slow + python, fast + engine
                if found:
                    print(f"{name}: {len(found)}")
                    for line in found[:6]:
                        print(f"  {line[:300]}")
    print(f"{len(chosen)} worlds, {bad} differ; Python {slow:.1f}s, C++ {fast:.2f}s ({slow / max(fast, 1e-9):.1f}x)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
