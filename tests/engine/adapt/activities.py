"""`activities/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

import dataclasses
from types import ModuleType
from typing import Any, Callable

import engine._reflected as _reflected
from engine.views import ChunkInfo, adapts, of


def _one_skill(skill: str) -> Callable[[Any], None]:
    """`methods(challenges, valid, ...)` where a test hands over one skill's branch of each."""

    def adapt(module: Any) -> None:
        methods = module.methods

        def run(challenges: Any, valid: Any, *rest: Any) -> Any:
            return methods(ChunkInfo({"challenges": {skill: challenges}}), {skill: valid}, *rest)

        module.methods = run

    return adapt


for _name, _skill in (("barracuda", "Sailing"), ("firemaking", "Firemaking")):
    adapts(f"costing.{_name}")(_one_skill(_skill))


@adapts("costing.gotr")
def _gotr(module: Any) -> None:
    _one_skill("Runecraft")(module)
    methods, rates = module.methods, module.rates
    module.methods = lambda challenges, valid, bands, paid: methods(challenges, valid, list(bands.items()), paid)
    module.rates = lambda runes, bands: rates(runes, list(bands.items()))


def _filling(call: Any) -> Any:
    """What the engine adds to a dict it is handed, as the dict a test expects back."""

    def run(*args: Any) -> Any:
        found: dict[str, Any] = {}
        call(*args, found)
        return found

    return run


for _name in ("chisel", "feathering", "fremennikicons", "gnomecooking", "greenman", "herblore"):

    @adapts(f"costing.{_name}")
    def _stated(module: Any) -> None:
        for name in ("stated_ticks", "cleaning_ticks"):
            if name in vars(module):
                setattr(module, name, _filling(vars(module)[name]))


def _over_challenges(call: Any) -> Any:
    """The compiled challenges the engine takes, from the bare `{task: definition}` a test writes."""

    def run(challenges: Any, *rest: Any) -> Any:
        info = ChunkInfo({"challenges": {"Any": challenges}})
        return call([info.challenge("Any", task) for task in challenges], *rest)

    return run


@adapts("costing.fishcutting")
def _fishcutting(module: Any) -> None:
    module.cut_recipes = _over_challenges(module.cut_recipes)
    module.stated_ticks = _over_challenges(_filling(module.stated_ticks))


@adapts("costing.lectern")
def _lectern(module: Any) -> None:
    module.tablet_recipes = _over_challenges(module.tablet_recipes)


@adapts("costing.disclaimed")
def _disclaimed(module: Any) -> None:
    refuse = module.refuse

    def refused(training: Any, pinned: Any = frozenset()) -> Any:
        kept = dict(training)
        refuse(kept, pinned)
        return kept

    module.refuse = refused


@adapts("costing.lightorb")
def _lightorb(module: Any) -> None:
    module.SUPERSEDED_TASKS = (module.SUPERSEDED,)


def _slayer_keys(module: Any) -> None:
    """Two chests, one way of counting keys: it is `larran`'s, and is told whose drop chance to use."""
    shared = _reflected_larran()
    drop_chance, price = module.key_drop_chance, module.price
    keys, monster_chance = shared["keys_per_hour"], shared["monster_key_chance"]

    def priced(heuristics: Any, master: Any, info: Any, reachable: Any) -> Any:
        laid = dataclasses.replace(heuristics)
        price(laid, master, info, dict.fromkeys(reachable, {}))
        return laid

    module.keys_per_hour = lambda master, info, heuristics, reachable: keys(
        master, info, heuristics, dict.fromkeys(reachable, {}), drop_chance
    )
    module.monster_key_chance = lambda info, heuristics, monster: monster_chance(info, heuristics, monster, drop_chance)
    module.requires_slayer_level = shared["requires_slayer_level"]
    module.priced = priced


def _reflected_larran() -> dict[str, Any]:
    held = ModuleType("larran")
    _reflected.FILLERS["costing.larran"](held)
    return vars(held)


adapts("costing.larran")(_slayer_keys)
adapts("costing.brimstone")(_slayer_keys)


def _sea(ocean: Any, sections: Any, **rest: Any) -> ChunkInfo:
    return ChunkInfo({"rollingChunks": {"ocean": ocean}, "sections": sections, **rest})


@adapts("costing.courier")
def _courier(module: Any) -> None:
    methods = module.methods
    module.methods = lambda valid, held, ocean, sections, blob: methods(valid, held, _sea(ocean, sections), blob)


@adapts("costing.bounty")
def _bounty(module: Any) -> None:
    methods = module.methods

    def run(valid: Any, derived_monsters: Any, chunks: Any, held: Any, ocean: Any, sections: Any,
            courier_blob: Any, bounty_blob: Any, kills_per_hour: Any) -> Any:
        rates = of("costing.heuristics")
        info = _sea(ocean, sections, chunks=chunks,
                    codeItems={"monstersPlus": {"BountyMonster[+]": list(kills_per_hour)}})
        known = rates.Heuristics(monsters={name: rates.Rate(value=rate) for name, rate in kills_per_hour.items()})
        return methods(valid, dict.fromkeys(derived_monsters, {}), held, info, courier_blob, bounty_blob, known)

    module.methods = run


# --- measured to yields -----------------------------------------------------


def _one(challenge: Any, task: str = "a task") -> Any:
    """A challenge as a test writes one, compiled: what the engine's functions take."""
    return ChunkInfo({"challenges": {"Cooking": {task: challenge}}}).challenge("Cooking", task)


def _sliced(call: Callable[..., Any], skill: str, *, valid_too: bool = True) -> Callable[..., Any]:
    """`call`, given one skill's challenges where it takes the export (and its valid tasks, every skill's)."""

    def run(challenges: Any, valid: Any, *rest: Any) -> Any:
        info = ChunkInfo({"challenges": {skill: dict(challenges)}})
        return call(info, {skill: valid} if valid_too else valid, *rest)

    return run


def _held(names: Any) -> dict[str, Any]:
    """The names a map holds, as the source table the engine asks them of."""
    return {name: {} for name in names or ()}


def _returned(call: Callable[..., Any]) -> Callable[..., Any]:
    """`call(recipes, found)`, handing back the table it fills."""

    def run(recipes: Any) -> dict[str, float]:
        found: dict[str, float] = {}
        call(recipes, found)
        return found

    return run


def _fills(name: str) -> None:
    @adapts(f"costing.{name}")
    def fill(module: Any) -> None:
        module.stated_ticks = _returned(module.stated_ticks)


for _name in ("measured", "potionsteps", "yewtree"):
    _fills(_name)


@adapts("costing.pickpocket")
def _pickpocket(module: Any) -> None:
    refuse, charted = module.refuse_uncharted, module.charted

    def refused(training: Any, curves: Any, challenges: Any, valid: Any, pinned: Any = (), why: Any = None) -> Any:
        info = ChunkInfo({"challenges": {"Thieving": challenges}})
        return refuse(training, curves, info, {"Thieving": valid}, pinned, {} if why is None else why)

    module.methods = _sliced(module.methods, "Thieving")
    module.refuse_uncharted = refused
    module.charted = lambda challenge, curves: charted(_one(challenge), curves)


@adapts("costing.production")
def _production(module: Any) -> None:
    keys = module.join_keys
    module.join_keys = lambda challenge, task: keys(_one(challenge, task))


@adapts("costing.sacredeel")
def _sacredeel(module: Any) -> None:
    methods = module.methods
    module.methods = lambda tables, challenges, valid, fishing: methods(
        tables, ChunkInfo({"challenges": {"Cooking": challenges}}), valid, fishing
    )


@adapts("costing.salvage")
def _salvage(module: Any) -> None:
    for name in ("material_seconds_per_xp", "material_xp_per_xp", "methods"):
        setattr(module, name, _sliced(vars(module)[name], "Sailing"))
    eaten = module.sorted_salvage
    module.sorted_salvage = lambda challenge: eaten(_one(challenge))


@adapts("costing.stated")
def _stated(module: Any) -> None:
    methods = module.methods

    # `chunk_info` and `available` were parameters nothing read, and the engine has neither.
    def run(chunk_info: Any, valid: Any, tables: Any = None, available: Any = None, completed_quests: Any = None) -> Any:
        return methods(valid, tables or of("costing.gathering").Tables(), completed_quests or {})

    module.methods = run


@adapts("costing.tarnished")
def _tarnished(module: Any) -> None:
    module.material_seconds_per_xp = _sliced(module.material_seconds_per_xp, "Crafting", valid_too=False)
    consumed = module.consumed
    module.consumed = lambda challenge: consumed(_one(challenge))


@adapts("costing.tempoross")
def _tempoross(module: Any) -> None:
    methods, best = module.methods, module.best_harpoon
    module.methods = lambda valid, available=None: methods(valid, _held(available))
    module.best_harpoon = lambda level, available: best(level, _held(available))


@adapts("costing.troublebrewing")
def _troublebrewing(module: Any) -> None:
    methods, chance, rate = module.methods, module.chop_chance, module.xp_per_hour
    module.methods = lambda tables, info, valid, available, level: methods(tables, info, valid, _held(available), level)
    module.chop_chance = lambda tables, info, level, available: chance(tables, info, level, _held(available))
    module.xp_per_hour = lambda tables, info, level, available: rate(tables, info, level, _held(available))


@adapts("costing.wiremachine")
def _wiremachine(module: Any) -> None:
    module.methods = _sliced(module.methods, "Thieving")


@adapts("costing.coverage")
def _coverage(module: Any) -> None:
    module.ONE_OFF, module.UNREACHABLE, module.UNCOMPLETABLE = "OneOff", "Unreachable", "Uncompletable"
