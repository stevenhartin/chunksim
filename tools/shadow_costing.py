"""Price worlds with the Python and the C++ `costing/` and compare the layers.

    python tools/shadow_costing.py [--map fray] [--grind fray-grind] [--jobs 8] [--fuzz 20]

Each layer is compared as it is built rather than only at the end, so a
difference names the module it came from. Exits 1 on any difference.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from concurrent.futures import ProcessPoolExecutor
from dataclasses import fields, is_dataclass
from functools import partial
from typing import Any

from shadow import differences, worlds

from chunksim import _engine
from chunksim.costing import coverage, dps_bridge, gathering, inputs
from chunksim.costing.estimate import EstimateResult, estimate
from chunksim.derive import pipeline
from chunksim.derive.search import build_world_index
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.model.firebase import reverse_tasks_map
from chunksim.store import cache
from chunksim.store.derived_cache import Digests


def plain(value: Any) -> Any:
    """A dataclass as the tuple of its fields, which is what the binding hands back."""
    if is_dataclass(value):
        return tuple(plain(getattr(value, field.name)) for field in fields(value))
    if isinstance(value, dict):
        return {key: plain(entry) for key, entry in value.items()}
    return tuple(plain(entry) for entry in value) if isinstance(value, (list, tuple)) else value


def estimated(result: EstimateResult) -> dict[str, Any]:
    """An estimate's fields, and the totals it works out from them."""
    buckets = result.buckets
    masters = {field.name: plain(getattr(result, field.name)) for field in fields(result)}
    # Only what a report reads of a master; the rest is `slayer.py`'s own.
    masters["slayer"] = masters["slayer"] and masters["slayer"][:4]
    masters["slayer_masters"] = tuple(master[:4] for master in masters["slayer_masters"])
    return {
        **masters, "buckets": buckets, "total_hours": result.total_hours,
        "sources": {b: tuple((name, hours) for name, hours, _ in result.sources_in(b)) for b in buckets},
    }


def rate_differences(ours: Any, theirs: dict[str, Any], path: str) -> list[str]:
    """Two sets of rates. Python walks a frozenset for the skills a combat curve
    covers, so where those land in `computed` is not an answer it gives twice."""
    left, right = rates_of(ours), theirs
    found = list(differences(left.pop("computed"), right.pop("computed"), f"{path}/computed", ordered=False))
    return found + list(differences(left, right, path, ordered=False))


def rates_of(heuristics: Any) -> dict[str, Any]:
    """`Heuristics` as the binding hands it back, less what it does not carry."""
    held = {field.name: plain(getattr(heuristics, field.name)) for field in fields(heuristics)}
    for name in ("pinned", "boss_monsters", "slayer_monsters", "gear_monsters"):
        held.pop(name, None)
    return held


def priced_from_scratch(with_fights: bool) -> None:
    """Never answer from disk, and price combat only where asked to."""
    setattr(dps_bridge, "DPS_AVAILABLE", with_fights and dps_bridge.DPS_AVAILABLE)
    setattr(inputs, "cached_enrich", lambda compute, *args, **kw: compute())


def as_text(data: dict[str, Any]) -> dict[str, str]:
    """Each branch as `--export-json` writes it, which tells an int from a float."""
    return {name: json.dumps(part, sort_keys=True) for name, part in data.items()}


def rows_of(state: Any, derived: Any, heuristics: Any, *, valid: bool) -> dict[str, Any]:
    reach = coverage.Reachability.from_derived(derived, state)
    return {skill: [row.as_dict() for row in coverage.statuses_for(
        state.chunk_info, heuristics, skill, derived.challenges.valid.get(skill) or {}, only_reachable=valid,
        absent=coverage.UNREACHABLE if valid else coverage.UNCOMPLETABLE, reach=reach)] for skill in coverage.SKILLS}


def reports(state: Any, derived: Any, heuristics: Any, blobs: Any) -> tuple[dict[str, Any], ...]:
    """What `chunksim training` prints: the best per skill, every method, and what priced each."""
    best = coverage.best_methods(derived, state.chunk_info, heuristics, inputs.effective_levels(state, blobs), coverage.SKILLS)
    methods = {skill: [option.as_dict() for option in coverage.skill_methods(derived, state.chunk_info, heuristics, skill)]
               for skill in coverage.SKILLS}
    return {k: v.as_dict() if v else None for k, v in best.items()}, methods, rows_of(state, derived, heuristics, valid=True)


def compare(share: list[tuple[str, dict[str, Any]]], with_fights: bool) -> list[tuple[str, list[str], float, float]]:
    export = ChunkInfo(cache.read_chunkinfo())
    tasks = reverse_tasks_map(cache.read_blob(cache.TASKS_MAP_BLOB_NAME)["data"])
    base = _engine.chunk_info(export.data)
    blobs = inputs.load_reference()
    tables = _engine.GatheringTables(cache.read_gathering())
    rated, _ = inputs.load_heuristics(export, None, blobs)
    reference = _engine.ReferenceBlobs({
        "scraped": blobs.scraped, "overrides": blobs.overrides, "courier": blobs.courier, "bounty": blobs.bounty,
        "recipes": inputs._recipe_blob(), "gathering": cache.read_gathering(), "aliases": dict(blobs.aliases),
        "linked": blobs.linked_experience, "set": blobs.set_experience})
    world = build_world_index(export)
    pinned = frozenset(blobs.overrides.get("training") or {})
    priced_from_scratch(with_fights)
    whole = _engine.Reference(base, reference, with_fights)
    carried: Any = None  # the last world's fights, as a run hands them on
    held: Any = None
    known = Digests(chunkinfo="shadow", tasks_map="shadow")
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
        start = time.perf_counter()
        heuristics, layers, seen = inputs._gathered(state, ours, rated, blobs, blobs.levels, pinned)
        slow += time.perf_counter() - start
        start = time.perf_counter()
        got = _engine.gathered(reference, mine, theirs)
        fast += time.perf_counter() - start
        spent = (plain(layers), heuristics.action_seconds, plain(heuristics.training), seen.refused)
        for layer, left, right in zip(("banded", "action_seconds", "training", "refused"), spent, got):
            found += differences(left, right, f"gathered {layer}")
        start = time.perf_counter()
        given = (state, unlocked, ours, rated, blobs.levels, known)
        final, seen_fights = inputs.priced_heuristics(*given, world=world, reference=blobs)
        answer = estimate(state, ours, world, final, level_overrides=inputs.effective_levels(state, blobs),
                          recipes=blobs.recipes)
        slow += time.perf_counter() - start
        start = time.perf_counter()
        rates, covered, _ = _engine.priced_heuristics(whole, mine, theirs)
        counted = _engine.estimate(whole, mine, theirs, rates)
        fast += time.perf_counter() - start
        found += rate_differences(final, rates.as_python(), "priced")
        found += differences(plain(seen_fights), covered, "coverage")
        found += differences(estimated(answer), {name: counted[name] for name in estimated(answer)}, "estimate")
        for layer, left, right in zip(("estimate json", "best", "methods", "statuses", "every status"), (
                answer.as_dict(), *reports(state, ours, final, blobs), rows_of(state, ours, final, valid=False)), (
                _engine.estimate_dict(whole, mine, theirs, rates), *_engine.training_dict(whole, mine, theirs, rates, True),
                _engine.training_dict(whole, mine, theirs, rates, False)[2])):
            found += differences(as_text(left), as_text(right), layer)
        if with_fights:
            final, _, carried = inputs.priced_heuristics_reusing(*given, world=world, reference=blobs, previous=carried)
            rates, _, held = _engine.priced_heuristics(whole, mine, theirs, held)
            found += rate_differences(final, rates.as_python(), "carried")
        out.append((name, found, slow, fast))
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare the C++ costing layers with the Python ones.")
    parser.add_argument("--map", default="fray")
    parser.add_argument("--grind", default="fray-grind")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--fuzz", type=int, default=20, help="how many randomised worlds")
    parser.add_argument("--only", default=None, help="substring of a world's name")
    parser.add_argument("--without-dps", action="store_true", help="price as an install without the calculator does")
    args = parser.parse_args()
    export = ChunkInfo(cache.read_chunkinfo())
    grind = args.grind if args.grind != "none" else None
    chosen = [w for w in worlds(args.map, export, grind, args.fuzz) if args.only is None or args.only in w[0]]
    bad = priced = 0
    slow = fast = 0.0
    with ProcessPoolExecutor(args.jobs) as pool:
        for part in pool.map(partial(compare, with_fights=not args.without_dps),
                             [chosen[i :: args.jobs] for i in range(args.jobs)]):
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
