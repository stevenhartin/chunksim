"""What the engine promises when several threads are in it at once."""

from __future__ import annotations

from typing import Any

import pytest

import engine.threads as threads


@pytest.mark.parametrize("workers", [1, 2, 8, 16])
def test_a_name_has_one_id_whoever_asks_first(workers: int) -> None:
    """Forty thousand new names also grows the table while it is being read."""

    assert threads.interned_apart(40_000, workers, f"race-{workers}-") == 0


@pytest.mark.parametrize("seed", range(4))
def test_a_flat_map_is_a_map(seed: int) -> None:
    assert threads.flat_disagreements(seed, 20_000, 3_000) == 0


@pytest.mark.parametrize("workers", [1, 2, 8])
def test_posted_work_is_done_by_whoever_wants_it(workers: int) -> None:
    """With one worker there is nobody else, so `finish` has to do it itself."""

    assert threads.posted(workers, 50) == [i * i for i in range(50)]


@pytest.mark.parametrize("workers", [1, 2, 8])
def test_letting_go_of_a_ticket_leaves_nothing_running(workers: int) -> None:
    """What the work points at may go as soon as its ticket has."""

    assert threads.outlived(workers, 300) == 0


@pytest.mark.parametrize("workers", [1, 4])
def test_a_failure_reaches_whoever_was_waiting(workers: int) -> None:
    assert threads.failed(workers) == "lost"


@pytest.mark.real_cache
def test_fights_spread_out_price_a_map_the_same(real_state: Any, real_derived: Any) -> None:
    """Handed out last piece first, which no answer may show - its order included."""
    from engine.costing import dps_bridge, inputs
    from engine.costing.estimate import Reference

    state, _ = real_state
    reference = Reference(state.info, inputs.load_reference(), dps_bridge.AVAILABLE)

    def backwards(count: int, work: Any) -> None:
        for piece in reversed(range(count)):
            work(piece)

    alone = inputs.priced_heuristics(reference, state, real_derived).heuristics
    spread = inputs.priced_heuristics(reference, state, real_derived, None, backwards).heuristics
    assert spread == alone
    assert list(spread.monsters) == list(alone.monsters)
    assert [list(tasks) for tasks in spread.slayer.values()] == [list(tasks) for tasks in alone.slayer.values()]
