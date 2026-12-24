"""`remote/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from types import SimpleNamespace
from typing import Any

import engine._reflected as _reflected
from engine.views import adapts, of


@adapts("remote.recipes")
def _recipes(module: Any) -> None:
    rows = of("costing.item_walk")
    module.Recipe, module.Material = rows.RecipeRow, rows.RecipeMaterial


@adapts("remote.api")
def _api(module: Any) -> None:
    module.FetchError = _reflected.FetchError


@adapts("remote.wiki")
def _wiki(module: Any) -> None:
    length = module.quest_length
    module.quest_length = lambda wikitext: length(wikitext) or None  # an empty text is the engine's "none"


@adapts("remote.wikitable")
def _wikitable(module: Any) -> None:
    for name in ("table_with", "tables_with"):
        setattr(module, name, _needles(getattr(module, name)))


def _needles(call: Any) -> Any:
    return lambda text, *needles: call(text, needles)


@adapts("remote.skillcalc")
def _skillcalc(module: Any) -> None:
    # A material is a pair.
    module.Ingredient = lambda name, quantity: (name, quantity)


class GatheringTables:
    """The blob as the reader's fields: `build_tables` answers with the JSON it writes."""

    def __init__(self, built: Any) -> None:
        self.curves = built.data["curves"]
        self.tool_ticks = built.data["tool_ticks"]
        self.cycles = {name: SimpleNamespace(**row) for name, row in built.data["cycles"].items()}
        self.actions = {skill: [SimpleNamespace(**row) for row in rows] for skill, rows in built.data["actions"].items()}
        self.sources = dict(built.sources)


@adapts("remote.gathering")
def _gathering(module: Any) -> None:
    curves, cycles, stalls = module.parse_labelled_success_charts, module.node_cycles, module.stall_respawns
    module.parse_success_charts = lambda text: tuple(chart for _, chart in curves(text))
    module.parse_node_cycles = lambda text: tuple(
        SimpleNamespace(name=name, despawn=cycle.despawn, respawn=cycle.respawn) for name, cycle in cycles(text).items()
    )

    def parse_stall_respawns(text: str) -> tuple[Any, ...]:
        found: dict[str, float] = {}
        stalls(text, found)
        return tuple(SimpleNamespace(name=name, respawn=respawn) for name, respawn in found.items())

    module.parse_stall_respawns = parse_stall_respawns
    module.parse_forestry_events = lambda text: {event: dict(paid) for event, paid in module.forestry_events(text)}
    build = module.build_tables
    module.build_tables = lambda *fetching: GatheringTables(build(*fetching))
    for name in ("tool_speeds", "trap_counts", "info_loop", "info_respawn", "skill_info", "drift_net"):
        setattr(module, f"parse_{name}", getattr(module, name))
