"""Where a test's spelling and the engine's differ, and nothing more.

**An entry here may rename, reorder or gather arguments; it may never compute.**
Anything that works an answer out belongs in the engine, or the test that calls
it is testing this file.
"""

from __future__ import annotations

import dataclasses
import functools
import importlib
from functools import cached_property
from types import ModuleType
from typing import Any, Callable

import engine._reflected as _reflected
from engine.spelling import MOVED

ADAPT: dict[str, Callable[[ModuleType], None]] = {}


def _adapts(name: str) -> Callable[[Callable[[ModuleType], None]], Callable[[ModuleType], None]]:
    def keep(call: Callable[[ModuleType], None]) -> Callable[[ModuleType], None]:
        ADAPT[name] = call
        return call

    return keep


def of(name: str) -> Any:
    """Another engine module, by the name a test would import."""
    return importlib.import_module("engine." + name)


def resolver(module: ModuleType, inner: str) -> Callable[[str], Any]:
    """`module.__getattr__`: a name the engine spells or files differently.

    `_helper` is `helper`, since an anonymous namespace says it already, and a
    table built on first use is a function there: `SCRIPT` is `script()`.
    """

    def find(name: str) -> Any:
        if name.startswith("__"):
            raise AttributeError(name)
        held = vars(module)
        if path := MOVED.get(f"{inner}.{name}"):
            package, _, other = path.removesuffix("()").rpartition(".")
            found = getattr(of(package), other)
            return found() if path.endswith("()") else found
        plain = name.lstrip("_")
        if plain in held:
            return held[plain]
        if plain.isupper() and callable(held.get(plain.lower())):
            return held[plain.lower()]()
        raise AttributeError(f"engine.{inner} has no {name}")

    return find


class ChunkInfo:
    """An export as a test writes one: the dict, and the engine's reading of it.

    The dict is kept so that a test may look back at what it wrote; every
    engine function is handed the compiled one.
    """

    def __init__(self, data: Any) -> None:
        self.data = data

    @cached_property
    def _compiled(self) -> Any:
        return _reflected.chunk_info(self.data)

    @property
    def _native_held(self) -> Any:
        return self._compiled._native_held

    @property
    def challenges(self) -> Any:
        return self.data.get("challenges", {})

    def __getattr__(self, name: str) -> Any:
        if name.startswith("_"):
            raise AttributeError(name)
        return getattr(self._compiled, name)


# A parameter of the tests' and what the engine calls it.
SAME = {
    "chunk_info": ("info",),
    "challenges": ("info",),
    "reachable_sections": ("reachable",),
    "source_index": ("index",),
    "material_seconds": ("collect",),
    "input_seconds": ("collect",),
    "chunk_id": ("chunk",),
    "opt_out_sections": ("opt_out",),
    "opt_out_sections_water": ("opt_out_water",),
    "unresolved_sections_open": ("unresolved_open",),
    "task_name": ("task", "name"),
    "value": ("text",),
    "level": ("skill_level", "sailing", "mining", "fishing"),
    "fishing_level": ("fishing",),
    "firemaking_level": ("firemaking",),
    "woodcutting_level": ("woodcutting",),
    "strength_level": ("strength",),
    "bucket_rows": ("rows",),
    "costs": ("spell_costs",),
}
# The engine takes a struct where the tests pass keywords: which one, and as what.
GATHERED = {
    "derive.challenges.calc_challenges": ("in", "derive.challenges.ChallengeInputs"),
    "derive.sources.gather_chunks_info": ("in", "derive.sources.GatherInputs"),
    "derive.bis.compute_bis": ("in", "derive.bis.BisInputs"),
    "derive.active_tasks.classify_tasks": ("in", "derive.active_tasks.ClassifyInputs"),
    "derive.sections.unlocked_sections": ("options", "derive.sections.SectionOptions"),
}


def _field(mine: str, known: set[str]) -> str:
    return next((name for name in (mine, *SAME.get(mine, ())) if name in known), mine)


def respell(call: Any, spelt: str, gathered: tuple[str, str] | None) -> Any:
    """`call`, taking its arguments in the order and by the names `spelt` gives."""
    names = spelt.split()

    @functools.wraps(call)
    def run(*args: Any, **kwargs: Any) -> Any:
        given = dict(zip(names, args, strict=False)) | kwargs
        if len(args) > len(names) or not given.keys() <= set(names):
            return call(*args, **kwargs)  # already the engine's own spelling
        for wanted in call.names:
            left = dict(given)
            out: dict[str, Any] = {}
            for name in wanted:
                for mine in names:
                    if mine in left and (mine == name or name in SAME.get(mine, ())):
                        value = left.pop(mine)
                        if mine == "challenges" and not hasattr(value, "_native_held"):
                            value = ChunkInfo({"challenges": value})
                        out[name] = value
                        break
            if gathered is not None:
                name, path = gathered
                package, _, record = path.rpartition(".")
                fields = getattr(of(package), record)
                known = set(fields.__dataclass_fields__)
                left |= {k: out.pop(k) for k in list(out) if k in known and k not in wanted}
                out[name] = fields(**{_field(k, known): v for k, v in left.items() if v is not None})
                left = {}
            if not left:
                ordered = [out.get(name) for name in wanted]
                while ordered and wanted[len(ordered) - 1] not in out:
                    ordered.pop()
                return call(*ordered)
        raise TypeError(f"{call.__name__}: no parameter of the engine's for {sorted(left)}; it takes {call.names}")

    return run


def _by_name(rows: Any) -> dict[str, Any]:
    return {row.category: row for row in rows}


# `{class: {what a test calls a field: the engine's name, or (name, reading, writing)}}`
_reflected.ALIASES.update(
    {
        # Which categories were refused: the engine throws instead, so there is nothing to carry.
        "ChallengeResult": {"unsupported": (None, None, None)},
        "MapState": {"chunk_info": ("info", lambda held: ChunkInfo(held.data), None)},
        "Derived": {
            "reachable_sections": "reachable",
            "expanded_chunks": "expanded",
            "source_index": "index",
            "task_classification": ("tasks", lambda held: TaskClassification(held), lambda view: view.skills),
            "other_tasks": ("other", lambda held: OtherTasks(_by_name(held)), lambda view: list(view.categories.values())),
        },
    }
)


@dataclasses.dataclass(frozen=True)
class TaskClassification:
    """`OMap<SkillTasks>`, under the attribute the tests reach it by."""

    skills: dict[str, Any] = dataclasses.field(default_factory=dict)


@dataclasses.dataclass(frozen=True)
class OtherTasks:
    """`std::vector<CategoryTasks>`, likewise."""

    categories: dict[str, Any] = dataclasses.field(default_factory=dict)


@_adapts("model.chunkinfo")
def _chunkinfo(module: Any) -> None:
    module.ChunkInfo = ChunkInfo


@_adapts("derive.active_tasks")
def _active_tasks(module: Any) -> None:
    module.TaskClassification = TaskClassification
    module.SkillClassification = module.SkillTasks
    classify = module.classify_tasks
    module.classify_tasks = lambda *args, **kwargs: TaskClassification(classify(*args, **kwargs))


@_adapts("derive.other_tasks")
def _other_tasks(module: Any) -> None:
    module.OtherTasks = OtherTasks
    classify = module.classify_other_tasks
    module.classify_other_tasks = lambda *args, **kwargs: OtherTasks(_by_name(classify(*args, **kwargs)))


@_adapts("derive.pipeline")
def _pipeline(module: Any) -> None:
    module.ConvergenceError = _reflected.ConvergenceError
    derive, load = module.derive, module.load_map_state

    def derived(state: Any, unlocked: Any, *, carry_areas: Any = None, carry_valid: Any = None) -> Any:
        return derive(state=state, unlocked=unlocked, carry=module.Carry(areas=carry_areas, valid=carry_valid))

    def loaded(payload: Any, chunk_info: Any, tasks_map: Any = None) -> Any:
        found = load(payload, chunk_info, tasks_map)
        return found.state, found.unlocked

    module.derive, module.load_map_state = derived, loaded


@_adapts("derive.injected")
def _injected(module: Any) -> None:
    inputs = module.SynthesisInputs

    def gathered(items: Any, *, monsters: Any = None, drop_rates: Any = None, drop_quantities: Any = None, **rest: Any) -> Any:
        index = of("derive.sources").SourceIndex(
            items=items, monsters=monsters or {}, drop_rates=drop_rates or {}, drop_quantities=drop_quantities or {}
        )
        return inputs(items=items, index=index, **rest)

    module.SynthesisInputs = gathered


@_adapts("derive.boosts")
def _boosts(module: Any) -> None:
    def spelt(call: Any) -> Any:
        def run(
            skill: str, name: str, challenge: Any, level: float, *, rules: Any, chunk_info: Any, items: Any, source_index: Any
        ) -> Any:
            filed = ChunkInfo({**chunk_info.data, "challenges": {skill: {name: challenge}}})
            return call(module.Context(filed, rules, items, source_index), skill, _defined(filed, skill, name), level)

        return run

    for name in ("best_boost", "real_level", "completed_ceiling"):
        setattr(module, name, spelt(vars(module)[name]))


def _defined(info: Any, skill: str, name: str) -> Any:
    """The compiled `Challenge` the engine's functions take."""
    return info.challenge(skill, name)


@_adapts("remote.recipes")
def _recipes(module: Any) -> None:
    rows = of("costing.item_walk")
    module.Recipe, module.Material = rows.RecipeRow, rows.RecipeMaterial


@_adapts("remote.api")
def _api(module: Any) -> None:
    module.FetchError = _reflected.FetchError


@_adapts("store.cache")
def _cache(module: Any) -> None:
    module.CacheMissError = _reflected.CacheMissError
    for name, held in list(vars(module).items()):
        if name.endswith("_BLOB"):
            setattr(module, f"{name}_NAME", held)


@_adapts("runs.simulate")
def _simulate(module: Any) -> None:
    module.CarryDivergedError = _reflected.CarryDivergedError
