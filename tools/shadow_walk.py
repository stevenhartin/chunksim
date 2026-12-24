"""Run the C++ item walk beside the Python it replaces and compare every answer.

`costing/` is driven normally - one whole estimate and one training report per
world - and each top-level `_item_hours` call is answered by both, compared
field by field: hours, the sentence, the source, the knobs, the experience and
the children. Nothing is rounded; a difference in the last bit is a difference.

    CHUNKSIM_CACHE=... .venv/bin/python tools/shadow_walk.py [--map fray] [--jobs 8]

`--time` replays each world's calls through both on one core instead, which is
the number that decides whether the port is worth having. Conversion between
the two languages is left out of the C++ figure and reported beside it.

Developer tool. It needs the Python implementation, so it goes when that does.
"""

from __future__ import annotations

import argparse
import sys
import time
from collections.abc import Callable
from concurrent.futures import ProcessPoolExecutor
from typing import Any

from shadow import worlds

from chunksim import _engine
from chunksim.costing import barrows, colosseum, estimate, gauntlet, inputs, instanced, moons, raids, tzhaar
from chunksim.derive import pipeline
from chunksim.derive.search import WorldIndex
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.model.firebase import reverse_tasks_map
from chunksim.store import cache
from chunksim.store.derived_cache import Digests

_ACTIVITIES = (raids, tzhaar, colosseum, barrows, moons, gauntlet)


def _raid(item: str, seconds: float) -> tuple[float, str | None, str | None]:
    activity = next((found for module in _ACTIVITIES if (found := module.activity_for(item))), None)
    knob = instanced.knob_for(activity) if activity in instanced.RUN_ONLY_PLACES else None
    return seconds, activity, knob


def _assignments(walk: Any, gate: Any) -> list[tuple[float, float, str, str]]:
    """Which masters can send you there, as `_kill_facts` works it out."""
    found = []
    for master in walk.masters:
        key = master.key_for(gate)
        if key is None:
            continue
        override = (walk.heuristics.wait_hours.get(master.master) or {}).get(key)
        wait = override if override is not None else master.hours_to_be_assigned(key)
        sized = (walk.heuristics.slayer.get(master.master) or {}).get(key)
        if wait is not None and sized is not None and sized.count > 0:
            found.append((wait, sized.count, master.master, key))
    return found


def tables(walk: Any) -> dict[str, Any]:
    """Everything `_item_hours` can read off a `_Walk`, as plain tables."""
    rates = walk.heuristics
    gates = {gate: _assignments(walk, gate) for gate in set(walk.task_gates.values())}
    return {
        **{name: getattr(rates, name) for name in (
            "currency_per_hour", "action_seconds", "harvest_yield", "rarities", "shop_prices",
            "conversion_fees", "monsters", "superiors", "boss_monsters", "slayer_monsters")},
        "run_seconds": {
            place: instanced.run_seconds(place, rates.run_seconds) or 0.0
            for place in instanced.RUN_ONLY_PLACES
        },
        **{name: getattr(walk, name) for name in (
            "available", "reachable_lower", "unlocked_chunks", "reachable_sections", "superior_table",
            "superior_rolls", "herb_seconds", "yield_seconds", "recipes", "made_experience", "by_lower")},
        "task_gates": {monster: gates[gate] for monster, gate in walk.task_gates.items()},
        "raids": {item: _raid(item, seconds) for item, seconds in walk.raid_seconds.items()},
    }


def plain(priced: Any) -> Any:
    if priced is None:
        return None
    return (priced.hours, priced.detail, priced.source, priced.knobs, priced.experience,
            tuple(plain(child) for child in priced.children), priced.label)


class Shadow:
    """`_item_hours`, answered twice - or recorded, for `--time`."""

    def __init__(self, export: ChunkInfo, *, record: bool) -> None:
        self.info = _engine.chunk_info(export.data)
        self.record = record
        self.python: Callable[..., Any] = estimate._item_hours
        self.reset()

    def reset(self) -> None:
        self.worlds: dict[int, Any] = {}
        self.memos: dict[int, Any] = {}
        self.walks: dict[int, tuple[Any, Any, list[Any]]] = {}
        self.keep: list[Any] = []
        self.calls = 0
        self.found: list[str] = []

    def world(self, world: WorldIndex, chunk_info: ChunkInfo) -> Any:
        if id(world) not in self.worlds:
            self.keep.append(world)
            self.worlds[id(world)] = _engine.world(
                self.info, world.item_sources, world.locations.get("Shop", {})
            )
        return self.worlds[id(world)]

    def walk(self, walk: Any) -> tuple[Any, Any, list[Any]]:
        held = self.walks.get(id(walk))
        if held is None:
            # A walk rebuilt around the same fixpoint keeps what it settled.
            if id(walk.fixpoint) not in self.memos:
                self.keep.append(walk.fixpoint)
                self.memos[id(walk.fixpoint)] = _engine.memo()
            made = _engine.walk_inputs(self.world(walk.world, walk.chunk_info), tables(walk))
            held = (walk, _engine.ItemWalk(made, self.memos[id(walk.fixpoint)]), [])
            self.walks[id(walk)] = held
        return held

    def __call__(self, walk: Any, item: str, *, quantity: float = 1.0, amortise: bool = False,
                 trace: bool = False) -> Any:
        if walk.fixpoint.active:
            return self.python(walk, item, quantity=quantity, amortise=amortise, trace=trace)
        _, engine, calls = self.walk(walk)
        self.calls += 1
        ours = self.python(walk, item, quantity=quantity, amortise=amortise, trace=trace)
        if self.record:
            calls.append((item, quantity, amortise, trace))
        else:
            theirs = engine.price(item, quantity, amortise, trace)
            if plain(ours) != theirs:
                self.found.append(f"{item} x{quantity} {amortise} {trace}:\n    {plain(ours)}\n    {theirs}")
        return ours


def price(payload: dict[str, Any], export: ChunkInfo, tasks: Any) -> None:
    """Both commands that spend their time in the walk, on one world."""
    state, unlocked = pipeline.load_map_state(payload, export, tasks)
    derived = pipeline.derive(state, unlocked)
    known = Digests(chunkinfo="shadow", tasks_map="shadow")
    inputs.estimate_answer(state, unlocked, derived, known)
    inputs.training_statuses(state, unlocked, derived, known, valid=False)


def replay(shadow: Shadow, export: ChunkInfo) -> tuple[float, float, int]:
    """The recorded calls again, on fresh walks: Python's seconds and C++'s."""
    import dataclasses

    python = cpp = 0.0
    made = 0
    for walk, _, calls in list(shadow.walks.values()):
        fresh = dataclasses.replace(
            walk, fixpoint=estimate._Fixpoint(), leaf_routes={}, kill_facts={}, drop_rates={},
            open_locations={}, open_shops={}, task_routes={},
        )
        start = time.perf_counter()
        for item, quantity, amortise, trace in calls:
            shadow.python(fresh, item, quantity=quantity, amortise=amortise, trace=trace)
        python += time.perf_counter() - start
        built = _engine.walk_inputs(shadow.world(walk.world, walk.chunk_info), tables(walk))
        cpp += _engine.ItemWalk(built, _engine.memo()).replay(calls)
        made += len(calls)
    return python, cpp, made


def compare(share: list[tuple[str, dict[str, Any]]], record: bool = False) -> list[tuple[str, list[str], int, str]]:
    export = ChunkInfo(cache.read_chunkinfo())
    tasks = reverse_tasks_map(cache.read_blob(cache.TASKS_MAP_BLOB_NAME)["data"])
    shadow = Shadow(export, record=record)
    # Nested calls look the name up too, and pass straight through while timing.
    setattr(estimate, "_item_hours", shadow)
    setattr(inputs, "cached_enrich", lambda *args, **kw: next(a for a in (*args, *kw.values()) if callable(a))())
    out = []
    for name, payload in share:
        shadow.reset()
        note = ""
        try:
            price(payload, export, tasks)
        except (NotImplementedError, pipeline.ConvergenceError) as refused:
            note = f"refused: {refused}"
        if record:
            setattr(estimate, "_item_hours", shadow.python)
            best = [replay(shadow, export) for _ in range(3)]
            python, cpp = min(b[0] for b in best), min(b[1] for b in best)
            note = f"python {python * 1000:.1f}ms, c++ {cpp * 1000:.1f}ms, {python / cpp:.1f}x, {len(shadow.walks)} walks"
            setattr(estimate, "_item_hours", shadow)
        out.append((name, shadow.found, shadow.calls, note))
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare the C++ item walk with the Python it replaces.")
    parser.add_argument("--map", default="fray")
    parser.add_argument("--grind", default="fray-grind")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--fuzz", type=int, default=40, help="how many randomised worlds")
    parser.add_argument("--only", default=None, help="substring of a world's name")
    parser.add_argument("--time", action="store_true", help="time the first two worlds instead")
    args = parser.parse_args()
    export = ChunkInfo(cache.read_chunkinfo())
    chosen = [w for w in worlds(args.map, export, args.grind, args.fuzz) if args.only is None or args.only in w[0]]
    if args.time:
        for name, _, calls, note in compare(chosen[:2], record=True):
            print(f"{name}: {calls} calls, {note}")
        return 0
    bad = calls = 0
    with ProcessPoolExecutor(args.jobs) as pool:
        for part in pool.map(compare, [chosen[i :: args.jobs] for i in range(args.jobs)]):
            for name, found, made, note in part:
                calls += made
                bad += bool(found)
                if found or note:
                    print(f"{name}: {len(found)} differ {note}")
                    for line in found[:3]:
                        print(f"  {line[:900]}")
    print(f"{len(chosen)} worlds, {calls} calls, {bad} worlds differ")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
