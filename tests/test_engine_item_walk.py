"""The C++ item walk against Python's, on small worlds built to be awkward.

`tools/shadow_walk.py` compares the two on real maps and is the stronger check,
but it needs an export, and some branches decide nothing on any real map: no
superior is ever the cheapest route there, and no two routes ever tie exactly.
Here every number is a small whole one, so ties, cycles, doses and superiors
all happen, and answers are compared whole.
"""

import importlib
import random
import sys
from pathlib import Path
from typing import Any

import pytest

from chunksim.costing import estimate
from chunksim.costing.heuristics import Heuristics, Rate, SlayerTask, Superior
from chunksim.costing.levels import TaskGate
from chunksim.costing.slayer import MasterRate, TaskRate
from chunksim.derive.search import ItemSource, WorldIndex
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.remote.recipes import Material, Recipe
from chunksim.remote.stores import ShopPrice

_engine: Any = pytest.importorskip("chunksim._engine")

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
shadow_walk: Any = importlib.import_module("shadow_walk")

ITEMS = [
    "Log", "Plank", "Ore", "Bar", "Rune", "Rune pack", "Herb", "Potion(1)", "Potion(2)", "Potion(4)",
    "Gem", "Points", "Any log[+]", "Chest loot", "Raid cape",
]
MONSTERS = ["Goblin", "Gargoyle", "Boss", "Inferno"]
SHOPS = ["General", "Far"]
#: What a cyclic world is made of. **Nothing here changes a quantity** - no
#: recipe, dose, pack or loot - because a cycle that does never repeats a key:
#: one such world took Python nine seconds. Real maps hold both at once and
#: `tools/shadow_walk.py` is what covers them together.
CYCLIC = ["Log", "Plank", "Ore", "Herb", "Gem"]


def _walk(rng: random.Random) -> estimate._Walk:
    def small() -> float:
        return float(rng.choice([1, 1, 2, 3, 4]))

    def chance() -> str:
        return rng.choice(["1/1", "1/2", "1/4", "Rare", "1/3 @ x", "junk"])

    drops: dict[str, Any] = {
        monster: {
            item: {rng.choice(["1", "2", "1-3", "4 (noted)", "?"]): chance()}
            for item in rng.sample(ITEMS + ["Gem table"], 5)
        }
        for monster in [*MONSTERS, "Marble gargoyle", "Chest loot"]
    }
    cyclic = rng.random() < 0.4
    challenges: dict[str, dict[str, Any]] = {"Crafting": {}, "Mining": {}}
    for at in range(16):
        entry: dict[str, Any] = {"Primary": rng.random() < 0.7}
        if rng.random() < 0.9:
            entry["Output"] = rng.choice(CYCLIC if cyclic else ITEMS)
        if rng.random() < 0.8:
            below = CYCLIC if cyclic else ITEMS[: ITEMS.index(entry.get("Output", "Gem"))]
            entry["Items"] = [i + rng.choice(["", "*"]) for i in rng.sample(below, min(len(below), rng.randrange(3)))]
        if rng.random() < 0.15:
            entry["Monsters"] = [rng.choice(MONSTERS)]
        challenges[rng.choice(["Crafting", "Mining"])][f"Task {at}"] = entry
    info = ChunkInfo({
        "chunks": {
            "1": {"Spawn": {"Log": 3}, "Sections": {"2": {"Spawn": {"Ore": 1}}}},
            "9": {"Spawn": {"Gem": 1}},
        },
        "challenges": challenges,
        "drops": drops,
        "skillItems": {"Thieving": {"Chest loot": {"Gem": {"1": "1/1"}}}},
        "codeItems": {
            "itemsPlus": {"Any log[+]": ["Log", "Plank", 3]},
            "dropTables": {"Gem table": {"Gem": "1/2", "Rune": "1/4"}},
        },
    })
    sources: dict[str, list[ItemSource]] = {}
    for item in ITEMS:
        options = [ItemSource("drop", m) for m in [*MONSTERS, "Marble gargoyle"] if rng.random() < 0.3]
        options += [ItemSource("shop", s) for s in SHOPS if rng.random() < 0.2]
        options += [ItemSource("spawn", at) for at in ("1", "1-2", "9") if rng.random() < 0.1]
        options += [
            ItemSource(f"task:{skill}", name)
            for skill, tasks in challenges.items() for name, entry in tasks.items()
            if entry.get("Output") == item or (entry.get("Output") == "Chest loot" and rng.random() < 0.2)
        ]
        rng.shuffle(options)
        if options and item != "Bar":
            sources[item] = options
    gate = TaskGate("Gargoyles", "Tower")
    rates = Heuristics(
        monsters={m: Rate(small(), source=rng.choice(["wiki", "default:boss"])) for m in MONSTERS if rng.random() < 0.7},
        superiors={"Marble gargoyle": Superior("Marble gargoyle", "Gargoyle", rng.choice([0.0, 0.5, 1.0]))},
        slayer={"Duradel": {"Gargoyles": SlayerTask(small(), 1.0, 1.0)}, "Nieve": {"Gargoyles": SlayerTask(small(), 1.0, 1.0)}},
        wait_hours={"Duradel": {"Gargoyles": small()}, "Nieve": {"Gargoyles": small()}},
        boss_monsters=frozenset({"Boss"}),
        action_seconds={f"Task {at}": small() * 3600 for at in range(16) if rng.random() < 0.7},
        harvest_yield={"Task 1": 2.0, "Task 2": 4.0},
        shop_prices={s: {i: ShopPrice(small() * 1000, rng.choice(["Coins", "coins", "Beads"]),
                                      rng.choice([None, 0, 1, 10]), rng.choice([None, 60.0, 9000.0]))
                         for i in rng.sample(ITEMS, 6)} for s in SHOPS},
        conversion_fees={"Plank": ShopPrice(2000.0, "Coins"), "Gem": ShopPrice(1.0, rng.choice(["Coins", "Beads"]))},
        currency_per_hour={"Coins": 1000.0, "Points": rng.choice([0.0, 2.0]), "Far:Coins": 500.0},
    )
    masters = tuple(
        MasterRate(name, 1.0, tasks=(TaskRate("Gargoyles", 1.0, 1.0, 1.0, 1.0),))
        for name in ("Duradel", "Nieve") if rng.random() < 0.8
    )
    recipes = {} if cyclic else {
        item.lower(): tuple(
            Recipe(page=f"{item} page {n}", output=item, output_quantity=small(), skill="Smithing", level=1,
                   experience=rng.choice([0.0, 5.0]), ticks=rng.choice([None, 0.0, 6000.0]),
                   materials=tuple(Material(m, small()) for m in rng.sample(ITEMS[: ITEMS.index(item)], 1)))
            for n in range(rng.randrange(1, 3))
        )
        for item in ("Bar", "Plank", "Potion(2)")
    }
    world = WorldIndex(
        item_sources=sources, locations={"Shop": {"Far": {"9", "1-2"}}}, chunk_names={},
        boss_monsters=frozenset({"Boss"}), challenges=challenges,
    )
    return estimate._Walk(
        chunk_info=info, world=world, heuristics=rates, tables=info.code_items["dropTables"],
        made_experience={"Task 3": ("Crafting", 7.0), "Task 4": ("Mining", 1.0)}, recipes=recipes,
        herb_seconds={"Herb": 60.0} if rng.random() < 0.5 else {},
        raid_seconds={"raid cape": 7200.0} if rng.random() < 0.5 else {},
        yield_seconds={"Ore": 30.0, "Gem": 90.0},
        available=frozenset(m for m in MONSTERS if rng.random() < 0.8),
        reachable_items=frozenset(i for i in ITEMS if rng.random() < 0.8), unlocked_chunks=frozenset({"1"}),
        reachable_sections={"1": {"2": rng.random() < 0.5}},
        task_gates={"Gargoyle": gate} if rng.random() < 0.5 else {},
        item_families={"Any log[+]": info.code_items["itemsPlus"]["Any log[+]"]},
        superior_table={"Rune": 0.5} if rng.random() < 0.2 else {},
        superior_rolls={"Duradel": 0.0, "Nieve": 2.0, "Vannaka": 2.0}, masters=masters,
        by_lower={item.lower(): item for item in sources},
    )


@pytest.mark.parametrize("seed", range(400))
def test_the_walk_answers_what_python_answers(seed: int) -> None:
    rng = random.Random(seed)
    walk = _walk(rng)
    world = _engine.world(
        _engine.chunk_info(walk.chunk_info.data), walk.world.item_sources, walk.world.locations["Shop"]
    )
    engine = _engine.ItemWalk(_engine.walk_inputs(world, shadow_walk.tables(walk)), _engine.memo())
    for _ in range(12):
        item = rng.choice([*ITEMS, "log", "Unheard of"])
        quantity, amortise, trace = float(rng.choice([1, 2, 5, 40])), rng.random() < 0.5, rng.random() < 0.3
        ours = estimate._item_hours(walk, item, quantity=quantity, amortise=amortise, trace=trace)
        assert engine.price(item, quantity, amortise, trace) == shadow_walk.plain(ours), item


@pytest.mark.parametrize("raw", ["1", "5-35 (noted)", "1,000-2,000", "", "-", "1/26.79", "(x", "3 (a) (b)", " 7 "])
def test_a_quantity_reads_as_python_reads_it(raw: str) -> None:
    from chunksim.model.rates import parse_quantity

    assert _engine.parse_quantity(raw) == parse_quantity(raw)
