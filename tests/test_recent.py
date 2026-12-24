"""Tests for `runs/recent`: what a server remembers having worked out.

The ways a memory can be silently wrong are what matter here: two worlds filed
as one, an answer outliving the rates behind it, or a failure remembered.
"""

from __future__ import annotations

from typing import Any

import pytest

import engine.threads as threads
from engine.derive.pipeline import MapState, derive, same_answer
from engine.model.chunkinfo import ChunkInfo
from engine.runs.recent import Answers, state_key


def _state(**overrides: Any) -> MapState:
    export = ChunkInfo(
        {
            "chunks": {"100": {"Monster": {"Goblin": True}}},
            "drops": {"Goblin": {"Bones": {"1": "Always"}}},
            "challenges": {"Prayer": {"Bury bones": {"Items": ["Bones"], "Level": 1}}},
        }
    )
    return MapState(**{"chunk_info": export, **overrides})


def test_the_same_world_is_worked_out_once() -> None:
    answers, state = Answers(16, 8), _state()

    first = answers.derive(state, {"100": True})
    again = answers.derive(_state(), {"100": True})

    assert same_answer(first, derive(state, {"100": True}))
    assert same_answer(first, again)


@pytest.mark.parametrize(
    ("field", "value"),
    [
        ("rules", {"F2P": True}),
        ("settings", {"optOutSections": True}),
        ("max_skill", {"Mining": 70}),
        ("passive_skill", {"Mining": 10}),
        ("completed_challenges", {"Prayer": {"Bury bones": True}}),
        ("checked_challenges", {"Prayer": {"Bury bones": True}}),
        ("manual_tasks", {"Prayer": {"Bury bones": True}}),
        ("manual_areas", {"Zanaris": True}),
        ("manual_sections", {"100": {"1": True}}),
        ("manual_monsters", {"Goblin": True}),
        ("manual_equipment", {"Bronze axe": True}),
        ("backlogged_sources", {"Bones": True}),
        ("backlog", {"Prayer": {"Bury bones": True}}),
        ("active_tasks", {"Prayer": {"Bury bones": True}}),
        ("construction_locked", True),
    ],
)
def test_any_change_to_a_map_is_another_question(field: str, value: Any) -> None:
    """A fetch, an edit or a tick lands under a server that is already running,
    and nobody tells it."""
    assert state_key(_state(**{field: value}), {"100": True}) != state_key(_state(), {"100": True})


def test_every_branch_of_a_map_reaches_the_key() -> None:
    """**A field that has to be remembered is a field that gets forgotten**, so
    a new one on `MapState` fails here until it is keyed, and listed above."""
    keyed = {mark.args[1][i][0] for mark in test_any_change_to_a_map_is_another_question.pytestmark
             for i in range(len(mark.args[1]))}
    fields = set(MapState.__dataclass_fields__)

    assert fields - keyed == {"info", "arena", "unresolved_sections_open", "slayer_locked"}


def test_which_chunks_are_held_is_part_of_the_question_and_their_order_is_not() -> None:
    state = _state()

    assert state_key(state, {"100": True}) != state_key(state, {"100": True, "101": True})
    assert state_key(state, {"100": True, "101": True}) == state_key(state, {"101": True, "100": True})


@pytest.mark.parametrize("workers", [1, 2, 8, 16])
def test_everybody_asking_at_once_shares_one_answer(workers: int) -> None:
    """A page opening asks half a dozen questions of one world."""
    assert threads.worked_out(workers) == 1


def test_the_longest_unasked_for_goes_first() -> None:
    """Three kept: `1` is asked for again before `4` arrives, so `2` is what goes."""
    assert threads.remembered([1, 2, 3, 1, 4, 1, 3, 2], most=3) == [1, 2, 3, 4, 2]


@pytest.mark.parametrize("workers", [1, 8])
def test_a_failure_is_told_to_everybody_and_then_forgotten(workers: int) -> None:
    assert threads.failed_then_answered(workers) == workers
