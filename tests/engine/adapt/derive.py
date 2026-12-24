"""`derive/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

import dataclasses
from typing import Any

import engine._reflected as _reflected
from engine.views import ChunkInfo, adapts, field_names, of


def _by_name(rows: Any) -> dict[str, Any]:
    return {row.category: row for row in rows}


# Which categories were refused: the engine throws instead, so there is nothing to carry.
field_names("ChallengeResult", unsupported=(None, None, None))
field_names("MapState", chunk_info=("info", lambda held: ChunkInfo(held.data), None))
field_names(
    "Derived",
    reachable_sections="reachable",
    expanded_chunks="expanded",
    source_index="index",
    task_classification=("tasks", lambda held: TaskClassification(held), lambda view: view.skills),
    other_tasks=("other", lambda held: OtherTasks(_by_name(held)), lambda view: list(view.categories.values())),
)


@dataclasses.dataclass(frozen=True)
class TaskClassification:
    """`OMap<SkillTasks>`, under the attribute the tests reach it by."""

    skills: dict[str, Any] = dataclasses.field(default_factory=dict)


@dataclasses.dataclass(frozen=True)
class OtherTasks:
    """`std::vector<CategoryTasks>`, likewise."""

    categories: dict[str, Any] = dataclasses.field(default_factory=dict)


@adapts("derive.active_tasks")
def _active_tasks(module: Any) -> None:
    module.TaskClassification = TaskClassification
    module.SkillClassification = module.SkillTasks
    classify = module.classify_tasks
    module.classify_tasks = lambda *args, **kwargs: TaskClassification(classify(*args, **kwargs))


@adapts("derive.other_tasks")
def _other_tasks(module: Any) -> None:
    module.OtherTasks = OtherTasks
    classify = module.classify_other_tasks
    module.classify_other_tasks = lambda *args, **kwargs: OtherTasks(_by_name(classify(*args, **kwargs)))


@adapts("derive.pipeline")
def _pipeline(module: Any) -> None:
    module.ConvergenceError = _reflected.ConvergenceError
    derive, load = module.derive, module.load_map_state

    def derived(state: Any, unlocked: Any, *, carry_areas: Any = None, carry_valid: Any = None) -> Any:
        return derive(state=state, unlocked=unlocked, carry=module.Carry(areas=carry_areas, valid=carry_valid))

    def loaded(payload: Any, chunk_info: Any, tasks_map: Any = None) -> Any:
        found = load(payload, chunk_info, tasks_map)
        return found.state, found.unlocked

    module.derive, module.load_map_state = derived, loaded


@adapts("derive.injected")
def _injected(module: Any) -> None:
    inputs = module.SynthesisInputs

    def gathered(items: Any, *, monsters: Any = None, drop_rates: Any = None, drop_quantities: Any = None, **rest: Any) -> Any:
        index = of("derive.sources").SourceIndex(
            items=items, monsters=monsters or {}, drop_rates=drop_rates or {}, drop_quantities=drop_quantities or {}
        )
        return inputs(items=items, index=index, **rest)

    module.SynthesisInputs = gathered


@adapts("derive.boosts")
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
