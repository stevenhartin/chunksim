"""The derivation as the binding hands it over, and the two text ports beneath it."""

from __future__ import annotations

import random
from difflib import SequenceMatcher
from types import SimpleNamespace
from typing import Any

import pytest
import recorded

_engine = pytest.importorskip("chunksim._engine")

_FIELDS = ("settings", "manual_sections", "manual_areas", "manual_monsters", "manual_equipment",
           "backlogged_sources", "max_skill", "passive_skill", "completed_challenges",
           "checked_challenges", "manual_tasks", "backlog", "active_tasks")


def test_firebase_strings_decode_as_recorded() -> None:
    """Every fragment the encoding treats specially, in random company."""
    for text, decoded, encoded in recorded.read("firebase"):
        assert _engine.decode_string(text) == decoded, text
        assert _engine.encode_key(text) == encoded, text


def test_the_fuzzy_ratio_is_difflibs() -> None:
    rng = random.Random(2)
    for case in range(1500):
        alphabet = "ab é'" if case % 2 else "abcdefghijklmno "
        size = 260 if case % 50 == 0 else 24
        a = "".join(rng.choices(alphabet, k=rng.randrange(size)))
        b = "".join(rng.choices(alphabet, k=rng.randrange(size)))
        assert _engine.sequence_ratio(a, b) == SequenceMatcher(None, a, b).ratio(), (a, b)


@pytest.mark.parametrize(
    "case",
    recorded.read("derived"),
    ids=["an area a challenge unlocks is found on the next pass", "a definition a chunk injects outlives the overlay"],
)
def test_a_small_world_derives_as_recorded(case: Any) -> None:
    """The area loop, whose own monster then counts; and the quest cape, which is
    injected before the loop and once died with the overlay holding it."""
    export, rules, unlocked, expected = case
    state = SimpleNamespace(
        rules=rules, construction_locked=False, unresolved_sections_open=True, slayer_locked=None,
        **{name: {} for name in _FIELDS},
    )
    found = _engine.derive(_engine.map_state(_engine.chunk_info(export), state), unlocked)[0].as_python()
    for name in ("reachable_sections", "expanded_chunks", "source_index", "injected"):
        assert found[name] == expected[name], name
    for branch, names in (("challenges", ("valid", "available_items")), ("bis", ("picks", "tasks"))):
        for name in names:
            assert found[branch][name] == expected[name], name
