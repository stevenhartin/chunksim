"""`costing/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

import dataclasses
import functools
from types import SimpleNamespace
from typing import Any

import engine._reflected as _reflected
from engine.views import ChunkInfo, adapts, of


@adapts("costing.gathering")
def _gathering(module: Any) -> None:
    node, join_keys, best_tool, units_worked = module.Node, module.join_keys, module.best_tool, module.units_worked

    def rate_at(
        tables: Any, families: Any, profile: Any, task: str, skill: str, challenge: Any, level: int, *, tool: str = ""
    ) -> Any:
        return node(tables, families, profile, task, skill, challenge).rate_at(level, tool or None)

    def refusal(tables: Any, profile: Any, families: Any, challenge: Any, skill: str, task: str) -> str:
        return node(tables, families, profile, task, skill, challenge).refusal or ""

    def keys_of(challenge: Any, families: Any, fields: Any, skill: str, task: str = "") -> tuple[str, ...]:
        assert fields == module.NAME_FIELDS, "the engine reads one list of fields"
        return tuple(key.text for key in join_keys(challenge, families, skill, task))

    module.apply = merged(lambda training, priced, pinned=(), held=module.apply: held(training, priced, set(pinned)))
    module.rate_at, module.refusal, module._join_keys = rate_at, refusal, keys_of
    module.best_tool = lambda info, family, level, held: best_tool(info, family, level, module.lowered(dict.fromkeys(held, {}))) or ""
    module.units_worked = lambda tables, profile, skill, kind, node, level: units_worked(
        tables, profile, skill, kind, node.lower(), level
    )


# What was compiled for a test, kept as long as the run: a `Challenge` points into its export.
_COMPILED: list[Any] = []


def compiled(challenge: Any, task: str = "Make a thing", skill: str = "Crafting") -> Any:
    """The engine's `Challenge` for one a test wrote as upstream's dict."""
    info = ChunkInfo({"challenges": {skill: {task: challenge}}})
    _COMPILED.append(info)
    return info.challenge(skill, task)


def merged(call: Any) -> Any:
    """A function that writes into its first argument, as one returning what it made of a copy."""

    def run(training: Any, *rest: Any, **named: Any) -> Any:
        out = {task: dict(skills) for task, skills in training.items()}
        call(out, *rest, **named)
        return out

    return run


@adapts("costing.recipe_rates")
def _recipe_rates(module: Any) -> None:
    held = dict(vars(module))
    strip_task_markup, words = of("derive.task_names").strip_task_markup, held["words"]

    def join_keys(challenge: Any, task: str, skill: str = "") -> Any:
        return held["join_keys"](compiled(challenge, task), skill)

    def variant_candidates(task: str, recipes: Any, siblings: Any) -> Any:
        return held["variant_candidates"](compiled({}, task), recipes, [compiled({}, other) for other in siblings])

    def material_candidates(challenge: Any, recipes: Any, others: Any) -> Any:
        return held["material_candidates"](compiled(challenge), recipes, [compiled(other) for other in others])

    def joined(task: str, challenge: Any, by_output: Any, siblings: Any, cuts: Any) -> Any:
        return held["joined"](compiled(challenge, task), join_keys(challenge, task), by_output, siblings, cuts)

    def action_seconds(*args: Any) -> Any:
        found = held["action_seconds"](*args)
        return None if found is None else found[0]

    def computed_rates(info: Any, valid: Any, recipes: Any, price: Any, aliases: Any = None) -> Any:
        rates, coverage = module.RecipeBook(info, recipes, aliases or {}).computed_rates(valid, price)
        return {(rate.task, rate.skill): rate for rate in rates}, coverage

    def recipe_for_task(info: Any, valid: Any, recipes: Any, task: str, skill: str, price: Any, aliases: Any = None) -> Any:
        return module.RecipeBook(info, recipes, aliases or {}).recipe_for_task(valid, task, skill, price)

    def challenge_experience(info: Any, recipes: Any, aliases: Any = None, valid: Any = None) -> Any:
        return module.RecipeBook(info, recipes, aliases or {}).challenge_experience(valid or {})

    module.join_keys, module._joined = join_keys, joined
    module.variant_candidates, module.material_candidates = variant_candidates, material_candidates
    module.names_material = lambda recipe, challenge: held["names_material"](recipe, compiled(challenge))
    module.names_variant = lambda variant, task: held["names_variant"](words(variant), words(strip_task_markup(task)))
    module.stocks = lambda challenge: held["stocks"](compiled(challenge))
    module.ticks_for = lambda recipe, stated=None: held["ticks_for"](recipe, stated or {})
    module.action_seconds = action_seconds
    module.computed_rates, module.recipe_for_task = computed_rates, recipe_for_task
    module.challenge_experience = challenge_experience
    module.apply = merged(lambda training, computed, pinned=(): held["apply"](training, list(computed.values()), set(pinned)))
    module.refuse_dropped = merged(
        lambda training, dropped, pinned=(): held["refuse_dropped"](training, dict.fromkeys(dropped, ""), set(pinned))
    )


@adapts("costing.spells")
def _spells(module: Any) -> None:
    held = dict(vars(module))
    any_cast = of("costing.heuristics").MaterialCost(1.0, {}, "Utility", 1.0)

    def cast(challenge: Any, cost: Any, price: Any, rewards: Any) -> Any:
        return held["rate_for"](compiled(challenge), cost, price, set(rewards))

    def timed(costs: Any) -> Any:
        out = dict(costs)
        held["timed"](out)
        return out

    def computed_rates(info: Any, valid: Any, costs: Any, price: Any, dropped: Any = None) -> Any:
        return held["computed_rates"](info, valid, costs, price, {} if dropped is None else dropped)

    module.castable = lambda costs: {task: cost for task, cost in costs.items() if held["castable"](cost)}
    module.rate_for = lambda challenge, cost, price, rewards=(): cast(challenge, cost, price, rewards).rate or None
    module.unroutable = lambda challenge, price, rewards=(): cast(challenge, any_cast, price, rewards).missing or ""
    module.with_sacks = lambda costs, challenges: held["with_sacks"](costs, ChunkInfo({"challenges": {"Magic": challenges}}))
    module.timed, module.computed_rates = timed, computed_rates
    module.apply = merged(lambda training, computed, pinned=(): held["apply"](training, computed, set(pinned)))
    module.refuse_untabled = merged(
        lambda training, costs, tabled, pinned=(): held["refuse_untabled"](training, costs, set(tabled), set(pinned))
    )


@adapts("costing.levels")
def _levels(module: Any) -> None:
    resolve = module.resolve_levels
    module.resolve_levels = lambda state, overrides=None, linked_experience=None, set_experience=None: resolve(
        state, overrides or {}, linked_experience or {}, set_experience or {}
    )


@adapts("costing.farming")
def _farming(module: Any) -> None:
    held = dict(vars(module))

    def rates(schedule: Any) -> Any:
        return held["harvests_per_day"]({}) if schedule is None else schedule

    def of_farming(challenges: Any) -> Any:
        return ChunkInfo({"challenges": {"Farming": challenges}})

    module.crop_for = lambda task, crops: held["crop_for"](task, held["by_name_of"](crops))
    module.patch_key = lambda challenge: held["patch_key"](compiled(challenge))
    module.harvest_yields = lambda challenges, valid: held["harvest_yields"](of_farming(challenges), {"Farming": valid})
    module.plan_for = lambda crops, level, harvests_per_day=None: held["plan_for"](crops, level, rates(harvests_per_day))
    module.refused = lambda valid, crops, challenges=None, harvests_per_day=None: held["refused"](
        valid, crops, of_farming(challenges or {}), rates(harvests_per_day)
    )


@adapts("costing.inputs")
def _inputs(module: Any) -> None:
    held = dict(vars(module))

    def load_heuristics(info: Any, root: Any = None, reference: Any = None) -> Any:
        blobs = held["load_reference"](root) if reference is None else reference
        return held["load_heuristics"](info, blobs), blobs.scraped_found

    def estimate_answer(state: Any, derived: Any, root: Any = None, map_id: Any = None) -> Any:
        """What a map's estimate is asked for by, as both programs ask it."""
        blobs = held["load_reference"](root, map_id)
        reference = of("costing.estimate").Reference(state.chunk_info, blobs, of("costing.dps_bridge").AVAILABLE)
        priced = held["priced_heuristics"](reference, state, derived)
        levels = held["effective_levels"](state, blobs)
        result = of("costing.estimate").price(reference, state, derived, priced.heuristics, levels)
        return SimpleNamespace(result=result, priced=priced, levels=levels, blobs=blobs, reference=reference)

    module.load_heuristics, module.estimate_answer = load_heuristics, estimate_answer


def reference_of(info: Any, recipes: Any = None, aliases: Any = None) -> Any:
    """The engine's `Reference` over an export and the recipes a test wrote, with no fights in it."""
    blobs = of("costing.inputs").ReferenceBlobs(recipes=recipes or {}, aliases=aliases or {})
    return of("costing.estimate").Reference(info, blobs, False)


@adapts("costing.training")
def _training(module: Any) -> None:
    steps = of("costing.drilldown")

    def trace_option(
        state: Any, derived: Any, world: Any, heuristics: Any, skill: str, task: str, *, recipes: Any = None
    ) -> Any:
        return steps.method_materials(reference_of(state.info, recipes), state, derived, heuristics, skill, task)

    def rate_material_tree(root: Any, option: Any) -> Any:
        out = dataclasses.replace(root)
        steps.rate_material_tree(out, option)
        return out

    module.MaterialNode, module.trace_option, module.rate_material_tree = steps.MaterialStep, trace_option, rate_material_tree


@dataclasses.dataclass(frozen=True)
class Priced:
    """The engine's `Priced`, its sentence written out and its inputs kept where they were traced."""

    hours: float
    detail: str
    source: str
    knobs: tuple[str, ...]
    experience: tuple[tuple[str, float], ...]
    children: tuple[Priced, ...]
    label: str


def _read(found: Any, label: str = "") -> Priced | None:
    if found is None:
        return None
    children = tuple(_read(child, name) for child, name in found.inputs) if found.traced else ()
    return Priced(found.hours, found.text, found.source, found.knobs, found.experience, children, label)  # type: ignore[arg-type]


@dataclasses.dataclass(frozen=True)
class Walk:
    """What a test builds an `ItemWalk` over, laid out as `WalkInputs` when it is first asked."""

    chunk_info: Any
    world: Any
    heuristics: Any
    by_lower: Any
    reachable_items: Any = ()
    unlocked_chunks: Any = ()
    reachable_sections: Any = dataclasses.field(default_factory=dict)
    available: Any = ()
    recipes: Any = dataclasses.field(default_factory=dict)

    @functools.cached_property
    def inputs(self) -> Any:
        estimate = of("costing.estimate")
        inputs = of("costing.item_walk").WalkInputs(
            world=estimate.world_of(self.chunk_info, self.world),
            by_lower=self.by_lower,
            reachable_lower={item.lower(): True for item in self.reachable_items},
            unlocked_chunks=dict.fromkeys(self.unlocked_chunks, True),
            reachable_sections=self.reachable_sections,
            available=dict.fromkeys(self.available, True),
            recipes=self.recipes,
        )
        estimate.lay_rates(inputs, self.heuristics)
        return inputs

    @functools.cached_property
    def memo(self) -> Any:
        return of("costing.item_walk").make_memo()

    @functools.cached_property
    def engine(self) -> Any:
        return of("costing.item_walk").ItemWalk(self.inputs, self.memo)

    @property
    def settled(self) -> dict[tuple[Any, ...], Priced | None]:
        return {tuple(state.key): _read(state.settled) for state in self.memo.states if state.is_settled}


@adapts("costing.estimate")
def _estimate(module: Any) -> None:
    price, walked = module.estimate, module.material_seconds

    def estimate(
        state: Any, derived: Any, world: Any, heuristics: Any, level_overrides: Any = None, recipes: Any = None
    ) -> Any:
        return price(reference_of(state.chunk_info, recipes), state, derived, heuristics, level_overrides or {})

    def material_seconds(
        state: Any, derived: Any, world: Any, heuristics: Any, *, recipes: Any = None, material_aliases: Any = None
    ) -> Any:
        reference = reference_of(state.chunk_info, recipes)
        return walked(reference, state, derived, heuristics, {}, {}, True, material_aliases or {})

    def item_hours(walk: Walk, item: str, quantity: float = 1.0, *, amortise: bool = False, trace: bool = False) -> Any:
        return _read(walk.engine.hours(item, quantity, amortise, trace))

    def item_routes(walk: Walk, item: str) -> Any:
        return tuple(dataclasses.replace(row, priced=_read(row.priced)) for row in walk.engine.routes(item))

    def priced_candidate(walk: Walk, item: str, route: str, provider: str) -> Any:
        found = walk.engine.candidate(item, route, provider)
        return None if found is None else of("costing.drilldown").step_of(found, item, 1.0)

    module._Walk, module.price = Walk, price
    module.estimate, module.material_seconds = estimate, material_seconds
    module._item_hours, module.item_routes, module.priced_candidate = item_hours, item_routes, priced_candidate
    module._pack_units = lambda challenge: of("costing.item_walk").pack_units(compiled(challenge))
    totals = module.EstimateResult.buckets
    module.EstimateResult.buckets = property(lambda result: dict(totals.__get__(result)))


@adapts("costing.slayer")
def _slayer(module: Any) -> None:
    module.SheetFormatError = _reflected.SheetFormatError
    held = dict(vars(module))
    config = of("remote.config")

    def names(reachable: Any) -> dict[str, Any]:
        return {name: {} for name in reachable}

    def master_rates(
        info: Any, heuristics: Any, *, reachable_masters: Any, reachable_monsters: Any, valid: Any, levels: Any,
        unlocked: Any = None, reachable_sections: Any = None, combat_level: int = 126,
    ) -> Any:
        return held["master_rates"](
            info,
            heuristics,
            module.RateInputs(
                reachable_monsters=names(reachable_monsters), valid=valid, levels=levels, unlocked=unlocked or {},
                reachable_sections=reachable_sections or {}, reachable_masters=names(reachable_masters),
                combat_level=combat_level,
            ),
        )

    def of_slayer(challenges: Any) -> Any:
        return ChunkInfo({"challenges": {"Slayer": challenges}})

    module.master_rates = master_rates
    module.best_modelled_candidate = lambda info, heuristics, task, reachable: held["best_modelled_candidate"](
        info, heuristics, task, names(reachable)
    )
    module.task_kills_per_hour = lambda info, heuristics, task, reachable, scraped: held["task_kills_per_hour"](
        held["task_monsters"](info, task), heuristics, names(reachable), scraped
    )
    module.methods = lambda rates, challenges, valid: held["methods"](rates, of_slayer(challenges), valid)
    module.master_tasks = lambda challenges: {
        master: task.name for master, task in held["master_tasks"](of_slayer(challenges)).items()
    }
    module.parse_mob_data = lambda csv: dict(config.parse_mob_data(csv))
    module.parse_task_lengths = lambda csv: {master: dict(rows) for master, rows in config.parse_task_lengths(csv)}


@adapts("costing.heuristics")
def _heuristics(module: Any) -> None:
    config, pages = of("remote.config"), of("remote.pages")

    def build_config(
        info: Any, *, quest_pages: Any, mmg_pages: Any, assignments: Any, mob_data: Any, skill_tables: Any = None
    ) -> Any:
        found = pages.Findings(
            quest_pages=quest_pages,
            guides=list(mmg_pages.items()),
            assignments=assignments,
            mob_data=[(task, pages.MobRate(row.xp_per_kill, row.kills_per_hour)) for task, row in mob_data.items()],
            tables=skill_tables or {},
        )
        return config.build_config(info, found)

    module.build_config = build_config
    module.SHOP_BUNDLES = {(shop, item): n for shop, items in module.shop_bundles().items() for item, n in items.items()}
