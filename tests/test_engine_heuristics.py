"""The rate table's loader on configs no scrape would write, against recorded answers."""

from __future__ import annotations

from typing import Any

import pytest
import recorded

_engine = pytest.importorskip("chunksim._engine")

INFO = {"codeItems": {"bossMonsters": {"Zulrah": True}}, "slayerMonsters": {"Rat": 1}}


@pytest.mark.parametrize("case", recorded.read("heuristics"), ids=lambda _: "")
def test_a_malformed_config_is_read_as_tolerantly(case: Any) -> None:
    """Every field missing, `None`, the wrong type, or a bool where a number goes."""
    scraped, overrides, expected = case
    held = _engine.load_heuristics(scraped, overrides, _engine.chunk_info(INFO)).as_python()
    assert set(held) == set(expected)
    for name, value in held.items():
        assert value == expected[name], name
        if isinstance(value, dict):
            assert list(value) == list(expected[name]), f"{name}: order"


def test_an_activity_is_named_without_its_markup() -> None:
    for text, name in recorded.read("activity_names"):
        assert _engine.activity_name(text) == name, text
