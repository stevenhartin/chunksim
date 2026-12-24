"""`runs/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from typing import Any

import engine._reflected as _reflected
from engine.views import adapts, field_names, of

# A record is an order and the delta it carries; the tests write and read the two as one.
field_names("UnlockDelta", chunk_id="chunk", new_unsupported=(None, None, None))
field_names(
    "UnlockRecord",
    chunk_id=("delta", lambda delta: delta.chunk, None),
    new_sections=("delta", lambda delta: delta.new_sections, None),
    new_tasks=("delta", lambda delta: delta.new_tasks, None),
    bis_upgrades=("delta", lambda delta: delta.bis_upgrades, None),
)
field_names("Saved", chunk_id=("chunks", lambda chunks: chunks[0], None))


@adapts("runs.simulate")
def _simulate(module: Any) -> None:
    module.CarryDivergedError = _reflected.CarryDivergedError
    simulate, pool, record = module.simulate_rolls, module.roll_pool, module.UnlockRecord

    def simulate_rolls(state: Any, unlocked: Any, *, on_state: Any = None, **how: Any) -> Any:
        seen = None if on_state is None else lambda order, now: on_state(order, now.derived)
        return simulate(state, _graph(state), unlocked, module.SimulateOptions(on_state=seen, **how))

    module.simulate_rolls = simulate_rolls
    module.roll_pool = lambda state, unlocked, current: pool(state, unlocked, current, _graph(state))
    module.UnlockRecord = lambda order, **delta: record(order, of("derive.unlock").UnlockDelta(**delta))


def _graph(state: Any) -> Any:
    return of("derive.graph").SectionGraph(state.info)


@adapts("runs.batch")
def _batch(module: Any) -> None:
    run, price, save = module.run_batch, module.price_steps, module.save_unlock

    def run_batch(*, cache_behaviour: Any = "All", **asked: Any) -> Any:
        return run(module.BatchOptions(behaviour=str(cache_behaviour), **asked))

    def price_steps(*, held: Any, **asked: Any) -> Any:
        found = price(module.PriceOptions(held=[dict.fromkeys(step, True) for step in held], **asked))
        return found.added, found.totals

    module.run_batch, module.price_steps = run_batch, price_steps
    module.save_unlock = lambda delta, **asked: save(module.SaveOptions(**asked), delta)


@adapts("runs.timeline")
def _timeline(module: Any) -> None:
    module.added_hours = lambda previous, current: module.added_estimate(previous, current).total_hours


@adapts("runs.surrogate")
def _surrogate(module: Any) -> None:
    module.build = module.Table
    module.lookup = lambda table, chunk, held: table.lookup(chunk, dict.fromkeys(held, True))
    verdict = module.Guess.verdict
    module.Guess.verdict = lambda guess, limit: verdict(guess, limit).lower()


# What a run ended with, by the names its report prints them under.
field_names(
    "Outcome",
    every_chunk_unlocked="every_chunk",
    final_unlocked="unlocked",
    rejected_neighbours="rejected",
    bosses_missing=("bosses", tuple, None),
)
field_names(
    "Step",
    newly_completed=("completed", lambda rows: {category: list(names) for category, names in rows}, None),
    pool_size_before_roll="pool_size",
    chunk_id=("delta", lambda delta: delta and delta.chunk, None),
)


@adapts("runs.completion")
def _completion(module: Any) -> None:
    def run_chunkman(info: Any, rules: Any, *, start_chunk_id: str, **how: Any) -> Any:
        return module.run(info, rules, module.Options(start_chunk=start_chunk_id, **how))

    module.run_chunkman = run_chunkman
    module.LocationSummonedBoss = module.SummonedBoss
    module.AUTO_COMPLETE_CATEGORIES = module.completed_categories()
