"""Tests for the slayer rate model.

The first test is the load-bearing one: the two-task master is worked through
by hand, so the weighting is pinned by arithmetic rather than by whatever the
code happens to do.
"""

from __future__ import annotations

from typing import Any

import pytest

from chunksim.costing.levels import TaskGate
from chunksim.costing.slayer import MasterRate, TaskRate

from chunksim.model.chunkinfo import ChunkInfo
from chunksim.costing.heuristics import (
    DEFAULT_SLAYER_XP_PER_HOUR,
    streak_factor,
    Heuristics,
    Rate,
    SlayerTask,
    Superior,
)
from chunksim.costing.slayer import (
    best_modelled_candidate,
    MasterRate,
    SheetFormatError,
    best_master,
    master_rates,
    parse_mob_data,
    parse_task_lengths,
    superior_rolls_per_hour,
    superior_spawns_per_hour,
    superior_table_items,
    task_kills_per_hour,
    task_monsters,
)

_CSV = (
    '"Task","Fixed Variables Monster Variant","XP/Kill","Raw Kills/Hour",'
    '"Raw XP/Hour","Data Quality"\n'
    '"Abberant Spectre","Aberrant Spectre (Slayer Tower)","115.01","240","27601.6","4"\n'
    '"Abberant Spectre","Aberrant Spectre (Stronghold)","106.07","340","36062.7","3"\n'
    '"Bloodveld","Bloodveld (Catacombs)","150.00","300","45000.0","5"\n'
)


def _info(**data: Any) -> ChunkInfo:
    return ChunkInfo(data)


def _heuristics(*, master: str = "M", **tasks: SlayerTask) -> Heuristics:
    """A per-master slayer table. Every master in a fixture shares it, so a
    test naming two masters does not have to restate the rates."""
    table = {name.replace("_", " "): rate for name, rate in tasks.items()}
    return Heuristics(slayer=_everywhere(table))


def _everywhere(table: dict[str, SlayerTask]) -> dict[str, dict[str, SlayerTask]]:
    return {name: dict(table) for name in _FIXTURE_MASTERS}


#: Every master a fixture here names. `master_rates` requires the reachable
#: set rather than defaulting it, so a test that does not care about the NPC
#: gate says so by passing all of them.
_FIXTURE_MASTERS = frozenset(
    {"M", "Slow", "Fast", "Duradel", "Konar quo Maten", "Krystilia"}
)


def test_the_rate_is_the_time_weighted_mean() -> None:
    # Worked by hand. Task A: weight 1, 100 kills at 10 xp over 100/100 = 1h.
    # Task B: weight 3, 100 kills at 20 xp over 100/50 = 2h.
    #   P(A)=0.25 P(B)=0.75
    #   E[xp]    = 0.25*1000 + 0.75*2000 = 1750
    #   E[hours] = 0.25*1    + 0.75*2    = 1.75
    #   rate     = 1750 / 1.75 = 1000
    info = _info(slayerMasterTasks={"Duradel": {"A": {"Weight": 1}, "B": {"Weight": 3}}})
    heuristics = _heuristics(
        A=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        B=SlayerTask(mean_count=100, xp_per_kill=20, kills_per_hour=50),
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={},
        levels={"Slayer": 99},
    )[0]

    assert rate.xp_per_hour == pytest.approx(1000.0)
    assert rate.coverage == 1.0


def test_a_plain_mean_of_rates_would_give_a_different_answer() -> None:
    # The same two tasks. Weighted mean of the per-task rates is
    # 0.25*1000 + 0.75*1000 = 1000 here only because they coincide, so use a
    # pair where they don't: A is 10 xp/kill at 100 kph = 1000 xp/hr, B is
    # 20 xp/kill at 50 kph = 1000 xp/hr... both 1000. Make B slower instead.
    #   A: weight 1, 100 kills, 10 xp, 100 kph -> 1000 xp/hr, 1h
    #   B: weight 1, 100 kills, 10 xp,  25 kph ->  250 xp/hr, 4h
    # Plain mean of rates: (1000 + 250) / 2 = 625.
    # Time-weighted:  (1000+1000)/2 / (1+4)/2 = 1000 / 2.5 = 400.
    # 400 is right: over two assignments you earn 2000 xp across 5 hours.
    info = _info(slayerMasterTasks={"M": {"A": {"Weight": 1}, "B": {"Weight": 1}}})
    heuristics = _heuristics(
        A=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        B=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=25),
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={}
    )[0]

    assert rate.xp_per_hour == pytest.approx(400.0)
    assert rate.xp_per_hour != pytest.approx(625.0)


def test_a_task_above_the_players_slayer_level_is_excluded() -> None:
    info = _info(
        slayerMasterTasks={"M": {"A": {"Weight": 1}, "B": {"Weight": 1, "Level": 85}}}
    )
    heuristics = _heuristics(
        A=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        B=SlayerTask(mean_count=100, xp_per_kill=99, kills_per_hour=100),
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={},
        levels={"Slayer": 50},
    )[0]

    # B is never offered at all, so it is not a skip and not a cost - it
    # simply never comes up. Coverage is of what *is* offered.
    assert [task.task for task in rate.tasks] == ["A"]
    assert rate.offered == 0.5
    assert rate.coverage == 1.0
    assert rate.skip_rate == 0.0


def test_a_task_whose_quest_is_not_done_is_excluded() -> None:
    info = _info(
        slayerMasterTasks={
            "M": {
                "A": {"Weight": 1},
                "B": {"Weight": 1, "Tasks": {"~|Priest in Peril|~ Complete the quest": "Quest"}},
            }
        }
    )
    heuristics = _heuristics(
        A=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        B=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={}
    )[0]

    assert [task.task for task in rate.tasks] == ["A"]


def test_an_unreachable_task_drops_out_and_coverage_falls() -> None:
    # Coverage is the honest measure of how much the renormalisation flatters
    # a sparse map - see the module docstring.
    info = _info(
        slayerMasterTasks={"M": {"Bats": {"Weight": 3}, "Bears": {"Weight": 1}}},
        slayerMonsters={"Bat": 1, "Bear": 1},
    )
    heuristics = _heuristics(
        Bats=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        Bears=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset({"Bear"}), valid={},
        levels={},
    )[0]

    assert [task.task for task in rate.tasks] == ["Bears"]
    assert rate.coverage == 0.25


def test_an_unpriced_task_is_folded_in_at_the_poor_default() -> None:
    # Excluding it flattered whoever had the most gaps: a master's rate is a
    # mixture over what it assigns, so dropping half of it silently
    # reweighted the rest.
    info = _info(slayerMasterTasks={"M": {"A": {"Weight": 1}, "B": {"Weight": 1}}})
    heuristics = _heuristics(A=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100))

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={}
    )[0]

    assert sorted(task.task for task in rate.tasks) == ["A", "B"]
    assert [task.defaulted for task in rate.tasks if task.task == "B"] == [True]
    # A alone is 1,000 xp/hr; B comes in at the 7,000 default, so the mixture
    # lands between the two rather than pretending B is not assigned.
    assert 1_000 < rate.xp_per_hour < DEFAULT_SLAYER_XP_PER_HOUR


def test_a_defaulted_task_takes_a_typical_assignment_length() -> None:
    # Nothing is known about how long it takes, so it gets the master's own
    # typical length - assuming a duration too would be a second invention.
    info = _info(slayerMasterTasks={"M": {"A": {"Weight": 1}, "B": {"Weight": 1}}})
    heuristics = _heuristics(A=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=50))

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={}
    )[0]
    defaulted = next(task for task in rate.tasks if task.defaulted)

    assert defaulted.hours == pytest.approx(2.0)  # A is 100/50 = 2h
    assert defaulted.xp / defaulted.hours == pytest.approx(DEFAULT_SLAYER_XP_PER_HOUR)


def test_a_master_with_nothing_assignable_is_reported_at_zero() -> None:
    # Zero rather than absent, so a caller can tell "cannot train here" from
    # "no such master". Nothing *assignable* - an assignable task with no
    # data is defaulted rather than dropped.
    info = _info(
        slayerMasterTasks={"M": {"A": {"Weight": 1, "Level": 90}}},
    )

    rates = master_rates(
        info,
        Heuristics(),
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={},
        levels={"Slayer": 3},
    )

    assert rates[0].xp_per_hour == 0.0
    assert best_master(rates) is None


def test_the_fastest_master_is_chosen() -> None:
    info = _info(
        slayerMasterTasks={"Slow": {"A": {"Weight": 1}}, "Fast": {"B": {"Weight": 1}}}
    )
    heuristics = _heuristics(
        A=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        B=SlayerTask(mean_count=100, xp_per_kill=50, kills_per_hour=100),
    )

    chosen = best_master(
        master_rates(
            info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={},
            levels={},
        )
    )

    assert chosen is not None and chosen.master == "Fast"


# --- the spreadsheet -------------------------------------------------------


def test_parse_mob_data_keeps_the_best_variant() -> None:
    parsed = parse_mob_data(_CSV)

    # Two Aberrant Spectre rows; the higher Raw XP/Hour wins, because a
    # player picking where to kill a task picks the fast place.
    assert parsed["abberant spectre"].kills_per_hour == 340.0
    assert parsed["abberant spectre"].xp_per_kill == 106.07


def test_the_sheets_misspelling_is_preserved_for_joining() -> None:
    # The sheet really does say "Abberant". The join is by normalised name,
    # so the typo has to survive parsing to be matched against.
    assert "abberant spectre" in parse_mob_data(_CSV)


def test_a_renamed_column_fails_loudly() -> None:
    # A restructured sheet must not quietly price every task at zero.
    renamed = _CSV.replace("Raw Kills/Hour", "Kills Per Hour")

    with pytest.raises(SheetFormatError, match="Raw Kills/Hour"):
        parse_mob_data(renamed)


def test_rows_without_usable_numbers_are_skipped() -> None:
    parsed = parse_mob_data(
        '"Task","XP/Kill","Raw Kills/Hour"\n"Ghost","","120"\n"Imp","5","0"\n"Rat","3","60"\n'
    )

    assert set(parsed) == {"rat"}


def test_a_task_with_no_rate_data_is_counted_apart_from_unreachable_ones() -> None:
    # The distinction that matters: `coverage` is a fact about the map,
    # `unpriced` is a hole in the config, and conflating them reported "27%
    # reachable" for a master whose tasks were nearly all reachable.
    info = _info(
        slayerMasterTasks={"M": {"Known": {"Weight": 5}, "Unknown": {"Weight": 5}}}
    )
    heuristics = _heuristics(
        Known=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100)
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={}
    )[0]

    # Both halves are assignable, so coverage is full; half of it is a
    # guess, which is what `unpriced` is for. The two are orthogonal.
    assert rate.coverage == 1.0
    assert rate.unpriced == 0.5


def test_an_unreachable_task_is_not_counted_as_unpriced() -> None:
    info = _info(
        slayerMasterTasks={"M": {"Bats": {"Weight": 5}, "Bears": {"Weight": 5}}},
        slayerMonsters={"Bat": 1, "Bear": 1},
    )
    heuristics = _heuristics(
        Bats=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        Bears=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset({"Bear"}), valid={},
        levels={},
    )[0]

    assert rate.coverage == 0.5
    assert rate.unpriced == 0.0


def test_a_prerequisite_is_checked_in_its_own_category() -> None:
    # `Tasks` maps a name to its *category*, and the category was being
    # thrown away: every prerequisite was looked up under `Quest`, so
    # Krystilia's `Magic axes` (a Thieving unlock) could never be assigned.
    info = _info(
        slayerMasterTasks={
            "M": {
                "Magic axes": {
                    "Weight": 1,
                    "Tasks": {"Unlock the ~|door (Magic axe hut)|~": "Thieving"},
                }
            }
        }
    )
    heuristics = _heuristics(
        Magic_axes=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100)
    )

    granted = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={"Thieving": {"Unlock the ~|door (Magic axe hut)|~": True}},
        levels={},
    )[0]
    refused = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={"Quest": {"Unlock the ~|door (Magic axe hut)|~": True}},
        levels={},
    )[0]

    assert [task.task for task in granted.tasks] == ["Magic axes"]
    assert refused.tasks == ()


def test_a_quest_prerequisite_may_be_a_single_step() -> None:
    # `Desert Treasure I 7c1`, not `Complete the quest` - so the lookup has
    # to be by name rather than by matching a completion entry.
    info = _info(
        slayerMasterTasks={
            "M": {
                "Dust devils": {
                    "Weight": 1,
                    "Tasks": {"~|Desert Treasure I|~ 7c1": "Quest"},
                }
            }
        }
    )
    heuristics = _heuristics(
        Dust_devils=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100)
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={"Quest": {"~|Desert Treasure I|~ 7c1": True}},
        levels={},
    )[0]

    assert [task.task for task in rate.tasks] == ["Dust devils"]


def test_an_entrys_chunks_gate_is_honoured() -> None:
    info = _info(slayerMasterTasks={"M": {"Jellies": {"Weight": 1, "Chunks": ["1234"]}}})
    heuristics = _heuristics(
        Jellies=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100)
    )
    kwargs: dict[str, Any] = {
        "reachable_masters": _FIXTURE_MASTERS,
        "reachable_monsters": frozenset(),
        "valid": {},
        "levels": {},
    }

    assert master_rates(info, heuristics, unlocked={"1234": True}, **kwargs)[0].tasks
    assert master_rates(info, heuristics, unlocked={"9999": True}, **kwargs)[0].tasks == ()


def test_a_skills_requirement_is_honoured() -> None:
    info = _info(
        slayerMasterTasks={"M": {"Aviansies": {"Weight": 1, "Skills": {"Agility": 60}}}}
    )
    heuristics = _heuristics(
        Aviansies=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100)
    )

    met = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={"Agility": 70}
    )[0]
    unmet = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={"Agility": 40}
    )[0]

    assert met.tasks and unmet.tasks == ()


def test_a_fractional_weight_counts() -> None:
    # Konar splits a task across locations and gives each a third of the
    # weight (1.67). An `isinstance(x, int)` test dropped all 93 of her tasks.
    info = _info(
        slayerMasterTasks={
            "Konar quo Maten": {
                "Aberrant spectres - Catacombs": {"Weight": 1.67},
                "Aberrant spectres - Slayer Tower": {"Weight": 1.67},
            }
        }
    )
    heuristics = Heuristics(
        slayer=_everywhere(
            {
                "Aberrant spectres - Catacombs": SlayerTask(100, 10, 100),
                "Aberrant spectres - Slayer Tower": SlayerTask(100, 10, 100),
            }
        )
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={}
    )[0]

    assert len(rate.tasks) == 2
    assert rate.coverage == pytest.approx(1.0)


_LENGTHS = (
    '"Duradel Tasks","Min","Max","eMin","eMax",'
    '"Konar Tasks","Location","Min","Max","eMin","eMax",'
    '"Krystilia Tasks","Min","Max","eMin","eMax"\n'
    '"Abyssal Demon","130","200","200","250",'
    '"Abyssal Demon","Catacombs","120","170","200","250",'
    '"Abyssal Demons","75","125","200","250"\n'
    '"Jelly","120","170","","",'
    '"","","","","","",'
    '"Jelly","100","150","",""\n'
)


def test_task_lengths_are_read_per_master() -> None:
    # Flattening looks harmless and is not: the sheet writes Duradel's row
    # `Abyssal Demon` and Krystilia's `Abyssal Demons`, so a flat table keeps
    # both and every master matches whichever spelling looks closest.
    lengths = parse_task_lengths(_LENGTHS)

    assert lengths["Duradel"]["abyssal demon"].mean_count == 165.0
    assert lengths["Krystilia"]["abyssal demons"].mean_count == 100.0
    assert lengths["Krystilia"]["jelly"].mean_count == 125.0


def test_the_extra_location_column_does_not_shift_the_numbers() -> None:
    # Konar's group is a column wider than the others, so the Min/Max labels
    # are found inside each group rather than at a fixed offset.
    assert parse_task_lengths(_LENGTHS)["Konar"]["abyssal demon"].mean_count == 145.0


def test_extended_sizes_are_read_where_they_exist() -> None:
    lengths = parse_task_lengths(_LENGTHS)

    assert lengths["Duradel"]["abyssal demon"].extended_count == 225.0
    # Most tasks have none, and an absent one is 0.0 rather than a guess.
    assert lengths["Duradel"]["jelly"].extended_count == 0.0


def test_a_task_uses_its_ordinary_size_unless_extended_is_set() -> None:
    ordinary = SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100, extended_count=225)
    extended = SlayerTask(
        mean_count=100, xp_per_kill=10, kills_per_hour=100, extended_count=225, extended=True
    )

    # Extended is a paid unlock; assuming it would lengthen every task for a
    # player who has not bought it.
    assert ordinary.count == 100
    assert extended.count == 225


def test_extended_with_no_extended_size_falls_back() -> None:
    task = SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100, extended=True)

    assert task.count == 100


def test_the_extended_flag_lengthens_the_average_assignment() -> None:
    info = _info(slayerMasterTasks={"M": {"A": {"Weight": 1}}})
    plain = Heuristics(
        slayer={"M": {"A": SlayerTask(100, 10, 100, extended_count=200)}}
    )
    longer = Heuristics(
        slayer={"M": {"A": SlayerTask(100, 10, 100, extended_count=200, extended=True)}}
    )
    kwargs: dict[str, Any] = {
        "reachable_masters": _FIXTURE_MASTERS,
        "reachable_monsters": frozenset(),
        "valid": {},
        "levels": {},
    }

    assert master_rates(info, plain, **kwargs)[0].average_hours == pytest.approx(1.0)
    assert master_rates(info, longer, **kwargs)[0].average_hours == pytest.approx(2.0)


def _superior_info() -> ChunkInfo:
    return ChunkInfo(
        {
            "slayerMasterTasks": {
                "M": {"Abyssal demons": {"Weight": 1}, "Bats": {"Weight": 1}}
            },
            "slayerMonsters": {"Abyssal demon": 85, "Bat": 1},
            "codeItems": {
                "dropTables": {
                    "SuperiorDropTable+": {"Imbued heart": "1/8@1", "Dust battlestaff": "3/8@1"}
                }
            },
            "skillItems": {
                "Slayer": {"Greater abyssal demon": {"SuperiorDropTable+": {"1": "1/2"}}}
            },
        }
    )


def _superior_heuristics() -> Heuristics:
    return Heuristics(
        slayer={
            "M": {
                "Abyssal demons": SlayerTask(100, 10, 100),
                "Bats": SlayerTask(100, 10, 100),
            }
        },
        superiors={
            "Greater abyssal demon": Superior("Greater abyssal demon", "Abyssal demon", 1 / 200)
        },
    )


def test_superior_rolls_aggregate_over_a_masters_whole_task_list() -> None:
    # Half the assignments are abyssal demons; each is 100 kills at 1/200
    # supers, and each super rolls the table at 1/2. So per assignment:
    #   0.5 * 100 * (1/200) * (1/2) = 0.125 rolls
    # An assignment takes 100/100 = 1h, so 0.125 rolls an hour.
    rate = master_rates(
        _superior_info(),
        _superior_heuristics(),
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset({"Abyssal demon", "Bat"}),
        valid={},
        levels={},
    )[0]

    rolls = superior_rolls_per_hour(rate, _superior_info(), _superior_heuristics())

    assert rolls == pytest.approx(0.125)


def test_a_task_with_no_superior_contributes_nothing() -> None:
    # Bats have no superior, so they dilute the rate rather than adding to
    # it - which is exactly right, that time is spent not seeing supers.
    info = _superior_info()
    heuristics = _superior_heuristics()
    only_bats = ChunkInfo({**info.data, "slayerMasterTasks": {"M": {"Bats": {"Weight": 1}}}})

    rate = master_rates(
        only_bats,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset({"Bat"}),
        valid={},
        levels={},
    )[0]

    assert superior_rolls_per_hour(rate, only_bats, heuristics) == 0.0


def test_the_shared_table_is_read_with_its_shares() -> None:
    shares = superior_table_items(_superior_info())

    assert shares == {"Imbued heart": pytest.approx(1 / 8), "Dust battlestaff": pytest.approx(3 / 8)}


def test_a_plural_task_finds_its_singular_monster() -> None:
    # `rstrip("s")` lived here too and read `Jellies` as `jellie`, so
    # Krystilia's jelly task matched no monster, found no superior, and
    # contributed nothing at all to her superior rate.
    info = ChunkInfo(
        {
            "slayerMasterTasks": {"M": {"Jellies": {"Weight": 1}}},
            "slayerMonsters": {"Jelly": 52},
            "codeItems": {"dropTables": {"SuperiorDropTable+": {"Imbued heart": "1/8@1"}}},
            "skillItems": {"Slayer": {"Vitreous Jelly": {"SuperiorDropTable+": {"1": "1/2"}}}},
        }
    )
    heuristics = Heuristics(
        slayer={"M": {"Jellies": SlayerTask(100, 10, 100)}},
        superiors={"Vitreous Jelly": Superior("Vitreous Jelly", "Jelly", 1 / 200)},
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset({"Jelly"}), valid={}, levels={}
    )[0]

    assert superior_rolls_per_hour(rate, info, heuristics) > 0


def test_the_points_delta_matches_the_worked_example() -> None:
    # Two of three tasks doable, 10 points a completion, 30 a skip:
    #   (2/3)*10 - (1/3)*30 = 6.67 - 10 = -3.33 points per assignment.
    info = _info(
        slayerMasterTasks={
            "M": {
                "A": {"Weight": 1},
                "B": {"Weight": 1},
                "C": {"Weight": 1, "Chunks": ["9999"]},
            }
        }
    )
    heuristics = Heuristics(
        slayer={"M": {name: SlayerTask(100, 10, 100) for name in "ABC"}},
        master_points={"M": 10.0},
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={},
        levels={},
        unlocked={"1": True},
    )[0]

    # Milestones lift what a completion pays, so the delta is computed on
    # 10 * streak_factor() rather than a flat 10.
    assert rate.skip_rate == pytest.approx(1 / 3)
    assert rate.points_delta == pytest.approx(
        (2 / 3) * 10 * streak_factor() - (1 / 3) * 30
    )


def test_a_task_the_master_never_offers_is_not_a_skip() -> None:
    # Level- and quest-gated tasks are not offered at all, so they cost
    # nothing. Only a task you are *handed* and cannot go to costs points.
    info = _info(
        slayerMasterTasks={"M": {"A": {"Weight": 1}, "B": {"Weight": 1, "Level": 90}}}
    )
    heuristics = Heuristics(
        slayer={"M": {"A": SlayerTask(100, 10, 100), "B": SlayerTask(100, 10, 100)}},
        master_points={"M": 10.0},
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={"Slayer": 50}
    )[0]

    assert rate.offered == 0.5
    assert rate.skip_rate == 0.0
    assert rate.points_delta == pytest.approx(10.0 * streak_factor())


def test_an_unreachable_offered_task_costs_a_skip() -> None:
    info = _info(
        slayerMasterTasks={"M": {"A": {"Weight": 1}, "B": {"Weight": 1, "Chunks": ["9999"]}}}
    )
    heuristics = Heuristics(
        slayer={"M": {"A": SlayerTask(100, 10, 100), "B": SlayerTask(100, 10, 100)}},
        master_points={"M": 10.0},
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={},
        levels={},
        unlocked={"1": True},
    )[0]

    assert rate.offered == 1.0
    assert rate.skip_rate == 0.5
    assert rate.points_delta == pytest.approx(0.5 * 10.0 * streak_factor() - 0.5 * 30)


def test_the_published_point_values_are_used_by_default() -> None:
    info = _info(slayerMasterTasks={"Krystilia": {"A": {"Weight": 1}}})
    heuristics = Heuristics(slayer={"Krystilia": {"A": SlayerTask(100, 10, 100)}})

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(), valid={}, levels={}
    )[0]

    # 25 base, lifted by the streak milestones.
    assert rate.points_per_task == pytest.approx(25.0 * streak_factor())
    assert rate.skip_cost == 30.0


def test_a_skill_requirement_is_enforced_against_the_inferred_level() -> None:
    # Unknown counts as 1, which is only honest because the caller infers
    # levels from completed challenges - see `estimate.infer_levels`.
    info = _info(
        slayerMasterTasks={
            "M": {"Basilisks": {"Weight": 8, "Level": 15, "Skills": {"Defence": 20}}}
        }
    )
    heuristics = Heuristics(slayer={"M": {"Basilisks": SlayerTask(100, 10, 100)}})

    met = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={},
        levels={"Slayer": 45, "Defence": 99},
    )[0]
    short = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset(),
        valid={},
        levels={"Slayer": 45, "Defence": 3},
    )[0]

    assert met.offered == 1.0
    assert short.offered == 0.0


def test_superior_spawns_and_table_rolls_are_different_rates() -> None:
    # A superior appears about 1 in 200 kills; it then rolls the shared table
    # only some of the time. Reporting one as the other is off by the table
    # rate - on the real map, 1.9h against 163h.
    info = _superior_info()
    heuristics = _superior_heuristics()
    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset({"Abyssal demon", "Bat"}),
        valid={},
        levels={},
    )[0]

    spawns = superior_spawns_per_hour(rate, info, heuristics)
    rolls = superior_rolls_per_hour(rate, info, heuristics)

    # Half the assignments are abyssal demons, 100 kills at 1/200 supers over
    # 1h: 0.25 supers an hour. The fixture's table rate is 1/2, so half of
    # those roll it.
    assert spawns == pytest.approx(0.25)
    assert rolls == pytest.approx(spawns / 2)


class TestHoursToBeAssignedExcludesTheTaskItself:
    """`MasterRate.hours_to_be_assigned` - see its own docstring for the
    double-count this replaced. Worked by hand, the same way the module's
    first test is."""

    @staticmethod
    def _rate(task: str, weight: float, mean_count: float, kills_per_hour: float) -> TaskRate:
        return TaskRate(
            task=task, weight=weight, mean_count=mean_count, xp_per_kill=1.0,
            kills_per_hour=kills_per_hour,
        )

    def test_the_wait_is_downtime_alone_not_wait_plus_the_task(self) -> None:
        # Vannaka: Gargoyles weight 1, Bats weight 9 - P(Gargoyles) = 0.1.
        # Gargoyles' own hours (100/20 = 5h) must not enter the average an
        # old version blended across every task including the one being
        # waited for; only Bats (100/100 = 1h) is "other" here.
        # downtime = (1 - 0.1) / 0.1 * 1h = 9h.
        master = MasterRate(
            master="Vannaka",
            xp_per_hour=1.0,
            tasks=(
                self._rate("Gargoyles", weight=1.0, mean_count=100.0, kills_per_hour=20.0),
                self._rate("Bats", weight=9.0, mean_count=100.0, kills_per_hour=100.0),
            ),
        )

        assert master.hours_to_be_assigned("Gargoyles") == pytest.approx(9.0)

    def test_a_certain_task_has_no_downtime(self) -> None:
        """`P(task) = 1` (nothing else is ever assigned) has no *other* task
        to average, so there is nothing to wait through - `0.0`, not a
        division by an empty weight."""
        master = MasterRate(
            master="M",
            xp_per_hour=1.0,
            tasks=(self._rate("Gargoyles", weight=1.0, mean_count=100.0, kills_per_hour=20.0),),
        )

        assert master.hours_to_be_assigned("Gargoyles") == pytest.approx(0.0)

    def test_an_unassignable_task_has_no_answer(self) -> None:
        master = MasterRate(
            master="M",
            xp_per_hour=1.0,
            tasks=(self._rate("Bats", weight=1.0, mean_count=100.0, kills_per_hour=100.0),),
        )

        assert master.hours_to_be_assigned("Gargoyles") is None

    def test_average_hours_itself_is_unchanged(self) -> None:
        """The blend across *every* task, `Gargoyles` included, is still what
        `xp_per_hour` wants - only the task-specific wait excludes it now."""
        master = MasterRate(
            master="Vannaka",
            xp_per_hour=1.0,
            tasks=(
                self._rate("Gargoyles", weight=1.0, mean_count=100.0, kills_per_hour=20.0),
                self._rate("Bats", weight=9.0, mean_count=100.0, kills_per_hour=100.0),
            ),
        )

        assert master.average_hours == pytest.approx((1 * 5.0 + 9 * 1.0) / 10)


class TestTaskKillsPerHourPrefersAModel:
    """`task_kills_per_hour` - see the module docstring for why a modelled
    rate outranks the spreadsheet's once one exists."""

    _INFO = _info(
        codeItems={"slayerTasks": {"Hydras": {"Hydra": True, "Alchemical Hydra": True}}}
    )

    def test_a_reachable_dps_rate_wins_over_the_scrape(self) -> None:
        heuristics = Heuristics(monsters={"Alchemical Hydra": Rate(35.4, source="dps")})

        got = task_kills_per_hour(
            self._INFO, heuristics, "Hydras", frozenset({"Alchemical Hydra"}), 100.0
        )

        assert got == pytest.approx(35.4)

    def test_the_fastest_reachable_candidate_wins(self) -> None:
        """`Hydras` covers both variants; a player clearing the task for real
        kills whichever is quicker, so the model does too."""
        heuristics = Heuristics(
            monsters={
                "Hydra": Rate(200.0, source="dps"),
                "Alchemical Hydra": Rate(35.4, source="dps"),
            }
        )

        got = task_kills_per_hour(
            self._INFO,
            heuristics,
            "Hydras",
            frozenset({"Hydra", "Alchemical Hydra"}),
            100.0,
        )

        assert got == pytest.approx(200.0)

    def test_an_unreachable_candidate_is_not_offered(self) -> None:
        heuristics = Heuristics(monsters={"Alchemical Hydra": Rate(35.4, source="dps")})

        got = task_kills_per_hour(self._INFO, heuristics, "Hydras", frozenset(), 100.0)

        assert got == pytest.approx(100.0)

    def test_a_non_dps_rate_does_not_count_as_modelled(self) -> None:
        """An MMG-scraped or defaulted monster rate is exactly the kind of
        number this exists to stop deferring to - only a real simulation,
        which takes this map's own gear into account, outranks the
        spreadsheet's task-level figure."""
        heuristics = Heuristics(monsters={"Alchemical Hydra": Rate(35.4, source="mmg:x")})

        got = task_kills_per_hour(
            self._INFO, heuristics, "Hydras", frozenset({"Alchemical Hydra"}), 100.0
        )

        assert got == pytest.approx(100.0)

    def test_no_candidate_falls_back_to_the_scrape(self) -> None:
        got = task_kills_per_hour(
            self._INFO, Heuristics(), "Hydras", frozenset({"Alchemical Hydra"}), 100.0
        )

        assert got == pytest.approx(100.0)


def test_master_rates_spends_the_modelled_task_rate() -> None:
    """The same substitution, exercised through `master_rates` end to end -
    a task's `xp_per_hour`/`hours` (and so `average_hours`, the wait-time
    input) move with the modelled rate rather than staying pinned to the
    scrape."""
    info = _info(
        slayerMasterTasks={"M": {"Hydras": {"Weight": 1}}},
        codeItems={"slayerTasks": {"Hydras": {"Alchemical Hydra": True}}},
    )
    heuristics = Heuristics(
        slayer=_everywhere(
            {"Hydras": SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100)}
        ),
        monsters={"Alchemical Hydra": Rate(200.0, source="dps")},
    )

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=_FIXTURE_MASTERS,
        reachable_monsters=frozenset({"Alchemical Hydra"}),
        valid={},
        levels={},
    )[0]

    # 100 kills at 200/hr is 0.5h, not the scrape's 1h - `xp_per_hour` moves
    # from 1,000 to 2,000 with it.
    assert rate.xp_per_hour == pytest.approx(2000.0)


def test_task_monsters_reads_the_exports_own_list() -> None:
    """`codeItems.slayerTasks` is the authoritative task-to-monster mapping."""
    info = _info(
        codeItems={
            "slayerTasks": {
                "Dwarves": {
                    "Dwarf": True,
                    "Black Guard Berserker": True,
                    "Chaos dwarf": True,
                }
            }
        }
    )

    assert task_monsters(info, "Dwarves") == {
        "Dwarf",
        "Black Guard Berserker",
        "Chaos dwarf",
    }


def test_it_finds_monsters_no_stemming_could_reach() -> None:
    """A Black Guard is a dwarf task and shares no word with `Dwarves`.

    This is why the word match it replaced could not work in principle, not
    merely in the cases that happened to fail.
    """
    info = _info(
        codeItems={"slayerTasks": {"Dwarves": {"Black Guard Berserker": True}}},
        slayerMonsters={"Black Guard Berserker": 1},
    )

    assert "Black Guard Berserker" in task_monsters(info, "Dwarves")


def test_it_does_not_over_match_the_way_a_word_search_did() -> None:
    """`Wolves` is the seven real ones, not every monster with `wolf` in it.

    Searching the whole drop table gave eleven, including the Gauntlet's
    Crystalline Wolf, which is not a wolf anyone gets sent to.
    """
    info = _info(
        codeItems={"slayerTasks": {"Wolves": {"Wolf": True, "Ice wolf": True}}},
        drops={"Wolf": {}, "Ice wolf": {}, "Crystalline Wolf": {}},
    )

    assert task_monsters(info, "Wolves") == {"Wolf", "Ice wolf"}


def test_konars_location_is_dropped_to_find_the_category() -> None:
    """`Aberrant spectres - Slayer Tower` is not itself a category key.

    The monster is the same one wherever it stands; the location gate is the
    entry's own `Chunks` requirement, which `_is_reachable` reads separately.
    """
    info = _info(
        codeItems={"slayerTasks": {"Aberrant spectres": {"Aberrant spectre": True}}}
    )

    assert task_monsters(info, "Aberrant spectres - Slayer Tower") == {
        "Aberrant spectre"
    }


def test_an_unlisted_task_falls_back_to_the_word_match() -> None:
    """`Warped creatures` is the one name the list does not carry.

    Returning nothing would read as "this task has no monsters", which
    `_is_reachable` treats as no opinion rather than as unreachable - so the
    fallback keeps the two apart.
    """
    info = _info(
        codeItems={"slayerTasks": {}}, slayerMonsters={"Warped creature": 1}
    )

    assert task_monsters(info, "Warped creatures") == {"Warped creature"}


def _blockable(master: str, reachable: frozenset[str]) -> MasterRate:
    """One master, three quarters of whose list this map cannot reach - so
    every fourth assignment has to be got rid of somehow."""
    info = _info(
        slayerMasterTasks={master: {"Bats": {"Weight": 3}, "Bears": {"Weight": 1}}},
        slayerMonsters={"Bat": 1, "Bear": 1},
    )
    heuristics = _heuristics(
        Bats=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
        Bears=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100),
    )
    return master_rates(
        info,
        heuristics,
        reachable_masters=reachable,
        reachable_monsters=frozenset({"Bear"}),
        valid={},
        levels={},
    )[0]


def test_a_master_who_runs_out_of_points_is_blocked() -> None:
    """Vannaka pays 8 a task and a cancel costs 30, so three quarters of the
    list being unreachable is a balance falling every assignment. With no
    reset master anywhere, that ends in a task you can neither do nor skip.
    """
    rate = _blockable("Vannaka", frozenset({"Vannaka"}))

    assert rate.points_delta < 0
    assert rate.reset_available is False
    assert rate.blocked is True


def test_a_reachable_turael_unblocks_every_master() -> None:
    """The way out is not more points, it is a master who reassigns for the
    asking - so Turael's presence rescues a climb under someone else."""
    rate = _blockable("Vannaka", frozenset({"Vannaka", "Turael"}))

    assert rate.points_delta < 0
    assert rate.reset_available is True
    assert rate.blocked is False


def test_a_reset_master_cancels_for_free_and_so_is_never_blocked() -> None:
    """Spria pays nothing, which used to read as "cannot afford to skip" and
    gave the only master on a real cached map a negative points balance. She
    charges nothing either: her whole role is to be re-askable."""
    rate = _blockable("Spria", frozenset({"Spria"}))

    assert rate.skip_cost == 0.0
    assert rate.points_delta == 0.0
    assert rate.blocked is False


def test_the_runway_is_five_free_tasks_plus_the_banked_cancel() -> None:
    """Points start at the sixth task, so a cancel is unaffordable long
    after the per-task average says it is paid for. Vannaka's 8 a task is
    14.2 with the streak folded in, so 30 points is 2.1 tasks on top."""
    rate = _blockable("Vannaka", frozenset({"Vannaka"}))

    assert rate.tasks_before_skip == pytest.approx(5.0 + 30.0 / rate.points_per_task)


def test_a_master_with_nothing_to_cancel_needs_no_runway() -> None:
    info = _info(slayerMasterTasks={"Vannaka": {"Bears": {"Weight": 1}}}, slayerMonsters={"Bear": 1})
    heuristics = _heuristics(Bears=SlayerTask(mean_count=100, xp_per_kill=10, kills_per_hour=100))

    rate = master_rates(
        info,
        heuristics,
        reachable_masters=frozenset({"Vannaka"}),
        reachable_monsters=frozenset({"Bear"}),
        valid={},
        levels={},
    )[0]

    assert rate.skip_rate == 0.0
    assert rate.tasks_before_skip is None


def test_best_master_passes_over_a_blocked_master_for_a_slower_sound_one() -> None:
    blocked = MasterRate(master="Fast", xp_per_hour=50_000.0, points_delta=-5.0)
    sound = MasterRate(master="Slow", xp_per_hour=10_000.0, points_delta=+5.0)

    assert best_master([blocked, sound]) is sound


def test_best_master_still_answers_when_every_master_is_blocked() -> None:
    """"The only master here will lock you" is a worse answer than a sound
    master and a better one than silence."""
    fast = MasterRate(master="Fast", xp_per_hour=50_000.0, points_delta=-5.0)
    slow = MasterRate(master="Slow", xp_per_hour=10_000.0, points_delta=-5.0)

    assert best_master([fast, slow]) is fast


class TestTheMastersReachTheReport:
    """**The estimate never reads these and the report only ever did.**
    `estimate._skill_estimate` special-cases Slayer: where `best_master`
    returns a rate it builds the climb from that single distribution and
    ignores `training_options`, and where it does not there are no reachable
    masters and `rates` is empty here too. So this changes no number - what it
    changes is that ten master challenges stop printing `unpriced` about the
    one skill with a module of its own."""

    _CHALLENGES: dict[str, Any] = {
        "Receive a Slayer assignment from ~|Nieve|~ in Tree Gnome Stronghold": {
            "NPCs": ["Nieve"],
            "Level": 1,
            "Primary": True,
        },
        "Receive a Slayer assignment from ~|Duradel|~ in Shilo Village": {
            "NPCs": ["Duradel"],
            "Level": 50,
            "Primary": True,
        },
        "Slay a ~|banshee|~": {"Monsters": ["Banshee"]},
    }
    _VALID = {
        "Slayer": {
            "Receive a Slayer assignment from ~|Nieve|~ in Tree Gnome Stronghold": True,
            "Receive a Slayer assignment from ~|Duradel|~ in Shilo Village": True,
        }
    }

    def test_the_join_is_upstreams_own_npcs(self) -> None:
        """Exact where the task's own words carry a *place* as well."""
        from chunksim.costing.slayer import master_tasks

        found = master_tasks(self._CHALLENGES)

        assert set(found) == {"Nieve", "Duradel"}
        assert found["Nieve"].endswith("in Tree Gnome Stronghold")

    def test_a_band_a_master_at_upstreams_level(self) -> None:
        from chunksim.costing.slayer import methods

        rates = [
            MasterRate(master="Nieve", xp_per_hour=58_617.0),
            MasterRate(master="Duradel", xp_per_hour=57_013.0),
        ]
        found = methods(rates, self._CHALLENGES, self._VALID)["Slayer"]

        assert {(m.method, m.level) for m in found} == {("Nieve", 1), ("Duradel", 50)}
        assert {round(m.xp_per_hour) for m in found} == {58_617, 57_013}

    def test_the_provenance_is_the_models_own_self_assessment(self) -> None:
        """`MasterRate.unpriced` is the share of a master's list folded in at
        the default - a rate with a hole in it is `inferred`."""
        from chunksim.costing.gathering import CONFIRMED, INFERRED
        from chunksim.costing.slayer import methods

        rates = [
            MasterRate(master="Nieve", xp_per_hour=1.0, unpriced=0.0),
            MasterRate(master="Duradel", xp_per_hour=1.0, unpriced=0.2),
        ]
        found = {m.method: m.match for m in methods(rates, self._CHALLENGES, self._VALID)["Slayer"]}

        assert found == {"Nieve": CONFIRMED, "Duradel": INFERRED}

    def test_a_master_the_map_cannot_reach_gets_no_band(self) -> None:
        from chunksim.costing.slayer import methods

        rates = [MasterRate(master="Nieve", xp_per_hour=1.0)]
        only_duradel = {
            "Slayer": {
                "Receive a Slayer assignment from ~|Duradel|~ in Shilo Village": True
            }
        }

        assert methods(rates, self._CHALLENGES, only_duradel) == {}

    def test_a_zero_rate_is_not_a_band(self) -> None:
        from chunksim.costing.slayer import methods

        rates = [MasterRate(master="Nieve", xp_per_hour=0.0)]

        assert methods(rates, self._CHALLENGES, self._VALID) == {}

    def test_nothing_at_all_where_no_master_is_reachable(self) -> None:
        from chunksim.costing.slayer import methods

        assert methods([], self._CHALLENGES, self._VALID) == {}

    def test_it_is_wired_in(self) -> None:
        import pathlib

        from chunksim.costing import inputs

        source = pathlib.Path(inputs.__file__).read_text(encoding="utf-8")
        assert "slayer_model.methods(" in source


class TestTheGateJoinsToTheMastersOwnKey:
    """**`Konar quo Maten` keys his 93 tasks by location**, so a gate naming
    the bare `Hydras` matched none of them: on a map where he is the only
    master, every task-gated monster's drops went unpriced and any item with a
    second route was priced by the worse one.
    """

    @staticmethod
    def _rate(task: str, weight: float = 10.0) -> TaskRate:
        return TaskRate(
            task=task,
            weight=weight,
            mean_count=100.0,
            xp_per_kill=1.0,
            kills_per_hour=100.0,
        )

    def _master(self, *tasks: str) -> MasterRate:
        return MasterRate(
            master="Konar quo Maten",
            xp_per_hour=1.0,
            tasks=tuple(self._rate(task) for task in tasks),
        )

    def test_a_location_keyed_master_is_matched_on_the_place(self) -> None:
        master = self._master(
            "Hydras - Karuulm Slayer Dungeon", "Drakes - Karuulm Slayer Dungeon"
        )
        gate = TaskGate(task="Hydras", place="Karuulm Slayer Dungeon")
        assert master.key_for(gate) == "Hydras - Karuulm Slayer Dungeon"

    def test_the_wrong_location_is_not_a_match(self) -> None:
        """**The half a prefix match would get wrong.** Being sent to the God
        Wars Dungeon is no help against a Meiyerditch bloodveld, and 23 of
        Konar's families span up to six places - so a prefix join would
        shorten the wait for an assignment that mostly does not qualify."""
        master = self._master("Bloodvelds - God Wars Dungeon")
        gate = TaskGate(task="Bloodvelds", place="Meiyerditch Laboratories")
        assert master.key_for(gate) is None

    def test_a_plain_master_still_matches_exactly(self) -> None:
        master = MasterRate(
            master="Duradel", xp_per_hour=1.0, tasks=(self._rate("Hydras"),)
        )
        gate = TaskGate(task="Hydras", place="Karuulm Slayer Dungeon")
        assert master.key_for(gate) == "Hydras"

    def test_a_sub_area_in_the_gate_still_matches(self) -> None:
        """`taskUnlocks` writes `Slayer Tower#Basement` where a master's key
        writes `Slayer Tower`."""
        master = self._master("Abyssal demons - Slayer Tower")
        gate = TaskGate(task="Abyssal demons", place="Slayer Tower#Basement")
        assert master.key_for(gate) == "Abyssal demons - Slayer Tower"

    def test_probability_is_asked_of_the_masters_key(self) -> None:
        """The other half of the miss: `probability` matches `entry.task`
        exactly, so the bare gate name scored zero weight and
        `hours_to_be_assigned` returned `None`."""
        master = self._master(
            "Hydras - Karuulm Slayer Dungeon", "Drakes - Karuulm Slayer Dungeon"
        )
        gate = TaskGate(task="Hydras", place="Karuulm Slayer Dungeon")
        key = master.key_for(gate)
        assert key is not None
        assert master.probability(key) == pytest.approx(0.5)
        assert master.probability(gate.task) == 0.0


def test_a_tie_between_modelled_monsters_falls_to_the_exports_order() -> None:
    """Not to a set's: that changes with the hash seed, and so did the estimate."""
    names = [f"Monster {letter}" for letter in "qwertyuiopasdfgh"]
    info = _info(codeItems={"slayerTasks": {"Tied": dict.fromkeys(names, True)}})
    heuristics = Heuristics(monsters={name: Rate(100.0, source="dps") for name in names})

    for start in range(len(names)):
        found = best_modelled_candidate(info, heuristics, "Tied", frozenset(names[start:]))
        assert found == (names[start], 100.0)
