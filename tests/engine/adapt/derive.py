"""`derive/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

import dataclasses
import functools
from typing import Any, NamedTuple

import engine._reflected as _reflected
from engine.views import ChunkInfo, adapts, field_names, of


def _by_name(rows: Any) -> dict[str, Any]:
    return {row.category: row for row in rows}


# Which categories were refused: the engine throws instead, so there is nothing to carry.
field_names("ChallengeResult", unsupported=(None, None, None))
field_names("MapState", chunk_info=("info", lambda held: ChunkInfo(held.data), None))
field_names("Neighbour", chunk_id="chunk")
field_names("UnlockDelta", chunk_id="chunk", bis_upgrades=("bis_upgrades", dict, None))
field_names("WorldIndex", boss_monsters="bosses")
_KEYED = {name: (name, dict, None) for name in ("sections", "tasks", "sources", "bis_tasks", "bis_picks", "skills")}
field_names(
    "StateDelta",
    other=("other", lambda held: {name: dict(rows) for name, rows in held}, None),
    **_KEYED,
)
field_names("SectionReport", chunk_id="chunk")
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

    def as_dict(self) -> Any:
        return of("derive.as_dict").as_dict(self.skills)


@dataclasses.dataclass(frozen=True)
class OtherTasks:
    """`std::vector<CategoryTasks>`, likewise."""

    categories: dict[str, Any] = dataclasses.field(default_factory=dict)


@adapts("derive.active_tasks")
def _active_tasks(module: Any) -> None:
    module.TaskClassification = TaskClassification
    module.SkillClassification = module.SkillTasks
    classify = module.classify_tasks

    def classified(
        valid: Any, chunk_info: Any, *, source_index: Any = None, available_items: Any = None, **rest: Any
    ) -> TaskClassification:
        index = source_index or of("derive.sources").SourceIndex()
        items = index.items if available_items is None else available_items
        rules = rest.pop("rules", None) or {}
        # Whether each skill can be trained is an answer of the derivation's: ask it, of these alone.
        alone = {
            skill: {name: given for name, given in chunk_info.challenges.get(skill, {}).items() if name in names}
            for skill, names in valid.items()
        }
        primary = of("derive.challenges").calc_challenges(
            {}, {}, index, ChunkInfo({**chunk_info.data, "challenges": alone}),
            rules=rules, passive_skill=rest["passive_skill"], backlog=rest["backlog"], forced_valid=valid,
        ).primary
        challenges = of("derive.challenges").ChallengeResult(valid=valid, available_items=items, primary=primary)
        given = module.ClassifyInputs(index=index, rules=rules, **rest)
        return TaskClassification(classify(chunk_info, challenges, given))

    module.classify_tasks = classified


@adapts("derive.bis")
def _bis(module: Any) -> None:
    listing = of("cli.listing")
    module.BisResult.as_dict = _as_dict
    module.BisResult.display_name = lambda self, name: listing.bis_name(self, name)
    module.BisResult.display_sorted = lambda self, names: listing.bis_lines(self, dict.fromkeys(names, ""))


@adapts("derive.other_tasks")
def _other_tasks(module: Any) -> None:
    module.OtherTasks = OtherTasks
    classify = module.classify_other_tasks
    module.classify_other_tasks = lambda *args, **kwargs: OtherTasks(_by_name(classify(*args, **kwargs)))
    module.CategoryTasks.completed_text = lambda self, name, challenge: of("cli.render").completed_text(
        self, name, filed("Extra", name, challenge)
    )
    group, text = module.group_of, module.task_text

    def filed(category: str, name: str, challenge: Any) -> Any:
        return _defined(ChunkInfo({"challenges": {category: {name: challenge}}}), category, name)

    module.group_of = lambda category, name, challenge: group(category, name, filed(category, name, challenge))
    module.task_text = lambda name, challenge: text(name, filed("Extra", name, challenge))


@adapts("derive.pipeline")
def _pipeline(module: Any) -> None:
    module.ConvergenceError = _reflected.ConvergenceError
    derive, load = module.derive, module.load_map_state

    def derived(
        state: Any, unlocked: Any, *, carry_areas: Any = None, carry_valid: Any = None, **rest: Any
    ) -> Any:
        return derive(state, unlocked, module.Carry(areas=carry_areas, valid=carry_valid), **rest)

    def loaded(payload: Any, chunk_info: Any, tasks_map: Any = None) -> Any:
        found = load(payload, chunk_info, tasks_map)
        return found.state, found.unlocked

    module.derive, module.load_map_state = derived, loaded


@adapts("derive.injected")
def _injected(module: Any) -> None:
    inputs = module.SynthesisInputs

    def gathered(items: Any, *, monsters: Any = None, drop_rates: Any = None, drop_quantities: Any = None, **rest: Any) -> Any:
        # Only the names are read; a test need not say where each stands.
        standing = {name: where if isinstance(where, dict) else {} for name, where in (monsters or {}).items()}
        index = of("derive.sources").SourceIndex(
            items=items, monsters=standing, drop_rates=drop_rates or {}, drop_quantities=drop_quantities or {}
        )
        return inputs(items=items, index=index, **rest)

    module.SynthesisInputs = gathered
    module.synthesised_challenges = lambda info, given, rules: module.Synthesiser(info, rules).build(given)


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


def _as_dict(held: Any) -> Any:
    return of("derive.as_dict").as_dict(held)


@adapts("derive.sources")
def _sources(module: Any) -> None:
    module.SourceIndex.as_dict = _as_dict


def _defined(info: Any, skill: str, name: str) -> Any:
    """The compiled `Challenge` the engine's functions take."""
    return info.challenge(skill, name)


class Node(NamedTuple):
    """One end of an edge, which the engine carries as two fields."""

    chunk: str
    section: str


@dataclasses.dataclass(frozen=True)
class Edge:
    source: Node
    target: Node
    ref: str
    limit: Any


def _edge(held: Any) -> Edge:
    return Edge(Node(held.chunk, held.section), Node(held.target_chunk, held.target_section), held.ref, held.limit)


class Graph:
    """A `SectionGraph`, asked by node rather than by chunk and section."""

    def __init__(self, info: Any) -> None:
        self.held = of("derive.graph").SectionGraph(info)
        self.chunk_sections = {chunk: self.sections_of(chunk) for chunk in info.sections}

    def _declared(self, node: Node) -> Any:
        return next((held for held in self.held.sections_of(node.chunk) if held.section == node.section), None)

    def sections_of(self, chunk: str) -> tuple[Node, ...]:
        return tuple(Node(chunk, held.section) for held in self.held.sections_of(chunk))

    def requirements(self, node: Node) -> tuple[Edge, ...]:
        held = self._declared(node)
        return () if held is None else tuple(_edge(each) for each in held.requirements)

    def dependents(self, node: Node) -> tuple[Edge, ...]:
        found = self.held.dependents(node.chunk, node.section)
        return tuple(self.requirements(Node(each.chunk, each.section))[each.edge] for each in found)

    @property
    def unresolved(self) -> frozenset[Node]:
        declared = [node for nodes in self.chunk_sections.values() for node in nodes]
        return frozenset(node for node in declared if self._declared(node).unresolved)

    @property
    def nodes(self) -> frozenset[Node]:
        declared = [node for nodes in self.chunk_sections.values() for node in nodes]
        return frozenset(declared) | {edge.target for node in declared for edge in self.requirements(node)}


@adapts("derive.graph")
def _graph(module: Any) -> None:
    module.Node, module.build_section_graph = Node, Graph


@adapts("derive.quest_jumps")
def _quest_jumps(module: Any) -> None:
    candidates, sections = module.quest_jump_candidates, module.quest_jump_sections
    jump = module.QuestJump

    def offered(unlocked: Any, reachable_sections: Any, valid: Any, jumps: Any) -> dict[str, Edge]:
        found = candidates(unlocked, reachable_sections, valid, jumps)
        return {chunk: _edge(edge) for chunk, edge in found.items()}

    def made(*, anchor: Any = None, landing_section: str | None = None, **rest: Any) -> Any:
        chunk, section = anchor or (None, None)
        return jump(anchor_chunk=chunk, anchor_section=section, landing_section=landing_section, **rest)

    module.quest_jump_candidates, module.quest_jump_sections, module.QuestJump = offered, sections, made


@adapts("derive.object_links")
def _object_links(module: Any) -> None:
    candidates = module.object_link_candidates

    def offered(unlocked: Any, chunk_info: Any, links: Any) -> dict[str, Edge]:
        return {chunk: _edge(edge) for chunk, edge in candidates(unlocked, chunk_info, links).items()}

    module.object_link_candidates = offered


@adapts("derive.neighbours")
def _neighbours(module: Any) -> None:
    def graphed(call: Any) -> Any:
        def run(state: Any, unlocked: Any, current: Any) -> Any:
            return call(state, unlocked, current, of("derive.graph").SectionGraph(state.info))

        return run

    for name in ("eligible_neighbours", "neighbour_pool"):
        setattr(module, name, graphed(vars(module)[name]))
    module.Neighbour.as_dict = _as_dict


@adapts("derive.sections")
def _sections(module: Any) -> None:
    less = module.chunk_id_less
    module.chunk_sort_key = functools.cmp_to_key(lambda a, b: -1 if less(a, b) else int(less(b, a)))
    walk, expand, options = module.unlocked_sections, module.expand_chunk_areas, module.SectionOptions

    def unlocked(
        chunk_ids: Any,
        chunk_info: Any,
        *,
        manual_areas: Any = None,
        manual_sections: Any = None,
        opt_out_sections: bool = False,
        opt_out_sections_water: bool = False,
        unresolved_sections_open: bool = True,
    ) -> Any:
        chosen = options(opt_out_sections, opt_out_sections_water, unresolved_sections_open)
        return walk(expand(chunk_ids, manual_areas), chunk_info, manual_sections, chosen)

    module.unlocked_sections = unlocked
    connections = module.area_connections
    module.ChunkSections = module.SectionReport
    module.SectionReport.as_dict = _as_dict
    module.area_connections = lambda *args: {
        area: dict.fromkeys(chunks, True) for area, chunks in connections(*args).items()
    }


@adapts("derive.search")
def _search(module: Any) -> None:
    tasks = [each for each in module.hand_sources() if each.route.startswith("task:")]
    module.SearchHit.detail = property(_as_dict)
    find = module.search

    def search(world: Any, query: str, *, types: Any = None, **scope: Any) -> Any:
        given = {name: value for name, value in scope.items() if value is not None}
        return find(world, query, module.SearchScope(types=types or [], **given))

    module.search = search
    module.HAND_TASK_SOURCES = {each.item: (each.route.removeprefix("task:"), each.name) for each in tasks}


@adapts("derive.unlock")
def _unlock(module: Any) -> None:
    delta = of("derive.delta")

    def added(before: Any, after: Any, **how: bool) -> Any:
        found = delta.diff_nested(before, after, **how)
        return {name: branch.added for name, branch in found.items() if branch.added}

    module.diff_valid_tasks = functools.partial(added, keep_values=True)
    module.diff_reachable_sections = functools.partial(added, truthy_only=True)
    module.diff_bis_picks = delta.diff_picks

    def tasks_added_by(state: Any, unlocked: Any, chunk: str) -> Any:
        derive = of("derive.pipeline").derive
        return module.delta_from(derive(state, unlocked), derive(state, {**unlocked, chunk: True}), chunk, state)

    module.tasks_added_by = tasks_added_by


@adapts("derive.delta")
def _delta(module: Any) -> None:
    module.BRANCHES = tuple(name for name in module.DELTA_BRANCHES if name != "unsupported")
    compare, names, nested, picks = module.compare, module.diff_names, module.diff_nested, module.diff_picks

    def diff_names(before: Any, after: Any, *, truthy_only: bool = False, keep_values: bool = False) -> Any:
        both = [side if isinstance(side, dict) else dict.fromkeys(side, True) for side in (before, after)]
        return names(*both, truthy_only, keep_values)

    module.diff_names = diff_names
    module.diff_nested = lambda before, after, *, truthy_only=False, keep_values=False: dict(
        nested(before, after, truthy_only, keep_values)
    )
    module.diff_picks = lambda before, after: dict(picks(before, after))

    def compared(
        before: Any, after: Any, *, unlocked: Any = ({}, {}), map_ids: Any = ("", ""), branches: Any = None
    ) -> Any:
        return compare(before, after, *unlocked, *map_ids, sorted(branches or ()))

    module.compare = compared
    counts = vars(module.StateDelta)["counts"]
    module.StateDelta.counts = lambda self: {
        name: both for name, both in counts.__get__(self) if name != "unsupported"
    }
