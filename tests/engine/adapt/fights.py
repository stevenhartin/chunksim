"""The fights in `costing/`, as the tests spell them. See `engine/views.py` for what may go here.

The engine files the encounter types with the raids that use them, so most of
this is which name went where. **`dps_bridge` is the larger half**: the tests pass
loadouts as a dict and targets as `(key, target)` pairs, and name each
circumstance of a fight as a keyword, where the engine takes an `Armoury`, a list
of targets and a `Fight`.
"""

from __future__ import annotations

import dataclasses
from functools import cached_property
from typing import Any, Callable, Iterable, Iterator, Mapping

import engine._reflected as _reflected
import pytest
from engine.views import ChunkInfo, adapts, field_names, of

DROPPED = (None, None, None)

# What a mechanic, a phase or a script is called, which the engine says in a comment.
field_names("Mechanic", note=DROPPED)
field_names("Phase", name=DROPPED, note=DROPPED)
field_names("FightScript", note=DROPPED)
field_names("Answer", mode="setting", variant="setting")
field_names("Target", name="identity")
# Only a kill's length and its cost are read; the library's own workings are not kept.
field_names("KillEstimate", dps=DROPPED, max_hit=DROPPED, accuracy=DROPPED)
# Of everything a map holds, a kit asks only which weapons it can charge.
field_names("Kit", items=("charged", None, frozenset))


def _kind(build: str, fight: bool, **usual: Any) -> type:
    """`encounter.Plan` as the two classes a test makes one with."""

    class Kind(type):
        def __instancecheck__(cls, plan: Any) -> bool:
            return hasattr(plan, "target") and (plan.target is not None) == fight

        def __call__(cls, *args: Any, **kwargs: Any) -> Any:
            return getattr(of("costing.encounter"), build)(*args, **{**dict(list(usual.items())[len(args) - 2 :]), **kwargs})

    return Kind(build, (), {})


@adapts("costing.encounter")
def _encounter(module: Any) -> None:
    module.FightPlan = _kind("fight", True, count=1.0, points=0.0)
    module.PuzzlePlan = _kind("puzzle", False, points=0.0)
    build = module.build
    module.build = lambda name, plans, kill_seconds, mechanics=None, attackers=1.0: build(
        name, plans, kill_seconds, mechanics or {}, attackers
    )
    module.Objective.for_unique = staticmethod(module.for_unique)


def _scripts_by_name(module: Any) -> None:
    module.SCRIPTS = {script.name: script for script in module.scripts()}


for _boss in ("moons", "royal_titans", "vetion"):
    adapts(f"costing.{_boss}")(_scripts_by_name)


@adapts("costing.raids")
def _raids(module: Any) -> None:
    by_raid = module.by_raid
    module.by_raid = lambda *overrides: dict(by_raid(*overrides))


@adapts("costing.instanced")
def _instanced(module: Any) -> None:
    module.RUN_ONLY_PLACES = frozenset(module.RUN_ONLY_PLACES)


class _Index:
    """`dps_bridge.Index`, read as the mapping the library's own index is."""

    def __init__(self, held: Any) -> None:
        self.held = held

    @property
    def _native_held(self) -> Any:
        return self.held._native_held

    @cached_property
    def _targets(self) -> dict[str, Any]:
        return {_key(target): target for target in self.held.all}

    def get(self, name: str) -> Any:
        return self._targets.get(name)

    def __contains__(self, name: str) -> bool:
        return name in self._targets

    def __iter__(self) -> Iterator[str]:
        return iter(self._targets)

    def __len__(self) -> int:
        return len(self._targets)


def _key(target: Any) -> str:
    return str(target.identity)


def _set(names: Iterable[str]) -> frozenset[str]:
    return frozenset(names)


@adapts("costing.combat_xp")
def _combat_xp(module: Any) -> None:
    """The monsters' stats and the spells are the `Heuristics`' own here, not beside it."""
    best_target, combat_rates = module.best_target, module.combat_rates

    def rated(
        derived: Any, heuristics: Any, stats: Any, spells: Any, levels: Any, *, by_style: Any = None,
        caps: Any = None, chunk_info: Any = None,
    ) -> tuple[Any, Any]:
        held = dataclasses.replace(heuristics, monster_stats=stats, spells=spells)
        found = combat_rates(derived, held, levels, by_style or {}, caps or {}, chunk_info or ChunkInfo({}))
        return found.rates, found.damages

    module.combat_rates = rated
    module.best_target = lambda derived, heuristics, stats, caps=None, chunk_info=None: best_target(
        derived, dataclasses.replace(heuristics, monster_stats=stats), caps or {}, chunk_info or ChunkInfo({})
    )


def _skip_without_the_calculator(module: Any) -> None:
    """A test that reaches for what a build without `osrs-dps` does not hold is skipped."""
    find = module.__getattr__

    def absent(*_args: Any, **_kwargs: Any) -> Any:
        pytest.skip("this build has no combat calculator in it", allow_module_level=True)

    def look(name: str) -> Any:
        try:
            return find(name)
        except AttributeError:
            if name.startswith("__"):
                raise
            return absent()

    module.load_monster_index = absent
    module.__getattr__ = look


@adapts("costing.dps_bridge")
def _dps_bridge(module: Any) -> None:
    module.DpsUnavailableError = _reflected.DpsUnavailableError
    module.DPS_AVAILABLE = module.AVAILABLE
    if not module.AVAILABLE:
        _skip_without_the_calculator(module)
        return
    module.DpsCoverage = module.Coverage
    raw = dict(vars(module))
    library: list[_Index] = []

    def load_monster_index() -> _Index:
        if not library:
            library.append(_Index(raw["load_index"]()))
        return library[0]

    def index_of(index: Any) -> Any:
        """The engine's own, or one built from what a test lists."""
        if index is None:
            return load_monster_index()
        if hasattr(index, "_native_held"):
            return index
        return raw["Index"](named((key, index.get(key)) for key in index))

    def named(pairs: Iterable[tuple[str, Any]]) -> list[Any]:
        """Targets answering to the key each was given under."""
        return [t if _key(t) == key else dataclasses.replace(t, name=key) for key, t in pairs]

    def armoury(loadouts: Mapping[str, Any]) -> Any:
        return raw["Armoury"](plain=list(loadouts.items()))

    def kitted(info: Any, picks: Any, levels: Any, kit: Any) -> tuple[Any, Any]:
        kit = raw["Kit"]() if kit is None else kit
        return raw["Armoury"](plain=raw["build_loadouts"](info, picks, levels, kit)), kit

    def lists(slayer: Iterable[str], bosses: Iterable[str]) -> Any:
        return raw["Lists"](slayer=_set(slayer), bosses=_set(bosses))

    def build_loadouts(chunk_info: Any, picks: Any, levels: Any, kit: Any = None) -> dict[str, Any]:
        return dict(kitted(chunk_info, picks, levels, kit)[0].plain)

    def candidate_targets(index: Any, name: str, versions_by_name: Any = None) -> tuple[Any, ...]:
        among = index.held if isinstance(index, _Index) else index_of(index)
        return tuple((_key(t), t) for t in among.candidates(name))

    def kills_by_style(loadouts: Any, name: str, candidates: Any, *, prefer: str = "ttk", **how: Any) -> dict[str, Any]:
        fight = raw["Fight"](prefer_damage=prefer == "damage", **how)
        return dict(raw["kills_by_style"](armoury(loadouts), name, named(candidates), fight))

    def best_kill(loadouts: Any, name: str, candidates: Any, *, index: Any = None, **how: Any) -> Any:
        targets = named(candidates)
        among = raw["Index"](targets) if index is None else index_of(index)
        return raw["best_kill"](armoury(loadouts), name, targets, among, raw["Fight"](**how))

    def scripted_kill(script: Any, loadouts: Any, candidates: Any, *, index: Any = None, **how: Any) -> Any:
        among = raw["Index"](named(candidates)) if index is None else index_of(index)
        return raw["scripted_kill"](script, armoury(loadouts), among, raw["Fight"](**how))

    def price_monsters(
        chunk_info: Any, picks: Any, levels: Any, monsters: Any, *, index: Any = None, overhead: Any = None,
        slayer_monsters: Any = (), boss_monsters: Any = (), kit: Any = None,
    ) -> Any:
        ready, kit = kitted(chunk_info, picks, levels, kit)
        return raw["price_monsters"](
            ready, index_of(index), kit, list(monsters), lists(slayer_monsters, boss_monsters), overhead
        )

    def price_slayer_tasks(
        chunk_info: Any, picks: Any, levels: Any, *, heuristics: Any, reachable_masters: Any, index: Any = None,
        kit: Any = None, boss_monsters: Any = (), reachable_monsters: Any = (),
    ) -> Any:
        ready, kit = kitted(chunk_info, picks, levels, kit)
        return raw["price_slayer_tasks"](
            ready, index_of(index), kit, chunk_info, heuristics, _set(reachable_masters), lists((), boss_monsters),
            _set(reachable_monsters),
        )

    def laid(call: str) -> Callable[..., Any]:
        """The engine lays rates onto the heuristics it is given; a test wants the result."""

        def lay(heuristics: Any, rates: Any, *, pinned: Any = None) -> Any:
            onto = dataclasses.replace(heuristics)
            raw[call](onto, rates, pinned or type(rates)())
            return onto

        return lay

    def combat_curve_raw(
        chunk_info: Any, picks: Any, levels: Any, monster: str, style: str, skill: str, *, index: Any = None,
        kit: Any = None, slayer_monsters: Any = (), boss_monsters: Any = (), spread: Any = None,
    ) -> Any:
        return raw["combat_curve_raw"](
            chunk_info, picks, levels, kit or raw["Kit"](), index_of(index), monster, style, skill,
            lists(slayer_monsters, boss_monsters), spread,
        )

    def combat_curve(*args: Any, caps: Any = None, multiplier: float = 1.0, **kwargs: Any) -> Any:
        return raw["curve_applied"](combat_curve_raw(*args, **kwargs), (caps or {}).get(args[3]), multiplier)

    def enrich_incremental(
        heuristics: Any, chunk_info: Any, derived: Any, levels: Any, *, previous: Any = None, index: Any = None,
        pinned_monsters: Any = (), pinned_slayer: Any = None,
    ) -> tuple[Any, Any, Any]:
        onto = dataclasses.replace(heuristics)
        session = raw["Session"](chunk_info, derived, levels, index_of(index), previous)
        coverage = session.enrich(onto, _set(pinned_monsters), pinned_slayer or {})
        return onto, coverage, session.fights

    def kill_in(raid: Any, *what: str) -> Callable[..., Any]:
        """The lookup a raid's model is handed: `what` of each target's kill."""

        def ready(chunk_info: Any, picks: Any, levels: Any, *, index: Any = None, kit: Any = None) -> Any:
            armed, kit = kitted(chunk_info, picks, levels, kit)
            among = index_of(index)

            def at(setting: Any) -> Callable[[str], Any]:
                inputs = None if raid is None else raid(setting)

                def lookup(name: str) -> Any:
                    kill = raw["instanced_kill"](armed, among, kit, inputs, name)
                    if kill is None:
                        return None
                    found = tuple(getattr(kill, field) for field in what)
                    return found[0] if len(found) == 1 else found

                return lookup

            return at

        return ready

    def theatre_kill_seconds(*args: Any, party_size: int = 3, **kwargs: Any) -> Any:
        return kill_in(raw["theatre_raid"], "ttk")(*args, **kwargs)(party_size)

    def plain_kill_seconds(*args: Any, **kwargs: Any) -> Any:
        return kill_in(None, "ttk")(*args, **kwargs)(None)

    module.Session = lambda info, derived, levels, index, previous=None: raw["Session"](
        info, derived, levels, index_of(index), previous
    )
    module.Coverage.as_dict = lambda self: of("costing.as_dict").as_dict(self, None)
    module.load_monster_index = load_monster_index
    module.build_loadouts = build_loadouts
    module.candidate_targets = candidate_targets
    module.kills_by_style = kills_by_style
    module.best_kill = best_kill
    module.scripted_kill = scripted_kill
    module.price_monsters = price_monsters
    module.price_slayer_tasks = price_slayer_tasks
    module.with_monster_rates = laid("with_monster_rates")
    module.with_slayer_rates = laid("with_slayer_rates")
    module.combat_curve_raw = combat_curve_raw
    module.combat_curve = combat_curve
    module.enrich_incremental = enrich_incremental
    module.enrich = lambda *args, **kwargs: enrich_incremental(*args, **kwargs)[:2]
    module.theatre_kill_seconds = theatre_kill_seconds
    module.chambers_kill_seconds_for = kill_in(raw["chambers_raid"], "ttk")
    module.tombs_stats_for = kill_in(raw["tombs_raid"], "ttk", "hitpoints")
    module.tzhaar_kill_seconds = module.colosseum_kill_seconds = plain_kill_seconds
