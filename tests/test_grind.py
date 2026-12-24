"""Rolling until a chunk is too expensive - see `runs/batch.hpp` for why the
stopping point being the measurement is what makes this a second kind of run
rather than a flag on the first.

Hand-built chunkinfo throughout, in a `tmp_path` root, so nothing here reads
the developer's own cache. The rates blob is empty on purpose: `open_pricer`
only needs it to *exist* (`scraped_found`), and an empty one makes every
estimate zero - which is exactly what a test of the *stopping rule* wants,
since it can then place the threshold either side of zero and know which way
the run must go.
"""

from __future__ import annotations

from pathlib import Path
from typing import Any

import pytest

from chunksim.gui import grind
from engine.runs.batch import MAX_GRIND_ROLLS, run_batch
from engine.store.cache import read_sim_batch, read_timeline, write_blob

#: `test_batch.py`'s own shape: 100 starts unlocked, three grid neighbours
#: declare a connection back to it, so a roll has candidates and seeds diverge.
_CHUNKINFO: dict[str, Any] = {
    "sections": {
        "99": {"0": ["100"]},
        "101": {"0": ["100"]},
        "356": {"0": ["100"]},
        "98": {"0": ["99"]},
        "102": {"0": ["101"]},
        "612": {"0": ["356"]},
    }
}

_PAYLOAD: dict[str, Any] = {"chunks": {"unlocked": {"100": "100"}}}


@pytest.fixture
def root(tmp_path: Path, no_ambient_chunkinfo: None) -> Path:
    """A cache root holding just enough to roll and to price."""
    write_blob("chunkinfo", _CHUNKINFO, "test", root=tmp_path)
    write_blob("wiki_rates", {}, "test", root=tmp_path)
    return tmp_path


def _grind(root: Path, *, name: str, hours: float, runs: int = 1, jobs: int = 1, **more: Any) -> Any:
    return run_batch(
        name=name,
        payload=_PAYLOAD,
        base_map="fray",
        rolls=MAX_GRIND_ROLLS,
        runs=runs,
        seed=7,
        jobs=jobs,
        root=root,
        stop_over_hours=hours,
        extra={"origin": "grind", "grind": {"hours": hours, "simulations": runs}},
        **more,
    )


def _runs(root: Path, name: str) -> list[dict[str, Any]]:
    return list(read_sim_batch(name, root)["runs"])


class TestStopping:
    def test_a_threshold_nothing_reaches_runs_until_the_pool_is_empty(
        self, root: Path
    ) -> None:
        """**`stuck` is a real answer, not a failure.** With an empty rate
        scrape every roll adds zero hours, so no roll can ever exceed a
        positive threshold - the run rolls out the whole reachable map and
        stops because there is nothing left, which is the "completed the map"
        case."""
        batch = _grind(root, name="Wall", hours=1.0)

        run = _runs(root, "Wall")[0]
        assert run["grind"]["reason"] == grind.STUCK
        assert run["grind"]["chunk"] is None
        # Six reachable chunks besides the one it started on.
        assert len(run["rolls"]) == 6

    def test_the_roll_that_crossed_the_threshold_is_kept_and_named(
        self, root: Path
    ) -> None:
        """**The seam this whole design rests on.** `should_stop` is checked at
        the top of the *next* iteration, so the roll that tripped it has
        already been recorded - which is what makes it nameable as the wall
        rather than merely the reason a run is one roll shorter.

        A threshold below zero is crossed by the very first roll, every roll
        adding exactly zero here.
        """
        batch = _grind(root, name="First", hours=-1.0)

        run = _runs(root, "First")[0]
        assert run["grind"]["reason"] == grind.OVER
        assert run["grind"]["step"] == 1
        assert len(run["rolls"]) == 1
        # The chunk named is the one actually rolled, not an off-by-one.
        assert run["grind"]["chunk"] == run["rolls"][0]

    def test_the_cap_is_reported_rather_than_passed_off_as_a_wall(
        self, root: Path
    ) -> None:
        """A run that gives up is `capped`, never `over` with its last roll
        named - see `MAX_ROLLS`. Every roll adds zero, so only the cap can
        stop this one."""
        batch = run_batch(
            name="Capped", payload=_PAYLOAD, base_map="fray",
            rolls=2, runs=1, seed=7, root=root,
            stop_over_hours=1.0,
        )

        run = _runs(root, "Capped")[0]
        assert run["grind"]["reason"] == grind.CAPPED
        assert run["grind"]["chunk"] is None
        assert len(run["rolls"]) == 2


class TestWhatItWrites:
    def test_a_grind_run_is_an_ordinary_cached_map_with_a_timeline(
        self, root: Path
    ) -> None:
        """Everything the drill-down needs comes free from writing what a roll
        simulation writes - which is the reason it does."""
        from engine.store.cache import read_cache, read_rolls

        _grind(root, name="Shape", hours=1.0)

        envelope = read_cache("Shape/run-001", root)
        assert envelope["is_simulated"] is True
        assert read_rolls("Shape/run-001", root)["rolls"]
        stored = read_timeline("Shape/run-001", root)
        # One baseline plus one per roll, the shape `timeline.series` expects.
        assert len(stored["added"]) == len(stored["totals"])
        assert len(stored["added"]) == len(envelope["simulation"]["rolls"]) + 1

    def test_the_series_says_it_was_priced_roll_by_roll(self, root: Path) -> None:
        """The stamp is the only thing separating these numbers from a roll
        simulation's, so it has to be there - see `timeline.FINAL_BASIS`."""
        from chunksim.gui.timeline import PER_STEP_BASIS

        _grind(root, name="Basis", hours=1.0)

        stored = read_timeline("Basis/run-001", root)
        assert stored["stamp"]["basis"] == PER_STEP_BASIS

    def test_a_roll_simulation_still_says_it_was_priced_on_the_final_state(
        self, root: Path
    ) -> None:
        """The other half of the same claim: adding a basis must not have
        silently relabelled what was already there."""
        from chunksim.gui.timeline import FINAL_BASIS

        run_batch(
            name="Roll", payload=_PAYLOAD, base_map="fray",
            rolls=2, runs=1, seed=7, root=root,
        )

        assert read_timeline("Roll/run-001", root)["stamp"]["basis"] == FINAL_BASIS

    def test_the_batch_records_what_was_asked_for(self, root: Path) -> None:
        """`extra` is how a run kind's own request reaches `batch.json`, and
        the summary is read straight back by the results overlay."""
        _grind(root, name="Asked", hours=42.0, runs=2)

        summary = read_sim_batch("Asked", root)
        assert summary["origin"] == "grind"
        assert summary["grind"] == {"hours": 42.0, "simulations": 2}
        # And nothing a batch always has was displaced by it.
        assert summary["base_map"] == "fray"


def test_jobs_changes_where_a_grind_executes_and_nothing_else(root: Path) -> None:
    """The parallelism guarantee, for the second kind of run.

    `tests/test_batch.py` pins this for rolls; a grind needs its own because it
    carries something a roll does not - a stopping decision made inside the
    run. A rule that had leaked into shared state would show up here as two
    arms disagreeing about where a run stopped, which is exactly the failure
    `runs/__init__`'s "`--jobs` never changes a result" is a promise about.
    """
    serial = _grind(root, name="Serial", hours=-1.0, runs=4, jobs=1)
    parallel = _grind(root, name="Pool", hours=-1.0, runs=4, jobs=2)

    assert [(r.seed, r.rolls) for r in serial.runs] == [
        (r.seed, r.rolls) for r in parallel.runs
    ]
    assert [run["grind"] for run in _runs(root, "Serial")] == [
        run["grind"] for run in _runs(root, "Pool")
    ]


class TestTheWavefront:
    """Rolling blind, then pricing the result in parallel.

    A run with idle threads beside it rolls ahead of its own prices, and a step
    past the wall is priced for nothing - which is only acceptable when the
    threads doing it would otherwise be idle. What must never differ is the
    *answer*: whichever steps get priced, the grind ends on the first one over
    the threshold, and `--jobs must never change a result` is only true if a
    run that rolled ahead lands on exactly what one that took its rolls in turn
    would. One run at several `jobs` is what makes the threads beside it idle.
    """

    def test_one_leg_and_many_reach_the_same_answer(self, root: Path) -> None:
        """The property everything else rests on. A threshold nothing reaches
        makes the run go the distance, so this compares whole sequences rather
        than two runs that both stopped on roll one."""
        whole = _grind(root, name="Whole", hours=1.0).runs[0]
        split = _grind(root, name="Split", hours=1.0, jobs=4).runs[0]

        assert whole.rolls == split.rolls
        assert whole.series.added == split.series.added
        assert whole.series.totals == split.series.totals
        assert whole.grind == split.grind

    def test_a_split_run_names_the_same_terminating_step(self, root: Path) -> None:
        """Steps are numbered against the whole grind, not the wave - so a
        wall found on roll 5 says 5 however the work was divided."""
        whole = _grind(root, name="W2", hours=-1.0).runs[0]
        split = _grind(root, name="S2", hours=-1.0, jobs=4).runs[0]

        assert whole.grind is not None and split.grind is not None
        assert whole.grind.reason == split.grind.reason == grind.OVER
        assert whole.grind.step == split.grind.step
        assert whole.grind.chunk == split.grind.chunk

    def test_the_priced_series_is_not_duplicated_at_a_seam(self, root: Path) -> None:
        """A wave starts from the step the last one ended on, which is its
        baseline and never priced again - otherwise the series would gain an
        entry per seam and every bar after it would shift."""
        run = _grind(root, name="Seam", hours=1.0, jobs=2).runs[0]

        # One baseline plus one per roll, whatever the seams did.
        assert len(run.series.added) == len(run.rolls) + 1
        assert len(run.series.totals) == len(run.rolls) + 1

    @pytest.mark.parametrize("jobs", [2, 3, 5, 9])
    def test_the_answer_does_not_depend_on_where_the_seams_fall(self, root: Path, jobs: int) -> None:
        """Not just "splitting works" but "any splitting works" - a wave is as
        deep as the pool is idle, so the seams land wherever the machine
        happened to be."""
        whole = _grind(root, name="Base", hours=1.0).runs[0]
        split = _grind(root, name="At", hours=1.0, jobs=jobs).runs[0]

        assert split.rolls == whole.rolls
        assert split.series.added == whole.series.added

    def test_a_wave_stops_at_the_pool_rather_than_inventing_rolls(self, root: Path) -> None:
        """Asked for more depth than the map has left, it runs out and the run
        ends there."""
        run = _grind(root, name="Short", hours=1.0, jobs=9).runs[0]

        assert len(run.rolls) == 6, "six reachable chunks besides the start"
        assert run.grind.reason == grind.STUCK


class TestTheScheduler:
    """Several grinds over one pool, a drained queue's threads helping whoever
    is still going."""

    def test_scheduling_reaches_the_same_answer_as_not(self, root: Path) -> None:
        """**The invariant the whole feature turns on.** Some runs roll ahead
        and others do not, depending on how busy the pool happened to be - so
        if that changed a single roll, the answer would depend on the machine.
        It must not, and this is where that is checked end-to-end."""
        plain = _grind(root, name="Plain", hours=1.0, runs=4, jobs=1)
        scheduled = _grind(root, name="Sched", hours=1.0, runs=4, jobs=6)

        assert [(r.seed, r.rolls) for r in plain.runs] == [
            (r.seed, r.rolls) for r in scheduled.runs
        ]
        assert [run["grind"] for run in _runs(root, "Plain")] == [
            run["grind"] for run in _runs(root, "Sched")
        ]

    def test_a_scheduled_run_writes_what_an_unscheduled_one_writes(
        self, root: Path
    ) -> None:
        """A run built from several waves must land the same directory as one
        that took its rolls in turn."""
        from engine.store.cache import read_cache

        _grind(root, name="Plain2", hours=1.0, runs=2, jobs=1)
        _grind(root, name="Sched2", hours=1.0, runs=2, jobs=6)

        for run in ("run-001", "run-002"):
            plain = read_cache(f"Plain2/{run}", root)["data"]
            sched = read_cache(f"Sched2/{run}", root)["data"]
            assert plain["chunks"] == sched["chunks"]
            assert plain["chunkinfo"] == sched["chunkinfo"]
            # **`chunkOrder` is compared by its values, not its keys.** Its
            # keys are wall-clock milliseconds from when the payload was
            # built, so two batches always disagree there and it says nothing
            # about how the work was scheduled. The order is the claim.
            assert list(plain["chunkOrder"].values()) == list(
                sched["chunkOrder"].values()
            )
            assert read_timeline(f"Plain2/{run}", root) == read_timeline(
                f"Sched2/{run}", root
            )

    def test_the_wall_is_found_the_same_way_through_a_wave(self, root: Path) -> None:
        """A wave rolls past the wall and is cut back to it, so a run that
        rolled ahead must not record the extra rolls it took."""
        _grind(root, name="P3", hours=-1.0, runs=3, jobs=1)
        _grind(root, name="S3", hours=-1.0, runs=3, jobs=6)

        for a, b in zip(_runs(root, "P3"), _runs(root, "S3"), strict=True):
            assert a["grind"]["reason"] == b["grind"]["reason"] == grind.OVER
            assert a["grind"]["step"] == b["grind"]["step"]
            assert a["grind"]["chunk"] == b["grind"]["chunk"]
            assert len(a["rolls"]) == len(b["rolls"])

    def test_one_worker_or_one_run_never_schedules(self, root: Path) -> None:
        """Neither shares its threads with another run, and both still land
        every run they were asked for."""
        alone = _grind(root, name="Alone", hours=1.0, runs=1, jobs=4)
        serial = _grind(root, name="Serial2", hours=1.0, runs=3, jobs=1)

        assert len(alone.runs) == 1
        assert len(serial.runs) == 3


class TestCollate:
    """`collate` is pure and names no chunk - see its docstring. Fed hand-built
    run entries rather than a real batch, which is what keeps these instant."""

    @staticmethod
    def _run(
        name: str, chunks: int, reason: str, chunk: str | None, hours: float | None
    ) -> dict[str, Any]:
        return {
            "run": name,
            "rolls": [str(n) for n in range(chunks)],
            "grind": {"reason": reason, "chunk": chunk, "step": chunks, "hours": hours},
        }

    def test_shares_are_of_every_grind_not_only_the_walled_ones(self) -> None:
        """Otherwise a map where most grinds simply run out of chunks reads as
        though one chunk were responsible for all of them."""
        found = grind.collate([
            self._run("run-001", 3, grind.OVER, "1111", 600.0),
            self._run("run-002", 4, grind.OVER, "1111", 700.0),
            self._run("run-003", 5, grind.STUCK, None, None),
            self._run("run-004", 6, grind.STUCK, None, None),
        ])

        assert [wall["chunk"] for wall in found["chunks"]] == ["1111"]
        assert found["chunks"][0]["share"] == pytest.approx(0.5)
        assert found["unwalled"] == {grind.STUCK: 2}

    def test_the_mean_is_over_the_grinds_that_ended_there(self) -> None:
        found = grind.collate([
            self._run("run-001", 3, grind.OVER, "1111", 600.0),
            self._run("run-002", 4, grind.OVER, "1111", 700.0),
        ])

        assert found["chunks"][0]["mean_hours"] == pytest.approx(650.0)

    def test_the_drilldown_is_ordered_longest_first(self) -> None:
        found = grind.collate([
            self._run("run-001", 3, grind.OVER, "1111", 100.0),
            self._run("run-002", 4, grind.OVER, "1111", 900.0),
            self._run("run-003", 5, grind.OVER, "1111", 500.0),
        ])

        assert [at["hours"] for at in found["chunks"][0]["at"]] == [900.0, 500.0, 100.0]

    def test_walls_are_ordered_by_how_often_they_stop_a_grind(self) -> None:
        found = grind.collate([
            self._run("run-001", 3, grind.OVER, "2222", 100.0),
            self._run("run-002", 4, grind.OVER, "1111", 100.0),
            self._run("run-003", 5, grind.OVER, "1111", 100.0),
        ])

        assert [wall["chunk"] for wall in found["chunks"]] == ["1111", "2222"]

    def test_a_tie_breaks_on_the_chunk_id_so_the_order_is_stable(self) -> None:
        """Two identical batches must not list their walls differently - a
        table read top-down that reshuffles is a bug report waiting to
        happen."""
        rows = [
            self._run("run-001", 3, grind.OVER, "2222", 100.0),
            self._run("run-002", 4, grind.OVER, "1111", 100.0),
        ]

        assert [w["chunk"] for w in grind.collate(rows)["chunks"]] == ["1111", "2222"]
        assert [w["chunk"] for w in grind.collate(rows[::-1])["chunks"]] == ["1111", "2222"]

    def test_the_distribution_is_dense(self) -> None:
        """**A chunk count nobody hit is a real zero.** Left out, the histogram
        misreports the shape of the distribution rather than merely omitting a
        bar - two runs at 3 and two at 6 is not the same picture as two
        adjacent columns."""
        found = grind.collate([
            self._run("run-001", 3, grind.STUCK, None, None),
            self._run("run-002", 6, grind.STUCK, None, None),
        ])

        assert found["distribution"] == [
            {"chunks": 3, "runs": 1},
            {"chunks": 4, "runs": 0},
            {"chunks": 5, "runs": 0},
            {"chunks": 6, "runs": 1},
        ]

    def test_a_run_that_recorded_no_grind_is_carried_not_dropped(self) -> None:
        """So the count on screen and the directory on disk agree - a run
        written before this existed, or one that failed to price, is still a
        run that happened."""
        found = grind.collate([
            {"run": "run-001", "rolls": ["1", "2"]},
            self._run("run-002", 3, grind.OVER, "1111", 100.0),
        ])

        assert [row["outcome"] for row in found["runs"]] == [None, grind.OVER]
        # And it counts against the share, being a grind that ended somewhere.
        assert found["chunks"][0]["share"] == pytest.approx(0.5)

    def test_it_names_no_chunk(self) -> None:
        """`runs/` is self-contained and never parses the export, so a chunk is
        an id here and the page joins the name it already holds."""
        found = grind.collate([self._run("run-001", 3, grind.OVER, "1111", 100.0)])

        assert set(found["chunks"][0]) == {"chunk", "runs", "share", "mean_hours", "at"}
        assert found["chunks"][0]["chunk"] == "1111"

    def test_nothing_at_all_is_an_empty_answer_rather_than_a_crash(self) -> None:
        found = grind.collate([])

        assert found == {"runs": [], "distribution": [], "chunks": [], "unwalled": {}}


def _real_root(tmp_path: Path) -> Path:
    """A root of its own to write in, beside links to the real reference data."""
    from engine.store.cache import data_root

    (tmp_path / "cache").mkdir()
    (tmp_path / "src").mkdir()
    for link in ("cache/reference", "pyproject.toml", "src/chunksim"):
        (tmp_path / link).symlink_to(data_root() / link)
    return tmp_path


@pytest.mark.real_cache
def test_a_wave_step_prices_the_same_as_the_sequential_one(tmp_path: Path) -> None:
    """The parallel half has to agree with the serial half figure for figure,
    or the wavefront would answer a different question fast. Over the real
    export, since a hand-built one has nothing a step could cost."""
    from engine.store.cache import data_root, read_cache

    root, payload = _real_root(tmp_path), read_cache("fray", root=data_root())["data"]
    straight, wave = (
        run_batch(
            name=f"jobs-{jobs}", payload=payload, base_map="fray", rolls=8, seed=20260829,
            root=root, stop_over_hours=1e9, jobs=jobs,
        ).runs[0]
        for jobs in (1, 6)
    )

    assert any(straight.series.added), "nothing cost anything, so this asserts nothing"
    assert wave.rolls == straight.rolls
    assert wave.series.added == straight.series.added
    assert wave.series.totals == straight.series.totals


@pytest.mark.slow
@pytest.mark.real_cache
@pytest.mark.parametrize("map_id", ["fray", "verf"])
def test_skipping_a_roll_that_wants_nothing_new_costs_the_same(map_id: str, tmp_path: Path) -> None:
    """**The whole evidence for the root discard, and it is measurement.**

    A roll wanting exactly what the last one wanted reports an empty diff,
    because `added_estimate` filters by *name* and never asks what anything
    costs. That half is exact. What is not proved is the other - that a price
    cannot *rise* with no new name to explain it - so this runs a real grind
    and then prices every one of its rolls outright, comparing every `added`,
    which is the number the stopping decision is made on.

    An earlier predicate left the outstanding quests out and reported a
    357.9-hour roll as free; only comparing the whole series caught it, which
    is why this compares one rather than spot-checking.

    `totals` is deliberately **not** compared: a skipped step carries its
    total forward, and that drift is the known, recorded cost of this - see
    `Series.provisional`.
    """
    from engine.runs.batch import open_pricer, open_world, price_detail
    from engine.runs.recent import Answers
    from engine.store.cache import data_root, read_cache

    _real_root(tmp_path)
    payload = read_cache(map_id, root=data_root())["data"]
    run = run_batch(
        name="skip", payload=payload, base_map=map_id, rolls=12, seed=20260829,
        root=tmp_path, stop_over_hours=1e9,
    ).runs[0]
    assert len(run.rolls) == 12

    world = open_world(None, tmp_path)
    pricer = open_pricer(world, tmp_path, "skip")
    answers = Answers(16, 8)
    held = [dict.fromkeys(payload["chunks"]["unlocked"], True)]
    for chunk in run.rolls:
        held.append({**held[-1], chunk: True})
    priced = [
        round(price_detail(world, pricer, payload, held[order - 1:order + 1], held[order], answers).total_hours, 4)
        for order in range(1, len(held))
    ]

    assert [round(x, 4) for x in run.series.added[1:]] == priced, f"{map_id}: the skip changed a roll's cost"
    assert run.series.provisional, "the skip never fired, so this asserts nothing"
