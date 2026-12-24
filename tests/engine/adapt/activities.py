"""`activities/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from typing import Any, Callable

from engine.views import ChunkInfo, adapts, of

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
