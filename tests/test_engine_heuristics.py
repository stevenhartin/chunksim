"""The C++ rate table against the Python one: the merge, the loader, the lookups."""

from __future__ import annotations

import json
import random
from dataclasses import fields, is_dataclass
from pathlib import Path
from typing import Any

import pytest

from chunksim.costing import heuristics
from chunksim.model.chunkinfo import ChunkInfo

_engine = pytest.importorskip("chunksim._engine")

SHIPPED = Path(heuristics.__file__).parent.parent / "heuristics"
INFO = {"codeItems": {"bossMonsters": {"Zulrah": True}}, "slayerMonsters": {"Rat": 1}}


def plain(value: Any) -> Any:
    """A dataclass as the tuple of its fields, which is what the binding hands back."""
    if is_dataclass(value):
        return tuple(plain(getattr(value, field.name)) for field in fields(value))
    if isinstance(value, dict):
        return {key: plain(entry) for key, entry in value.items()}
    return tuple(plain(entry) for entry in value) if isinstance(value, (list, tuple)) else value


def both(scraped: Any, overrides: Any) -> tuple[heuristics.Heuristics, Any]:
    info = ChunkInfo(INFO)
    ours = heuristics.load(heuristics.merge(scraped, overrides), boss_monsters=frozenset({"Zulrah"}),
                           slayer_monsters=frozenset(info.slayer_monsters))
    theirs = _engine.load_heuristics(scraped, overrides, _engine.chunk_info(INFO))
    held = theirs.as_python()
    for name, value in held.items():
        expected = plain(getattr(ours, name))
        assert value == expected, name
        if isinstance(value, dict):
            assert list(value) == list(expected), f"{name}: order"
    return ours, theirs


def test_the_shipped_rates_load_alike() -> None:
    scraped = json.loads((SHIPPED / "wiki_rates.json").read_text())
    scraped = scraped.get("data", scraped)
    ours, theirs = both(scraped, json.loads((SHIPPED / "overrides.json").read_text()))
    assert len(ours.shop_prices) > 100 and len(ours.training) > 500, "nothing was loaded"
    for shop, items in ours.shop_prices.items():
        for item in items:
            assert theirs.shop_seconds(shop, item) == ours.shop_seconds(shop, item), (shop, item)
    for item in ours.conversion_fees:
        assert theirs.conversion_seconds(item) == ours.conversion_seconds(item), item
    for monster in [*ours.monsters, "Zulrah", "Rat", "Nobody"]:
        assert theirs.kills_per_hour(monster) == plain(ours.kills_per_hour(monster)), monster


def test_a_malformed_config_is_read_as_tolerantly() -> None:
    """Every field missing, `None`, the wrong type, or a bool where a number goes.

    No containers where a name goes: Python would print one, and no config has.
    """
    rng = random.Random(3)
    junk = [None, True, False, 0, 1, -2.5, 7, "", "x", "Coins"]
    keys = ["hours", "length", "value", "source", "match", "base", "spawn_rate", "mean_count", "extended",
            "points", "skip_cost", "name", "level", "experience", "price", "currency", "stock",
            "restock_seconds", "ticks", "items", "kind", "low"]
    branches = [*sorted(heuristics.CONFIG_BRANCHES), "crops", "bones", "altars", "spells"]

    def entry() -> Any:
        return {k: rng.choice(junk) for k in rng.sample(keys, 9)} if rng.random() < 0.8 else rng.choice([*junk, [], [1]])

    def config() -> dict[str, Any]:
        out: dict[str, Any] = {}
        for branch in branches:
            if branch in ("crops", "bones", "altars", "spells"):
                out[branch] = [entry() for _ in range(3)]
            elif branch in ("training", "slayer", "shops") and rng.random() < 0.9:
                out[branch] = {n: {m: entry() for m in "ab"} for n in ("Zulrah", "Malignius Mortifer")}
            else:
                out[branch] = {n: entry() for n in ("Common", "12", "x", "Coins")} if rng.random() < 0.9 else rng.choice([None, {}])
        return out

    for _ in range(400):
        both(config(), config())


def test_the_small_arithmetic_agrees() -> None:
    assert _engine.streak_factor() == heuristics.streak_factor()
    rng = random.Random(4)
    for _ in range(3000):
        text = "".join(rng.choices(["~|", "|~", "~", "|", "a", " ", "é"], k=rng.randrange(8)))
        assert _engine.activity_name(text) == heuristics.activity_name(text), text
