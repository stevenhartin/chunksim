"""That the two apps price one map the same way, asserted rather than hoped.

The GUI's estimate path was a copy of the CLI's that had lost `pinned_slayer`,
and the copy announced itself: `_heuristics_for`'s docstring said it "mirrors
`cli._load_heuristics`". A mirror is only correct until someone edits one side.

So this file exists to make the agreement checkable in 0.02s. `handle_request`
is pure - strings in, a `Response` out - so asking the GUI what it would answer
needs no socket, no thread and no server; the CLI's answer comes out of the
program's own `--export-json -`, as a user would pipe it into `jq`.
"""

from __future__ import annotations

import json
import subprocess
from pathlib import Path
from typing import Any

import pytest

from engine.costing import colosseum, dps_bridge, inputs, raids, recipe_rates, tzhaar, xeric
from engine.costing.estimate import Reference
from engine.derive.bis import BisResult
from engine.derive.challenges import ChallengeResult
from engine.derive.pipeline import Derived, MapState, derive, load_map_state
from engine.derive.sources import SourceIndex
from engine.model.chunkinfo import ChunkInfo
from engine.store import cache
from chunksim.__main__ import program
from chunksim.gui.http import Context
from chunksim.gui.server import handle_request

LUMBRIDGE = "12850"

_PAYLOAD: dict[str, Any] = {
    "chunks": {"unlocked": {LUMBRIDGE: LUMBRIDGE}},
    "rules": {},
    "chunkinfo": {},
}

_CHUNKINFO: dict[str, Any] = {
    "chunks": {LUMBRIDGE: {"Monster": {"Cow": 4}}},
    "sections": {},
    "drops": {"Cow": {"Cowhide": {"1": "1/1"}}},
    "challenges": {
        "Extra": {"Obtain a ~|cowhide|~": {"Items": ["Cowhide"], "Chunk": LUMBRIDGE}}
    },
    "codeItems": {"bossMonsters": {}},
    "equipment": {},
}


@pytest.fixture
def both_apps(project: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """One cache root that `chunksim` and `chunksim-gui` both answer against.

    Takes `project` rather than building a throwaway checkout by hand: what
    `cache.checkout_root` accepts is knowledge one fixture should hold, and a
    near-miss here would not fail, it would quietly resolve to the developer's
    own data directory.
    """
    monkeypatch.delenv("CHUNKSIM_CHUNKINFO", raising=False)
    monkeypatch.setenv("CHUNKSIM_NO_WATERMARK", "1")
    cache.write_cache("fray", _PAYLOAD, project)
    cache.write_blob("chunkinfo", _CHUNKINFO, "test", project)
    cache.write_blob("tasks_map", {}, "test", project)
    return project


def _estimate(root: Path) -> dict[str, Any]:
    """What the program answers with, standing in `root`."""
    chunksim = program()
    assert chunksim is not None, "the program is not built"
    command = [str(chunksim), "estimate", "--map", "fray", "--export-json", "-"]
    ran = subprocess.run(command, cwd=root, capture_output=True, text=True, check=False)
    assert ran.returncode == 0, ran.stderr
    answer: dict[str, Any] = json.loads(ran.stdout)
    return answer


def _state(root: Path) -> tuple[Any, Any]:
    info = ChunkInfo(cache.read_chunkinfo(None, root))
    state, unlocked = load_map_state(cache.read_cache("fray", root)["data"], info, {})
    return state, derive(state, unlocked)


def test_both_apps_price_one_map_identically(both_apps: Path) -> None:
    """**The regression guard for a divergence that was invisible.**

    The CLI applied the `slayer` pins from `heuristics/overrides.json` and the
    GUI did not, so the same map could price differently by app - and worse,
    `enrichment_key` hashes a digest of that *file* rather than of whether its
    pins were applied, so both wrote different values under one key in a shared
    `cache/derived/`. Last writer won, and the loser's number was plausible.
    """
    from_cli = _estimate(both_apps)

    response = handle_request(
        "GET", "/api/estimate", {"map": ["fray"]}, Context(root=both_apps)
    )
    from_gui = json.loads(response.body.decode("utf-8"))

    assert from_cli == from_gui


def test_estimate_answer_prices_a_skill_at_the_linked_account_not_the_floor(both_apps: Path) -> None:
    """**The eighth call site `a3cd719` missed.** That commit turned seven
    `{**infer_levels(state), **blobs.levels}` writes into one
    `effective_levels`, because a dict merge *replaces* a floor where a
    linked account has to `max` it - the reference account it measured
    against read Attack 99 against a floor of 75. `estimate_answer` still
    handed `estimate()` `layers.levels`, which is `blobs.levels` alone: no
    `infer_levels` floor and no linked-account layer either, so a skill with
    no hand override at all read `current_level=1` regardless of what the
    account behind the map had actually done.
    """
    from engine.model.experience import xp_for_level

    challenge = {"Items": ["Cowhide"], "Level": 99}
    goal = {**_CHUNKINFO["challenges"], "Attack": {"Wield a ~|cowhide|~": challenge}}
    cache.write_blob("chunkinfo", {**_CHUNKINFO, "challenges": goal}, "test", both_apps)

    def climb() -> list[tuple[int, int]]:
        found = _estimate(both_apps)
        rows = [*found["skills"], *found["unpriced_skills"]]
        return [(row["current_level"], row["target_level"]) for row in rows if row["skill"] == "Attack"]

    assert climb() == [(1, 99)]

    cache.write_player(map_id="fray", player=cache.Player(linked={"Attack": xp_for_level(99)}), root=both_apps)

    state, _ = _state(both_apps)
    assert inputs.effective_levels(state, inputs.load_reference(both_apps, "fray"))["Attack"] == 99
    assert climb() == [], "a climb the account has already made is not outstanding"


def test_both_apps_hand_the_pricer_the_same_pins(both_apps: Path) -> None:
    """**The assertion that would actually have caught the original bug.**

    Comparing the two apps' *totals* does not: the divergence only moves a
    number when the map has a slayer task the pins touch, so a small fixture
    agrees either way and the test passes for the wrong reason. What drifted
    was the arguments, so those are what this compares - and it pins that
    `pinned_slayer` is non-empty, or the comparison would be two empty dicts
    agreeing about nothing.

    Nothing here can watch the engine's own arguments, so both halves are asked
    the other way round: each pin has to be the rate it answers with after the
    fights are priced.
    """
    if not dps_bridge.AVAILABLE:
        pytest.skip("the dps extra is not installed")

    # The corrections ship with the code, so a throwaway checkout carries its
    # own copy where `cache.overrides_path` looks for one.
    (both_apps / "src" / "chunksim" / "heuristics").mkdir(parents=True, exist_ok=True)
    (both_apps / "src" / "chunksim" / "heuristics" / "overrides.json").write_text(
        json.dumps({"slayer": {"Duradel": {"Abyssal demon": {"kills_per_hour": 90}}},
                    "monsters": {"Cow": {"value": 300}}})
    )

    blobs = inputs.load_reference(both_apps, "fray")
    assert blobs.pinned_slayer, "the fixture's slayer pin never arrived"
    assert blobs.pinned_monsters == frozenset({"Cow"})

    state, derived = _state(both_apps)
    priced = inputs.priced_heuristics(Reference(state.chunk_info, blobs, dps_bridge.AVAILABLE), state, derived)
    assert priced.coverage is not None, "the fights were never priced"
    assert priced.heuristics.slayer["Duradel"]["Abyssal demon"].kills_per_hour == 90
    assert priced.heuristics.monsters["Cow"].value == 300

    ctx = Context(root=both_apps)
    for path, pinned in (
        ("slayer/Duradel/Abyssal demon", 90),
        ("monsters/Cow", 300),
    ):
        reply = handle_request("GET", "/api/heuristic", {"map": ["fray"], "path": [path]}, ctx)
        assert reply.status == 200, reply.body
        assert json.loads(reply.body)["effective"] == pinned, path


class TestRecipePricedFoldsWalkHeuristicsBack:
    """**The bug this pins.** `_setup` (`costing/estimate.py`) derives
    Larran's and the brimstone chest's own opens-per-hour into a *local*
    `heuristics` its own `_Walk` closure captured directly - `recipe_priced`
    kept its own, pre-`_setup` copy for its return value, so a chest was
    correctly priced for every reward *inside* it (the item walk saw the
    derived rate) while `Heuristics.monsters` itself - what `priced_layers`
    and therefore every GUI knob reads - still carried the bare
    `DEFAULT_KPH` 150/hr underneath. Fixed by the merge right after
    `material_seconds` in `recipe_priced`."""

    def test_both_chests_rates_reach_the_returned_heuristics(self) -> None:
        info = ChunkInfo({
            "slayerMasterTasks": {
                "Krystilia": {"Cows": {"Weight": 1}},
                "Konar quo Maten": {"Cows": {"Weight": 1}},
            },
            "codeItems": {"slayerTasks": {"Cows": {"Cow": True}}},
        })
        state = MapState(
            chunk_info=info, rules={}, settings={}, manual_sections={},
            manual_areas={}, manual_monsters={}, manual_equipment={},
            backlogged_sources={}, max_skill={}, passive_skill={},
            completed_challenges={}, checked_challenges={}, manual_tasks={},
            backlog={}, active_tasks={},
        )
        derived = Derived(
            reachable_sections={}, expanded_chunks={"100": True},
            source_index=SourceIndex(
                items={}, objects={}, monsters={"Cow": {"100": True}},
                npcs={"Krystilia": {"100": True}, "Konar quo Maten": {"100": True}},
                shops={}, drop_rates={},
            ),
            challenges=ChallengeResult(valid={}, unsupported=frozenset()),
            bis=BisResult(picks={}),
        )
        cows = {"mean_count": 10.0, "xp_per_kill": 1.0, "kills_per_hour": 100.0}
        blobs = inputs.ReferenceBlobs(scraped={
            "slayer": {"Krystilia": {"Cows": cows}, "Konar quo Maten": {"Cows": cows}},
            "monster_stats": {"Cow": {"hitpoints": 8, "combat_level": 2}},
        })

        result, _coverage = inputs.recipe_priced(Reference(info, blobs, False), state, derived)

        small = result.kills_per_hour("Larran's small chest")
        chest = result.kills_per_hour("Brimstone chest")
        assert small.value > 0 and not small.source.startswith("default")
        assert chest.value > 0 and not chest.source.startswith("default")


def _run_seconds(chunk_info: ChunkInfo, picks: dict[str, str], levels: dict[str, int], of: set[str]) -> dict[str, float]:
    """The runs a loadout of `picks` finishes, of the places named: every one is priced in one go."""
    derived = Derived(challenges=ChallengeResult(), bis=BisResult(picks=picks))
    session = dps_bridge.Session(chunk_info, derived, levels, dps_bridge.load_index(), None)
    return {place: seconds for place, seconds in session.run_seconds.items() if place in of}


def _instant(of: set[str]) -> dict[str, float]:
    """The same where every target dies as soon as it is met."""

    def kills(name: str) -> float:
        return 1.0

    found = dps_bridge.floored_runs(dps_bridge.RunKills(kills, kills, kills, kills, kills))
    return {place: seconds for place, seconds in found.items() if place in of}


RAIDS = {raids.CHAMBERS, raids.CHALLENGE_MODE, raids.THEATRE, raids.TOMBS}
TZHAAR = {tzhaar.FIGHT_CAVES, tzhaar.INFERNO}
COLOSSEUM = {colosseum.FORTIS_COLOSSEUM}


class TestRaidRunSeconds:
    """`_raid_run_seconds` is what wires `costing/raids.py`'s own per-account
    models into `Heuristics.run_seconds` - see the function's own docstring
    on why a computed answer is a ceiling rather than a promise, and
    `costing/theatre.py`'s on why the guide it floors against describes an
    established raider rather than a chunk map."""

    def test_prices_all_three_raids(self) -> None:
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        chunk_info = ChunkInfo({"equipment": {"Abyssal whip": {
            "attack_slash": 82, "melee_strength": 82, "attack_speed": 4, "slot": "weapon",
        }}})
        levels = {"Attack": 60, "Strength": 60, "Hitpoints": 60}

        found = _run_seconds(
            chunk_info, {"Melee-weapon": "Abyssal whip"}, levels, RAIDS,
        )

        # **A subset, not all four.** `encounter.build` refuses a raid
        # outright if bare melee at level 60 cannot kill even one of its
        # rooms - Chambers' Vanguards want a style switch this fixture's
        # single weapon cannot make - so what a weak loadout actually prices
        # is not every key, only the ones its gear can clear.
        assert found
        assert set(found) <= {
            raids.CHAMBERS, raids.CHALLENGE_MODE, raids.THEATRE, raids.TOMBS,
        }
        for key, seconds in found.items():
            assert seconds >= raids.PUBLISHED_SECONDS[key]

    def test_chambers_normal_and_challenge_are_kept_apart(self) -> None:
        """**The bug this pins.** An earlier version asked `raids.compare`
        for "whichever Chambers mode is fastest overall" and used that one
        number for both the Normal-mode uniques and the Challenge-mode cape
        - on a real map that picked Challenge Mode and priced `Sinhaza
        shroud tier 5` off the Theatre's own figure reused wholesale, and
        separately would have priced Chambers' own uniques off a Challenge
        Mode pace paired with Normal Mode drop chances. The two keys must be
        free to disagree, and on real gear they do: Challenge Mode fights
        every room at 1.5x health, so it is never faster."""
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        chunk_info = ChunkInfo({"equipment": {
            "Abyssal whip": {"attack_slash": 82, "melee_strength": 82, "attack_speed": 4, "slot": "weapon"},
            "Rune crossbow": {"attack_ranged": 90, "ranged_strength": 90, "attack_speed": 5, "slot": "2h"},
            "Rune arrow": {"ranged_strength": 0, "slot": "ammo"},
        }})
        picks = {"Melee-weapon": "Abyssal whip", "Ranged-weapon": "Rune crossbow", "Ranged-ammo": "Rune arrow"}
        levels = {"Attack": 80, "Strength": 80, "Ranged": 80, "Magic": 80, "Hitpoints": 90}

        found = _run_seconds(chunk_info, picks, levels, RAIDS)

        challenge_key = raids.CHALLENGE_MODE
        if raids.CHAMBERS in found and challenge_key in found:
            assert found[challenge_key] > found[raids.CHAMBERS]

    def test_never_faster_than_the_published_guide(self) -> None:
        """An unrealistically fast computed answer - the shape a generous
        `UPTIME` guess could produce - never beats the reference figure this
        floors it against, at every one of the four keys. Three float against
        `raids.PUBLISHED_RAID_SECONDS`; the Chambers-challenge key floats
        against `xeric.CHALLENGE_WORLD_RECORD_SECONDS` instead, since its own
        `PUBLISHED_RAID_SECONDS` entry is a 70-minute loot deadline rather
        than a pace - see that constant's own docstring."""
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        found = _instant(RAIDS)

        assert set(found) == {
            raids.THEATRE, raids.CHAMBERS, raids.CHALLENGE_MODE, raids.TOMBS,
        }

        challenge_key = raids.CHALLENGE_MODE
        for key, seconds in found.items():
            if key == challenge_key:
                assert seconds == xeric.CHALLENGE_WORLD_RECORD_SECONDS
            else:
                assert seconds == raids.PUBLISHED_SECONDS[key]


class TestTzhaarRunSeconds:
    """`_tzhaar_run_seconds` is `_raid_run_seconds`'s own twin for the wave
    minigames - see `costing/tzhaar.py`'s corrected module docstring on the
    claim about this wiring that stood unchecked until now."""

    def test_prices_what_bare_melee_can_clear(self) -> None:
        """**Fight Caves only, not the Inferno, with this fixture's gear.**
        `Jal-MejJak` (Zuk's own healer, level-100 defence with no defensive
        bonuses) refuses a bare-melee kill entirely - see
        `TestTzhaarKillSeconds`'s own note on it - and `encounter.build`'s
        "all or nothing" rule drops the whole Inferno run rather than a
        raid-shaped subset of it. This is what a chunk map missing a ranged
        or magic weapon should see: one variant priced, the other silent
        rather than guessed."""
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        chunk_info = ChunkInfo({"equipment": {"Abyssal whip": {
            "attack_slash": 82, "melee_strength": 82, "attack_speed": 4, "slot": "weapon",
        }}})
        levels = {"Attack": 75, "Strength": 70, "Hitpoints": 99}

        found = _run_seconds(
            chunk_info, {"Melee-weapon": "Abyssal whip"}, levels, TZHAAR,
        )

        assert set(found) == {tzhaar.FIGHT_CAVES}
        assert found[tzhaar.FIGHT_CAVES] >= tzhaar.run_seconds(tzhaar.FIGHT_CAVES, {})

    def test_never_faster_than_the_maintainers_own_figure(self) -> None:
        """The same floor `TestRaidRunSeconds` pins, one module over: an
        unrealistically fast sequencer answer never beats `RUN_SECONDS`."""
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        found = _instant({tzhaar.FIGHT_CAVES})

        assert found == {tzhaar.FIGHT_CAVES: tzhaar.run_seconds(tzhaar.FIGHT_CAVES, {})}


class TestColosseumRunSeconds:
    """`_colosseum_run_seconds` is `_tzhaar_run_seconds`'s own twin for the
    Fortis Colosseum - see `costing/colosseum.py`'s docstring on the same
    "150/hour default" shape this closes, one chest over from
    `costing/brimstone.py`'s own fix."""

    def test_prices_a_real_loadout(self) -> None:
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        chunk_info = ChunkInfo({"equipment": {"Abyssal whip": {
            "attack_slash": 82, "melee_strength": 82, "attack_speed": 4, "slot": "weapon",
        }}})
        levels = {"Attack": 90, "Strength": 90, "Hitpoints": 99}

        found = _run_seconds(
            chunk_info, {"Melee-weapon": "Abyssal whip"}, levels, COLOSSEUM,
        )

        assert set(found) <= {colosseum.FORTIS_COLOSSEUM}
        if colosseum.FORTIS_COLOSSEUM in found:
            assert found[colosseum.FORTIS_COLOSSEUM] >= colosseum.PUBLISHED_SECONDS

    def test_no_gear_at_all_prices_nothing(self) -> None:
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        found = _run_seconds(ChunkInfo({}), {}, {}, COLOSSEUM)
        assert found == {}

    def test_never_faster_than_the_guides_own_pace(self) -> None:
        """The same floor `TestTzhaarRunSeconds` pins, one module over: an
        unrealistically fast sequencer answer never beats `RUN_SECONDS`,
        the Colosseum's real published `kph`."""
        if not dps_bridge.AVAILABLE:
            pytest.skip("the dps extra is not installed")

        found = _instant(COLOSSEUM)

        assert found == {colosseum.FORTIS_COLOSSEUM: colosseum.PUBLISHED_SECONDS}


def test_neither_app_reaches_past_the_shared_module() -> None:
    """A structural guard, in the spirit of the one asserting no tile route
    exists: the way this drifted was two call sites, so there is now one.

    A second pricing session anywhere in either app is the bug coming back, and
    it would be invisible again until someone wrote a slayer override.
    """
    from chunksim.gui import server

    native = Path(inputs.__file__).parents[2]
    sources = [Path(server.__file__), *(native / "cli2").glob("*.cpp"), *(native / "binding").glob("*.hpp")]
    assert len(sources) > 20, "the programs have moved"
    for source in sources:
        text = source.read_text()
        assert "dps_bridge.enrich(" not in text and "dps_bridge::Session" not in text, f"{source.name} prices its own"


def test_a_true_level_override_is_not_read_as_level_one(tmp_path: Path) -> None:
    """`True` is an `int` in Python, so a stray `"Attack": true` would become
    level 1 - a silently *worse* answer than no override at all."""
    (tmp_path / "heuristics").mkdir()
    (tmp_path / "heuristics" / "overrides.json").write_text(
        json.dumps({"levels": {"Attack": 70, "Defence": True, "Magic": "99"}})
    )

    assert inputs.load_reference(tmp_path).levels == {"Attack": 70}


def test_the_pins_are_read_together(tmp_path: Path) -> None:
    """Both pin sets come from one file and go to one call. They are returned
    together because splitting them is exactly how the GUI came to pass the
    first and forget the second."""
    (tmp_path / "heuristics").mkdir()
    (tmp_path / "heuristics" / "overrides.json").write_text(
        json.dumps(
            {
                "monsters": {"Cow": {"value": 300}},
                "slayer": {"Duradel": {"Abyssal demon": {"kills_per_hour": 90}}},
                "levels": {"Attack": 70},
            }
        )
    )

    blobs = inputs.load_reference(tmp_path)
    monsters, slayer = blobs.pinned_monsters, blobs.pinned_slayer

    assert monsters == frozenset({"Cow"})
    assert slayer == {"Duradel": frozenset({"Abyssal demon"})}


def test_a_hand_stated_material_is_charged_per_xp() -> None:
    """**The one way to charge a method the recipes cannot describe.**

    `material_seconds_per_xp` otherwise comes only from `computed_rates`,
    because that is the only place per-action experience and per-action
    quantity exist together - the export carries neither. So a method with a
    scraped or hand-entered rate and no recipe row was ranked as though its
    inputs were free, which is what let the Giants' Foundry spend 276,000/hr
    with its 28 bars costing nothing.
    """
    asked: list[tuple[str, float]] = []

    def collect(item: str, quantity: float) -> float | None:
        asked.append((item, quantity))
        return {"Runite bar": 14.0, "Coal": 2.0}[item] * quantity

    costs = inputs.hand_material_costs(
        {
            "materials": {
                "Forge something": {
                    "experience": 23_000,
                    "items": {"Runite bar": 28, "Coal": 1},
                }
            }
        },
        collect,
    )

    assert asked == [("Runite bar", 28.0), ("Coal", 1.0)]
    assert costs == {"Forge something": (28 * 14.0 + 2.0) / 23_000}


def test_an_unpriceable_hand_material_leaves_the_method_uncharged() -> None:
    """`None` from the walk means *no route*, and the choice here is the same
    one `recipe_rates` makes with an unpriceable material and wrong in the same
    direction: the method keeps its rate with nothing charged.

    Dropping it instead would silently remove a method a person deliberately
    rated, which is the worse of the two failures. It cannot bite on either
    cached map - all six foundry bars price - so this pins the behaviour rather
    than a number.
    """
    costs = inputs.hand_material_costs(
        {"materials": {"Forge something": {"experience": 100, "items": {"Ghost bar": 1}}}},
        lambda item, quantity: None,
    )

    assert costs == {}


@pytest.mark.parametrize(
    "entry",
    [
        {"items": {"Runite bar": 28}},
        {"experience": 0, "items": {"Runite bar": 28}},
        {"experience": 100},
        {"experience": 100, "items": {"Runite bar": 0}},
        "not an object",
    ],
)
def test_an_incomplete_hand_material_entry_is_ignored(entry: Any) -> None:
    """Both numbers are needed and neither can be guessed: seconds per XP is
    seconds per action over XP per action. A half-written entry contributes
    nothing rather than a fraction of a cost.
    """
    costs = inputs.hand_material_costs(
        {"materials": {"Forge something": entry}}, lambda item, quantity: 1.0
    )

    assert costs == {}


class TestLoadAliasesMergesTheHandTable:
    """`recipe_rates.HAND_ALIASES` covers vocabulary drift the wiki's own
    redirect machinery cannot see - no page exists under upstream's name for
    a redirect to point from - so it has to be merged in regardless of
    whether `chunksim recipes` has ever run."""

    def test_present_even_with_no_fetch_at_all(self, tmp_path: Path) -> None:
        assert inputs.load_reference(tmp_path).aliases == recipe_rates.HAND_ALIASES

    def test_a_fetched_alias_wins_a_collision(self, tmp_path: Path) -> None:
        """None is expected in practice - the fetch is what the wiki says
        today and the hand table exists only where the wiki has nothing to
        say - but a real collision should still resolve in the fetch's
        favour."""
        alias = next(iter(recipe_rates.HAND_ALIASES))
        cache.write_blob(
            cache.ALIASES_BLOB, {alias: "Something else entirely"}, "test",
            root=tmp_path,
        )

        merged = inputs.load_reference(tmp_path).aliases

        assert merged[alias] == "Something else entirely"

    def test_a_fetched_alias_beside_the_hand_table_keeps_both(
        self, tmp_path: Path
    ) -> None:
        cache.write_blob(
            cache.ALIASES_BLOB, {"Bronze javelin heads": "Bronze javelin tips"},
            "test", root=tmp_path,
        )

        merged = inputs.load_reference(tmp_path).aliases

        assert merged["Bronze javelin heads"] == "Bronze javelin tips"
        assert merged["Wooden dining table"] == recipe_rates.HAND_ALIASES[
            "Wooden dining table"
        ]


@pytest.mark.real_export
@pytest.mark.slow
def test_reusing_the_previous_roll_prices_the_same_as_from_scratch(
    real_state: Any, real_export: Any
) -> None:
    """**The correctness of item 1, and it is silently wrong if it fails.**

    `priced_heuristics` handed the last roll's fights reprices only what a roll moved, on the
    argument that a roll only ever adds and 94% of kill rates come out
    identical. `enrich_incremental` is already pinned against a real run one
    level down (`tests/test_dps_bridge.py`), but this is the level a grind
    actually calls, and a wrong reuse predicate here would not crash - it would
    return entirely plausible numbers that drift from the from-scratch answer
    as a run goes on, which is the worst failure this code has available.

    So: walk a chain of states the way a grind does, and assert the reused
    answer equals the cold one at every step.
    """
    state, unlocked = real_state
    held = sorted(unlocked)
    reference = Reference(real_export, inputs.ReferenceBlobs(), dps_bridge.AVAILABLE)

    fights = None
    for drop in (3, 2, 1, 0):
        ids = dict.fromkeys(held[: len(held) - drop], True)
        derived = derive(state, ids)
        cold = inputs.priced_heuristics(reference, state, derived).heuristics
        reused = inputs.priced_heuristics(reference, state, derived, fights)
        warm, fights = reused.heuristics, reused.fights
        assert fights is not None, "there were no fights to reuse"

        assert warm.monsters == cold.monsters, f"diverged at {len(ids)} chunks"
        assert warm.slayer == cold.slayer
        assert warm.computed == cold.computed
