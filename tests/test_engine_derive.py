"""The C++ derivation against the Python one, on what fits in a test.

`tools/shadow_derive.py` is the real comparison, over whole maps; these are the
pieces small enough to fuzz here, and one opt-in run over the cached map.
"""

from __future__ import annotations

import random
from difflib import SequenceMatcher
from typing import Any

import pytest

from chunksim.derive.pipeline import Derived, MapState, derive
from chunksim.model import firebase
from chunksim.model.chunkinfo import ChunkInfo

_engine = pytest.importorskip("chunksim._engine")


def test_firebase_strings_decode_alike() -> None:
    """Every fragment the encoding treats specially, in random company."""
    rng = random.Random(1)
    parts = ["%2E", "%2F", "%2G", "%2H", "-2H", "%2I", "%2J", "%2Q", "-_-", "%25", "%", "%4", "%C3%A9",
             "%C3", "%FF", "%E2%82", "%zz", "a", "Z", "9", " ", "#", "é", "t_1", "*fb*_", "+", "!"]
    for _ in range(4000):
        text = "".join(rng.choices(parts, k=rng.randrange(1, 7)))
        assert _engine.decode_string(text) == firebase.decode_string(text), text
        assert _engine.encode_key(text) == firebase.encode_key(text), text
    assert _engine.encode_key("123") == firebase.encode_key("123")


def test_the_fuzzy_ratio_is_difflibs() -> None:
    rng = random.Random(2)
    for case in range(1500):
        alphabet = "ab é'" if case % 2 else "abcdefghijklmno "
        size = 260 if case % 50 == 0 else 24
        a = "".join(rng.choices(alphabet, k=rng.randrange(size)))
        b = "".join(rng.choices(alphabet, k=rng.randrange(size)))
        assert _engine.sequence_ratio(a, b) == SequenceMatcher(None, a, b).ratio(), (a, b)


def _state(export: ChunkInfo, **fields: Any) -> MapState:
    names = ("settings", "manual_sections", "manual_areas", "manual_monsters", "manual_equipment",
             "backlogged_sources", "max_skill", "passive_skill", "completed_challenges",
             "checked_challenges", "manual_tasks", "backlog", "active_tasks")
    return MapState(chunk_info=export, rules=fields.pop("rules", {}), **{n: fields.pop(n, {}) for n in names}, **fields)


def _same(state: MapState, unlocked: dict[str, bool]) -> Derived:
    ours = derive(state, unlocked)
    engine = _engine.map_state(_engine.chunk_info(state.chunk_info.data), state)
    theirs = _engine.derive(engine, unlocked)[0].as_python()
    assert theirs["reachable_sections"] == ours.reachable_sections
    assert theirs["expanded_chunks"] == ours.expanded_chunks
    assert theirs["source_index"] == ours.source_index.as_dict()
    assert theirs["challenges"]["valid"] == ours.challenges.valid
    assert theirs["challenges"]["available_items"] == ours.challenges.available_items
    assert theirs["bis"]["picks"] == ours.bis.picks
    assert theirs["bis"]["tasks"] == ours.bis.tasks
    assert theirs["injected"] == ours.injected
    return ours


def test_an_area_a_challenge_unlocks_is_found_on_the_next_pass() -> None:
    """The loop: a task opens an area, whose own monster then counts."""
    export = ChunkInfo({
        "sections": {"1": {"1": ["2"]}, "2": {"0": []}},
        "chunks": {
            "1": {"Sections": {"1": {"Connect": {"Cellar": True}, "Object": {"Trapdoor": 1}}}},
            "2": {"NPC": {"Guide": 1}},
            "Cellar": {"Name": "Cellar", "Monster": {"Rat": 1}},
        },
        "drops": {"Rat": {"Bones": {"1": "Always"}}},
        "challenges": {
            "Nonskill": {"Cellar": {"UnlocksArea": True, "Objects": ["Trapdoor"], "NPCs": ["Guide"]}},
        },
    })
    found = _same(_state(export, rules={"Kill X": True}), {"1": True, "2": True})
    assert found.expanded_chunks["Cellar"] is True
    assert found.source_index.items["Bones"] == {"Rat": "primary-drop"}
    assert "Kill X ~|Rat|~" in found.injected["Extra"]


def test_a_definition_injected_by_a_chunk_outlives_the_loops_own_overlay() -> None:
    """The quest cape is injected before the loop, and a synthesised task then
    replaces the overlay holding it: reading the old one was a crash."""
    export = ChunkInfo({
        "sections": {"12338": {"0": []}},
        "chunks": {"12338": {"NPC": {"Wise Old Man": 1}, "Monster": {"Black knight": 1}}},
        "challenges": {
            "Quest": {"~|Tale|~ Complete the quest": {"QuestPoints": 3}},
            "Slayer": {"Slay a ~|black knight|~": {"Output": "Black knight", "Level": 1, "Primary": True,
                                                  "Monsters": ["Black knight"]}},
        },
    })
    found = _same(_state(export, rules={"Kill X": True}), {"12338": True})
    assert found.injected["Nonskill"]["Buy the quest point cape*"]["QuestPointsNeeded"] == 3


@pytest.mark.real_cache
def test_the_cached_map_derives_alike(real_state: tuple[MapState, dict[str, bool]]) -> None:
    _same(*real_state)
