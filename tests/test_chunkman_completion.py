"""Whether a maxed account, playing the real random-roll mechanism from a
real starting chunk and auto-completing everything achievable along the
way, ever gets stuck before the whole export - every chunk, every quest,
every diary, every combat achievement, every boss - is done.

**Why this is a different check from `test_quest_step_cycles.py`'s.** That
scanner asks a synthetic, per-quest question: "assume every *other* quest
is already done - does *this* quest's own step chain still get stuck?" It
is blind to a failure shape that only shows up when the *order* chunks
unlock in matters - a stall caused by which chunk the random walk happened
to reach first, not by any single quest's own gates. `run_chunkman`
(`runs/completion.py`) walks the real `neighbours.py` eligibility mechanism
end to end, so it can see that shape where the scanner structurally cannot.

**The starting section is seeded, not derived - and this was found the hard
way.** The first version of this test's own discovery run got stuck on step
0, immediately after unlocking chunk `12850` (Lumbridge) alone: none of its
own sections are reachable from nothing, and none of its neighbours'
declared connections target section `0` (the one every unlocked chunk gets
for free) either. Confirmed by tracing `neighbours._qualifying_edge`
directly - not a chunksim defect, but a real property of the `Connect`
graph, which only ever describes walking between already-reachable places
and has no vocabulary for "the game teleports you into a specific section."
`run_chunkman`'s `start_section` parameter (default `"1"`, matching where a
fresh account is actually placed) exists precisely for this - see its own
docstring for the confirmed pool this produces: `{12594, 12849, 12851,
13106}`, the four grid neighbours of `12850`, each via a declared
connection into `12850-1`.

**It finishes.** An earlier version of this file pinned a run that stuck at 298
of the export's chunks, with no Sailing challenge ever valid. The quest jumps
and object links (`derive/quest_jumps.py`, `derive/object_links.py`) are what
came of that, and the run now unlocks every rollable chunk and reaches every
boss. What it leaves undone is pinned below, and has not been investigated.

**The whole run is the C++ engine's**, at two and a half minutes against twenty
for the Python it was ported from; the two gave the same outcome, step for step,
when both were run. The small cases above it hold the Python reference.
"""

from __future__ import annotations

from typing import Any

import pytest

from chunksim import _engine
from chunksim.model.chunkinfo import ChunkInfo
from chunksim.runs import completion
from chunksim.runs.completion import AUTO_COMPLETE_CATEGORIES, LocationSummonedBoss, run_chunkman


class TestChunkmanLoop:
    """`run_chunkman` against small, hand-built graphs - the real export's
    own outcome is covered by the pinned regression test below.

    **Numeric chunk ids throughout - explicitly not letters.**
    `challenges.contains_sections`/`_chunk_reachable` parse a chunk-section
    reference as `NUM-SECTION`; a letter id like `"A-1"` never matches that
    pattern and silently falls into the bare-literal-membership branch
    instead, so a fixture using letters can pass or fail for reasons that
    have nothing to do with what it claims to test. This exact mistake was
    made and fixed earlier in `test_quest_step_cycles.py` - worth repeating
    the guardrail here rather than relearning it.
    """

    def test_auto_complete_marks_a_valid_task_done_and_it_stays_done(self) -> None:
        """The step this file exists to defend: completing isn't a no-op,
        and a completed task is never re-completed or un-done on a later
        step. Two chunks, both reachable, so the run also ends `COMPLETE`
        rather than `STUCK` - the simplest possible non-stuck shape."""
        info = ChunkInfo(
            {
                "sections": {"1": {"1": []}, "2": {"1": ["1-1"]}},
                "chunks": {"1": {"Sections": {"1": {}}}, "2": {"Sections": {"1": {}}}},
                "challenges": {"Crafting": {"Make a thing": {}}},
            }
        )
        outcome = run_chunkman(info, {}, start_chunk_id="1", start_section="1", seed=1)

        assert outcome.stuck is False
        assert outcome.every_chunk_unlocked is True
        assert outcome.steps[0].newly_completed == {"Crafting": ["Make a thing"]}
        assert outcome.final_state.completed_challenges["Crafting"] == {"Make a thing": True}
        # Never re-completed on a later step, once it's already done.
        assert all("Make a thing" not in step.newly_completed.get("Crafting", []) for step in outcome.steps[1:])

    def test_a_pool_that_empties_ends_the_run_stuck(self) -> None:
        """A third, unreachable "island" chunk keeps the run from ever
        completing - the pool empties once `1` and `2` are both unlocked,
        and the run stops there rather than looping forever."""
        info = ChunkInfo(
            {
                "sections": {"1": {"1": []}, "2": {"1": ["1-1"]}, "99": {"1": []}},
                "chunks": {
                    "1": {"Sections": {"1": {}}},
                    "2": {"Sections": {"1": {}}},
                    "99": {"Sections": {"1": {}}},
                },
                "challenges": {},
            }
        )
        outcome = run_chunkman(info, {}, start_chunk_id="1", start_section="1", seed=1)

        assert outcome.stuck is True
        assert outcome.every_chunk_unlocked is False
        assert outcome.steps[-1].chunk_id is None
        assert outcome.steps[-1].pool_size_before_roll == 0
        assert set(outcome.final_unlocked) == {"1", "2"}
        assert any(step.chunk_id == "2" for step in outcome.steps)

    def test_a_pool_that_exhausts_every_section_ends_the_run_complete(self) -> None:
        """The success shape: every `chunk_info.sections` entry unlocked,
        `stuck` false."""
        info = ChunkInfo(
            {
                "sections": {"1": {"1": []}, "2": {"1": ["1-1"]}, "3": {"1": ["2-1"]}},
                "chunks": {
                    "1": {"Sections": {"1": {}}},
                    "2": {"Sections": {"1": {}}},
                    "3": {"Sections": {"1": {}}},
                },
                "challenges": {},
            }
        )
        outcome = run_chunkman(info, {}, start_chunk_id="1", start_section="1", seed=1)

        assert outcome.stuck is False
        assert outcome.every_chunk_unlocked is True
        assert set(outcome.final_unlocked) == {"1", "2", "3"}

    def test_a_boss_never_placed_in_any_unlocked_chunk_is_reported_missing(self) -> None:
        info = ChunkInfo(
            {
                "sections": {"1": {"1": []}, "2": {"1": ["1-1"]}},
                "chunks": {"1": {"Sections": {"1": {}}}, "2": {"Sections": {"1": {}}}},
                "challenges": {},
                "codeItems": {"bossMonsters": {"Some Boss": True}},
            }
        )
        outcome = run_chunkman(info, {}, start_chunk_id="1", start_section="1", seed=1)

        assert outcome.bosses_missing == ("Some Boss",)

    def test_a_location_summoned_boss_is_granted_once_its_chunk_is_reachable(self) -> None:
        """`_auto_grant_summoned_bosses`'s own shape, exercised through a
        full run: a boss with no chunk-resident `Monster` entry at all
        becomes available the moment its registered chunk/section is
        reachable, via `manual_monsters` - see
        `KNOWN_LOCATION_SUMMONED_BOSSES`'s own comment for why. Monkeypatch
        the registry to a synthetic entry rather than relying on the real
        `The Mimic` one, so this stays a mechanism test."""
        info = ChunkInfo(
            {
                "sections": {"1": {"1": []}, "2": {"1": ["1-1"]}},
                "chunks": {"1": {"Sections": {"1": {}}}, "2": {"Sections": {"1": {}}}},
                "challenges": {},
                "codeItems": {"bossMonsters": {"Cave Beast": True}},
            }
        )
        synthetic = (LocationSummonedBoss(monster="Cave Beast", chunk="1", section="1"),)
        with pytest.MonkeyPatch.context() as monkeypatch:
            monkeypatch.setattr(completion, "KNOWN_LOCATION_SUMMONED_BOSSES", synthetic)
            outcome = run_chunkman(info, {}, start_chunk_id="1", start_section="1", seed=1)

        assert outcome.bosses_missing == ()
        assert outcome.final_state.manual_monsters.get("Monsters") == {"Cave Beast": True}

    def test_a_summoned_boss_never_reached_stays_missing(self) -> None:
        """The registry itself, unpatched: a chunk the run's own pool never
        includes leaves the boss ungranted, same as an ordinary
        chunk-resident one."""
        info = ChunkInfo(
            {
                "sections": {"1": {"1": []}, "2": {"1": ["1-1"]}},
                "chunks": {"1": {"Sections": {"1": {}}}, "2": {"Sections": {"1": {}}}},
                "challenges": {},
                "codeItems": {"bossMonsters": {"The Mimic": True}},
            }
        )
        outcome = run_chunkman(info, {}, start_chunk_id="1", start_section="1", seed=1)

        assert outcome.bosses_missing == ("The Mimic",)

    def test_auto_complete_categories_include_sailing_and_combat_not_nonskill(self) -> None:
        """The two scope decisions actually discussed with the user, not
        assumed - see the module docstring on `AUTO_COMPLETE_CATEGORIES`
        for why Nonskill is excluded and Sailing/Combat are not."""
        assert "Sailing" in AUTO_COMPLETE_CATEGORIES
        assert "Combat" in AUTO_COMPLETE_CATEGORIES
        assert "Nonskill" not in AUTO_COMPLETE_CATEGORIES


@pytest.mark.real_export
@pytest.mark.real_cache
@pytest.mark.slow
def test_chunkman_unlocks_the_whole_export(real_export: ChunkInfo, real_payload: dict[str, Any]) -> None:
    """The regression guard: a stall here is a dead end in the world, and
    `rejected_neighbours` says which chunks it stopped short of and why."""
    outcome = _engine.run_completion(_engine.chunk_info(real_export.data), real_payload["rules"])

    assert outcome["stuck"] is False, outcome["rejected_neighbours"]
    assert outcome["every_chunk_unlocked"] is True
    assert outcome["bosses_missing"] == []
    # Nothing valid was left undone, quest steps aside.
    assert {row["category"] for row in outcome["category_tallies"] if row["gap"] > 0} == {"Quest"}

    # The remainder: one quest, and the combat achievements with the six tier
    # diaries that count them.
    assert outcome["quests_incomplete"] == ["Shield of Arrav"]
    assert {name.split("|~")[0] for name in outcome["diaries_incomplete"]} == {
        f"~|Combat Achievements#{tier}" for tier in ("Easy", "Medium", "Hard", "Elite", "Master", "Grandmaster")
    }
    assert outcome["combat_achievements_incomplete"]
