"""Run the C++ engine beside the Python it replaces and compare every call.

`derive` is driven normally; each `gather_chunks_info` and `calc_challenges` it
makes is answered by both, and any difference is reported by path. Insertion
order is compared as well as content, because later passes break ties on it.

The worlds are chosen for the branches they reach, not for their number: the
fetched map, states sampled from a saved grind, every rollable chunk at once,
the fetched map with each rule flipped in turn, and randomised worlds. **The
last are the ones that carry the weight.** `Boosting`, `Multi Step Processing`,
`Farming Primary` and `Rare Drop` each change nothing at all on the reference
map, so agreeing there proves nothing about them; random chunks, rules, level
caps, floors, backlogs and manual tasks are what reach those branches.

    CHUNKSIM_CACHE=... .venv/bin/python tools/shadow.py [--map fray] [--jobs 8]

Developer tool. It needs the Python implementation, so it goes when that does.
"""

from __future__ import annotations

import argparse
import copy
import dataclasses
import json
import random
import sys
import time
from collections.abc import Iterator, Mapping
from concurrent.futures import ProcessPoolExecutor
from typing import Any

from chunksim import _engine
from chunksim.derive import pipeline
from chunksim.derive.challenges import (
    _FORCED_PRIMARY, _PROCESSING_SKILLS, _UNIVERSAL_PRIMARY, calc_challenges,
)
from chunksim.derive.sources import gather_chunks_info
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.model.firebase import reverse_tasks_map
from chunksim.store import cache

_LIMIT = 5


def differences(ours: Any, theirs: Any, path: str = "", *, ordered: bool = True) -> Iterator[str]:
    """Where two nested mappings part company, Python's answer first."""
    if isinstance(ours, Mapping) and isinstance(theirs, Mapping):
        for key in ours.keys() - theirs.keys():
            yield f"{path}/{key}: only Python ({str(ours[key])[:80]})"
        for key in theirs.keys() - ours.keys():
            yield f"{path}/{key}: only C++ ({str(theirs[key])[:80]})"
        for key in ours.keys() & theirs.keys():
            yield from differences(ours[key], theirs[key], f"{path}/{key}")
        if ordered and ours.keys() == theirs.keys() and list(ours) != list(theirs):
            at = next(i for i, (a, b) in enumerate(zip(ours, theirs)) if a != b)
            yield f"{path}: order differs at {at}: {list(ours)[at]!r} / {list(theirs)[at]!r}"
    elif type(ours) is not type(theirs) or ours != theirs:
        yield f"{path}: {ours!r} / {theirs!r}"


class Shadow:
    """The two entry points, answered twice."""

    def __init__(self, export: ChunkInfo) -> None:
        self.base = _engine.chunk_info(export.data)
        self.base_data = export.data
        self.overlays: dict[int, tuple[Any, Any]] = {}
        self.found: list[str] = []
        self.calls = 0
        self.seconds = {"py gather": 0.0, "c++ gather": 0.0, "py calc": 0.0, "c++ calc": 0.0}
        self._gather, self._calc = gather_chunks_info, calc_challenges

    def info(self, chunk_info: ChunkInfo) -> Any:
        if chunk_info.data is self.base_data:
            return self.base
        held = self.overlays.get(id(chunk_info.data))
        if held is None:
            base = self.base_data["challenges"]
            extra = {
                category: {k: v for k, v in entries.items() if base.get(category, {}).get(k) is not v}
                for category, entries in chunk_info.challenges.items()
                if entries is not base.get(category)
            }
            held = (chunk_info.data, self.base.with_challenges(extra))
            self.overlays[id(chunk_info.data)] = held
        return held[1]

    def report(self, what: str, ours: Any, theirs: Any, **how: Any) -> None:
        for at, line in enumerate(differences(ours, theirs, what, **how)):
            if at < _LIMIT:
                self.found.append(line)

    def gather(self, chunk_ids: Any, reachable: Any, chunk_info: ChunkInfo, **kw: Any) -> Any:
        start = time.perf_counter()
        index = self._gather(chunk_ids, reachable, chunk_info, **kw)
        self.seconds["py gather"] += time.perf_counter() - start
        *tables, seconds = _engine.gather_chunks_info(
            self.info(chunk_info), chunk_ids, reachable, kw["rules"], kw["backlogged_sources"],
            kw["manual_monsters"], kw["manual_equipment"], kw["max_skill"], kw["valid_tasks"],
            kw["passive_skill"], kw["slayer_trainable"],
        )
        self.seconds["c++ gather"] += seconds
        self.calls += 1
        for field, table in zip(dataclasses.fields(index), tables, strict=True):
            self.report(field.name, getattr(index, field.name), table)
        return index

    def calc(self, chunk_ids: Any, reachable: Any, index: Any, chunk_info: ChunkInfo, **kw: Any) -> Any:
        start = time.perf_counter()
        result = self._calc(chunk_ids, reachable, index, chunk_info, **kw)
        self.seconds["py calc"] += time.perf_counter() - start
        valid, items, objects, seconds = _engine.calc_challenges(
            self.info(chunk_info), chunk_ids, reachable, index, kw["rules"], kw["max_skill"],
            kw["backlogged_sources"], kw["passive_skill"], kw["backlog"], kw["manual_tasks"],
            kw["completed_challenges"], kw["forced_valid"], sorted(kw["locked_equipment"]),
            kw["construction_locked"], kw["slayer_locked_level"], 15,
        )
        self.seconds["c++ calc"] += seconds
        self.calls += 1
        # Python iterates a frozenset for the processing skills, so their order
        # among the categories is not an answer it gives twice.
        self.report("valid", result.valid, valid, ordered=False)
        fixed = [s for s in result.valid if s not in _PROCESSING_SKILLS]
        if fixed != [s for s in valid if s not in _PROCESSING_SKILLS]:
            self.found.append("valid: category order differs")
        self.report("available_items", result.available_items, items)
        self.report("available_objects", result.available_objects, objects)
        return result


def worlds(name: str, export: ChunkInfo, grind: str | None, fuzz: int) -> list[tuple[str, dict[str, Any]]]:
    """Every payload to compare on, by what it is."""
    payload = cache.read_cache(name)["data"]
    found = [(name, payload)]
    every = copy.deepcopy(payload)
    every["chunks"]["unlocked"] = {chunk: chunk for chunk in export.sections}
    found.append((f"{name} with every chunk", every))
    if grind is not None:
        for run in range(1, 101, 9):
            found.append((f"{grind}/run-{run:03}", cache.read_cache(f"{grind}/run-{run:03}")["data"]))
    for rule, value in sorted(payload.get("rules", {}).items()):
        if isinstance(value, bool):
            flipped = copy.deepcopy(payload)
            flipped["rules"][rule] = not value
            found.append((f"{name}, {rule} {'off' if value else 'on'}", flipped))
    for rule, value in (("Secondary Primary Amount", "50"), ("Secondary Primary Amount", "100"),
                        ("Rare Drop Amount", "0"), ("Collection Log Clues Amount", "50")):
        changed = copy.deepcopy(payload)
        changed["rules"][rule] = value
        found.append((f"{name}, {rule} {value}", changed))
    found += [(f"random {seed}", randomised(payload, export, seed)) for seed in range(fuzz)]
    return found


def randomised(payload: dict[str, Any], export: ChunkInfo, seed: int) -> dict[str, Any]:
    """A world nobody plays, holding every kind of setting a map can carry."""
    rng = random.Random(seed)
    world = copy.deepcopy(payload)
    chunks = sorted(export.sections)
    world["chunks"]["unlocked"] = {c: c for c in rng.sample(chunks, rng.choice([15, 60, 200, 600]))}
    rules = world["rules"]
    for rule, value in rules.items():
        if isinstance(value, bool) and rule != "KeyItem Bosses" and rng.random() < 0.35:
            rules[rule] = not value
    rules["Secondary Primary Amount"] = rng.choice(["1", "10", "51", "200"])
    rules["Rare Drop Amount"] = rng.choice(["0", "50", "1000", "5000"])
    rules["Collection Log Clues Amount"] = rng.choice(["1", "30", "100"])
    branch = world["chunkinfo"]
    skills = sorted(_UNIVERSAL_PRIMARY)
    branch["passiveSkill"] = {s: rng.randrange(1, 99) for s in rng.sample(skills, rng.randrange(8))}
    branch["maxSkill"] = {s: rng.randrange(1, 99) for s in rng.sample(skills, rng.randrange(8))}
    branch["constructionLocked"] = rng.random() < 0.3
    if rng.random() < 0.4:
        monster = rng.choice(sorted(export.slayer_tasks))
        branch["slayerLocked"] = {"monster": monster, "level": rng.randrange(1, 99)}
    named = [(skill, name) for skill, entries in export.challenges.items() for name in entries]
    for field, count in (("backlog", 150), ("manualTasks", 40), ("completedChallenges", 300)):
        held: dict[str, dict[str, Any]] = {}
        for skill, name in rng.sample(named, rng.randrange(count)):
            level = export.challenges[skill][name].get("Level", True)
            held.setdefault(skill, {})[name] = level if field == "manualTasks" else True
        branch[field] = held
    items = sorted({i for skill in export.skill_items.values() for table in skill.values() for i in table})
    branch["backloggedSources"] = {
        "items": {i: True for i in rng.sample(items, rng.randrange(60))},
        "monsters": {m: True for m in rng.sample(sorted(export.drops), rng.randrange(20))},
        "shops": {m: True for m in rng.sample(sorted(export.shop_items), rng.randrange(10))},
    }
    branch["manualMonsters"] = {
        "Monsters": {m: True for m in rng.sample(sorted(export.drops), rng.randrange(10))},
        "Items": {i: rng.random() < 0.5 for i in rng.sample(items, rng.randrange(20))},
        "Shops": {m: True for m in rng.sample(sorted(export.shop_items), rng.randrange(5))},
        "Objects": {"Anvil": True, "Furnace": True} if rng.random() < 0.5 else {},
    }
    if seed % 3 == 0:
        # A boost only decides anything for a skill that is floored and *not*
        # trainable, on a map holding the item. Left to chance that never
        # happened, so a third of these worlds arrange it.
        rules["Boosting"] = True
        world["chunks"]["unlocked"] = {c: c for c in rng.sample(chunks, rng.choice([4, 15, 40]))}
        branch["passiveSkill"] = {s: rng.randrange(2, 95) for s in skills}
        boosts = export.code_items["boostItems"]
        held_boosts = sorted({b.partition("~")[0] for table in boosts.values() for b in table})
        branch["manualMonsters"]["Items"].update(
            {b: True for b in rng.sample(held_boosts, len(held_boosts) * 2 // 3)}
        )
    if seed % 5 == 0:
        # The one challenge upstream forces to be primary, and what it needs.
        arena = export.challenges["Magic"][_FORCED_PRIMARY[1]]
        rules["Secondary MTA"] = seed % 2 == 0
        plus = export.code_items["itemsPlus"]
        for ref in arena["Items"]:
            rune = ref.replace("*", "")
            # Held, but only as a by-product: the case the gate exists for.
            branch["manualMonsters"]["Items"][plus.get(rune, [rune])[0]] = False
        world["chunks"]["unlocked"] = {c: c for c in arena["Chunks"]}
        branch["maxSkill"].pop("Magic", None)
        branch["passiveSkill"]["Magic"] = 60
        branch["slayerLocked"] = None
    return world


def compare(share: list[tuple[str, dict[str, Any]]]) -> list[tuple[str, list[str], int, dict[str, float]]]:
    export = ChunkInfo(cache.read_chunkinfo())
    tasks = reverse_tasks_map(cache.read_blob(cache.TASKS_MAP_BLOB_NAME)["data"])
    shadow = Shadow(export)
    setattr(pipeline, "gather_chunks_info", shadow.gather)
    setattr(pipeline, "calc_challenges", shadow.calc)
    out = []
    for name, payload in share:
        shadow.found, shadow.calls, shadow.overlays = [], 0, {}
        shadow.seconds = dict.fromkeys(shadow.seconds, 0.0)
        state, unlocked = pipeline.load_map_state(payload, export, tasks)
        try:
            pipeline.derive(state, unlocked)
        except (NotImplementedError, pipeline.ConvergenceError) as refused:
            shadow.found = shadow.found or ([] if shadow.calls else [f"refused: {refused}"])
        out.append((name, shadow.found, shadow.calls, shadow.seconds))
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare the C++ engine with the Python it replaces.")
    parser.add_argument("--map", default="fray")
    parser.add_argument("--grind", default="fray-grind")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--fuzz", type=int, default=150, help="how many randomised worlds")
    parser.add_argument("--only", default=None, help="substring of a world's name")
    args = parser.parse_args()
    export = ChunkInfo(cache.read_chunkinfo())
    chosen = [w for w in worlds(args.map, export, args.grind, args.fuzz) if args.only is None or args.only in w[0]]
    total: dict[str, float] = {}
    bad = calls = 0
    with ProcessPoolExecutor(args.jobs) as pool:
        for part in pool.map(compare, [chosen[i :: args.jobs] for i in range(args.jobs)]):
            for name, found, made, seconds in part:
                calls += made
                for key, value in seconds.items():
                    total[key] = total.get(key, 0.0) + value
                refused = found and found[0].startswith("refused")
                bad += bool(found) and not refused
                if found:
                    print(f"{name}:")
                    for line in found[:8]:
                        print(f"  {line}")
    print(f"{len(chosen)} worlds, {calls} calls, {bad} worlds differ")
    print(json.dumps({k: round(v, 3) for k, v in total.items()}))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
