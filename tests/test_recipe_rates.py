"""Tests for `costing/recipe_rates.py`: a recipe turned into an hourly rate.

The pricing callable is a plain dict lookup here rather than the real item
walk - that is the whole point of the seam, and it keeps these tests to
milliseconds without a `ChunkInfo` anywhere near them.
"""

from __future__ import annotations

import dataclasses
from typing import Callable

import pytest

from engine.costing.heuristics import Rate
from engine.costing import recipe_rates
from engine.costing.recipe_rates import (
    COMPUTED_MATCH,
    TICK_SECONDS,
    ActionRate,
    action_seconds,
    apply,
    computed_rates,
    index_recipes,
    material_candidates,
    material_seconds,
    names_variant,
    stocks,
    rate_for,
    challenge_experience,
    join_keys,
    refuse_dropped,
    unjoined_outputs,
    with_aliases,
    variant_candidates,
)
from engine.model.chunkinfo import ChunkInfo
from engine.remote.recipes import Material, Recipe


#: What a single-input action's share of a bank trip costs.
ACTION_OVERHEAD_SECONDS = recipe_rates.TRIP_SECONDS / recipe_rates.CARRY_SLOTS


def _recipe(output: str, **kwargs: object) -> Recipe:
    defaults: dict[str, object] = {
        "page": output,
        "output": output,
        "output_quantity": 1.0,
        "skill": "Herblore",
        "level": 3,
        "experience": 25.0,
        "ticks": 2,
        "materials": (),
        "variant": "",
    }
    return Recipe(**{**defaults, **kwargs})


def _keyed(computed: dict[str, ActionRate]) -> dict[tuple[str, str], ActionRate]:
    """`computed_rates`' real key shape, from a test's task-keyed literal.

    **The key is `(task, skill)` because upstream files one challenge under
    both skills it pays** - see `computed_rates`. These fixtures name one skill
    each, so the re-key is mechanical; writing it out at every literal would
    bury what each test is about.
    """
    return {(task, rate.skill): rate for task, rate in computed.items()}


def _free(item: str, quantity: float) -> float | None:
    return 0.0


def test_a_rate_is_experience_over_the_whole_cycle() -> None:
    """Ticks, materials and the fitted overhead - all three, or the number is
    a ceiling rather than a rate."""
    recipe = _recipe("Attack potion(3)", materials=(Material("Eye of newt", 1.0),))

    seconds = action_seconds(recipe, lambda item, quantity: 3.0)

    assert seconds == pytest.approx(TICK_SECONDS * 2 + ACTION_OVERHEAD_SECONDS + 3.0)


def test_a_material_with_no_route_drops_the_method() -> None:
    """**The rule the whole module turns on.** Treating an unobtainable input
    as free makes the method the fastest thing on the map and opens a band at
    whatever level it sits at - which is worse than not pricing it."""
    recipe = _recipe("Attack potion(3)", materials=(Material("Eye of newt", 1.0),))

    assert action_seconds(recipe, lambda item, quantity: None) is None
    assert rate_for([recipe], lambda item, quantity: None) is None


def test_an_unknown_tick_cost_drops_the_method_too() -> None:
    """`"ticks": ""` from the wiki means it does not say. Zero would be
    instant."""
    assert action_seconds(_recipe("Mystery", ticks=None), _free) is None


def test_the_fastest_priceable_variant_wins() -> None:
    """`Bronze bar` smelts in 5 ticks at a furnace and 2 at the Blast Furnace,
    and nothing in the export says which this map reaches. The faster wins, as
    the item walk already picks the cheapest route."""
    slow = _recipe("Bronze bar", ticks=5, variant="Normal furnace")
    fast = _recipe("Bronze bar", ticks=2, variant="Blast Furnace")

    chosen = rate_for([slow, fast], _free)

    assert chosen is not None and chosen[0].variant == "Blast Furnace"


def test_a_variant_that_prices_beats_a_faster_one_that_does_not() -> None:
    """Dropping an unpriceable method must not drop the *output* - the other
    way of making it is still a method."""
    unpriceable = _recipe("Bronze bar", ticks=1, materials=(Material("Nowhere", 1.0),))
    priceable = _recipe("Bronze bar", ticks=5)

    def prices(item: str, quantity: float) -> float | None:
        return None if item == "Nowhere" else 0.0

    chosen = rate_for([unpriceable, priceable], prices)

    assert chosen is not None and chosen[0].ticks == 5


def test_material_seconds_are_summed_not_recovered_by_subtraction() -> None:
    """A shop-bought material must be *exactly* zero seconds. Recovering it as
    `total - ticks - overhead` left 4.4e-16 behind, and every caller asking
    "did the materials cost anything" got the wrong answer for seventeen of
    twenty-one real methods.
    """
    recipe = _recipe("Cooked thing", ticks=4, materials=(Material("Raw thing", 1.0),))

    chosen = rate_for([recipe], _free)

    assert chosen is not None
    assert chosen[2] == 0.0


class TestAReturnedMaterialIsFreeOnTheLoop:
    """The wiki states it identically for all three sword mounts: "when the
    mounted sword object is destroyed, the sword is returned." A rate that
    charged the sword every action was pricing a one-time quest reward as a
    recurring cost."""

    def test_the_sword_is_not_priced(self) -> None:
        """Only the plank should ever reach `input_seconds` - a fixture that
        refuses everything still prices, because the sword never gets asked
        about."""

        def refuses_everything(item: str, quantity: float) -> float | None:
            return None if item == "Darklight" else 10.0

        recipe = _recipe(
            "Darklight (mounted)",
            skill="Construction",
            materials=(Material("Teak plank", 2.0), Material("Darklight", 1.0)),
        )

        assert material_seconds(recipe, refuses_everything) == 10.0

    def test_a_different_recipe_naming_the_same_material_still_pays(self) -> None:
        """The exemption is keyed on `(output, material)`, not on the
        material alone - Darklight the *unmounted* weapon is an ordinary item
        anywhere else it appears."""
        recipe = _recipe(
            "Some other thing",
            skill="Construction",
            materials=(Material("Darklight", 1.0),),
        )

        assert material_seconds(recipe, _free) == 0.0
        assert material_seconds(recipe, lambda item, qty: None) is None

    def test_a_fish_trophy_pays_for_its_fish(self) -> None:
        """Checked and rejected as a general `(mounted)` rule: the fish and
        head trophies beside these say the opposite on their own pages -
        "cannot be removed to retrieve the stuffed fish"."""
        recipe = _recipe(
            "Mounted bass",
            skill="Construction",
            materials=(Material("Oak display", 1.0), Material("Stuffed big bass", 1.0)),
        )

        assert material_seconds(recipe, lambda item, qty: None) is None


def test_only_valid_primary_methods_are_priced() -> None:
    """Reachability is the derivation's answer, not a second one invented
    here."""
    info = ChunkInfo(
        {
            "challenges": {
                "Herblore": {
                    "Mix an ~|attack potion|~": {"Primary": True, "Output": "Attack potion(3)"},
                    "Mix a ~|strength potion|~": {"Primary": True, "Output": "Strength potion(3)"},
                    "Drink a ~|potion|~": {"Output": "Attack potion(3)"},
                }
            }
        }
    )
    recipes = {
        "Herblore": (_recipe("Attack potion(3)"), _recipe("Strength potion(3)")),
    }
    valid = {"Herblore": {"Mix an ~|attack potion|~": True, "Drink a ~|potion|~": True}}

    priced, coverage = computed_rates(info, valid, recipes, _free)

    assert set(priced) == {("Mix an ~|attack potion|~", "Herblore")}
    assert coverage.skills["Herblore"] == (1, 1)


def test_a_computed_rate_beats_a_guide_and_fills_a_gap() -> None:
    """**The layering, and the reason it was flipped.** A number this project
    computed outranks a number somebody published - see the module docstring -
    so the recipe takes the guide's method as well as the 1,000/hr floor."""
    computed = {
        "Cook a ~|shark|~": ActionRate(
            task="Cook a ~|shark|~", skill="Cooking", xp_per_hour=999_000.0,
            experience=210.0, ticks=4, input_seconds=0.0, output="Shark",
        ),
        "Cook a ~|manta ray|~": ActionRate(
            task="Cook a ~|manta ray|~", skill="Cooking", xp_per_hour=500_000.0,
            experience=216.3, ticks=1, input_seconds=0.0, output="Manta ray",
        ),
    }
    training = {
        "Cook a ~|shark|~": {"Cooking": Rate(273_000.0, "mmg", "exact")},
        "Cook a ~|manta ray|~": {"Cooking": Rate(1_000.0, "default", "default")},
    }

    merged = apply(training, _keyed(computed))

    assert merged["Cook a ~|shark|~"]["Cooking"].value == 999_000.0
    assert merged["Cook a ~|shark|~"]["Cooking"].match == COMPUTED_MATCH
    assert merged["Cook a ~|manta ray|~"]["Cooking"].value == 500_000.0
    assert merged["Cook a ~|manta ray|~"]["Cooking"].match == COMPUTED_MATCH


def test_a_modelled_rate_outranks_a_computed_one() -> None:
    """`gathering.py` sits above this module, and `REPLACEABLE` is what says
    so: a whitelist, so a tier nobody named here keeps its rate."""
    computed = {
        "Chop ~|teak logs|~": ActionRate(
            task="Chop ~|teak logs|~", skill="Woodcutting", xp_per_hour=999_000.0,
            experience=85.0, ticks=4, input_seconds=0.0, output="Teak logs",
        )
    }
    training = {"Chop ~|teak logs|~": {"Woodcutting": Rate(48_000.0, "computed:gathering", "modelled")}}

    merged = apply(training, _keyed(computed))

    assert merged["Chop ~|teak logs|~"]["Woodcutting"].value == 48_000.0
    assert merged["Chop ~|teak logs|~"]["Woodcutting"].match == "modelled"


def test_an_ambiguous_join_may_fill_the_floor_but_not_replace_the_scrape() -> None:
    """**One recipe reaching two tasks is not evidence about either of them.**
    `Craft a ~|nature rune|~` and `... with guardian essence` share an `Output`
    and are the altar loop and a minigame; the scraped rate names one of them
    and this cannot say which it describes. Measured on the real export that is
    32 outputs over 71 tasks - see `apply`."""
    def nature(task: str) -> ActionRate:
        return ActionRate(
            task=task, skill="Runecraft", xp_per_hour=9_529.0, experience=9.0,
            ticks=3, input_seconds=0.0, output="Nature rune",
        )

    computed = {
        task: nature(task)
        for task in (
            "Craft a ~|nature rune|~",
            "Craft a ~|nature rune|~ with guardian essence",
            "Craft a ~|nature rune|~ at the false altar",
        )
    }
    training = {
        "Craft a ~|nature rune|~": {"Runecraft": Rate(26_730.0, "mmg", "contained")},
        "Craft a ~|nature rune|~ with guardian essence": {
            "Runecraft": Rate(25_000.0, "wiki:gotr", "exact")
        },
    }

    merged = apply(training, _keyed(computed))

    # Both scraped rates survive - neither `exact` nor `contained` is safe here.
    assert merged["Craft a ~|nature rune|~"]["Runecraft"].value == 26_730.0
    assert merged["Craft a ~|nature rune|~ with guardian essence"]["Runecraft"].value == 25_000.0
    # ...but the task with no rate at all still takes one, because there the
    # alternative is the 1,000/hr floor rather than a measurement.
    filled = merged["Craft a ~|nature rune|~ at the false altar"]["Runecraft"]
    assert filled.value == 9_529.0
    assert filled.match == COMPUTED_MATCH


def test_an_unambiguous_join_still_replaces_the_scrape() -> None:
    """The guard above is about *ambiguity*, not about the scrape - a lone
    recipe takes the method as `apply`'s ordering says it should."""
    computed = {
        "Craft a ~|law tiara|~": ActionRate(
            task="Craft a ~|law tiara|~", skill="Runecraft", xp_per_hour=16_728.0,
            experience=95.0, ticks=3, input_seconds=0.0, output="Law tiara",
        )
    }
    training = {"Craft a ~|law tiara|~": {"Runecraft": Rate(9_000.0, "mmg", "contained")}}

    merged = apply(training, _keyed(computed))

    assert merged["Craft a ~|law tiara|~"]["Runecraft"].value == 16_728.0


def test_a_pinned_method_is_left_alone() -> None:
    """A hand override outranks everything, here as everywhere else."""
    computed = {
        "Cook a ~|shark|~": ActionRate(
            task="Cook a ~|shark|~", skill="Cooking", xp_per_hour=999_000.0,
            experience=210.0, ticks=4, input_seconds=0.0, output="Shark",
        )
    }

    merged = apply({}, _keyed(computed), pinned=frozenset({"Cook a ~|shark|~"}))

    assert merged == {}


def test_several_recipes_for_one_output_are_kept_together() -> None:
    grouped = index_recipes(
        [_recipe("Bronze bar", variant="a"), _recipe("Bronze bar", variant="b"), _recipe("Tin")]
    )

    assert {output: len(found) for output, found in grouped.items()} == {
        "Bronze bar": 2,
        "Tin": 1,
    }


def test_construction_joins_on_the_task_name_where_output_fails() -> None:
    """**Construction names the furniture in `Output Object`, not `Output`.**
    So the `Output` join reached 28 of its 602 methods while the recipe's own
    output *is* the furniture, and the task says so: `Build a ~|mahogany
    table|~`. Still an exact match on a full string - the verb is removed
    mechanically and the remainder compared whole."""
    info = ChunkInfo(
        {
            "challenges": {
                "Construction": {
                    "Build a ~|mahogany table|~": {
                        "Primary": True,
                        "Level": 52,
                        "Output Object": "Mahogany table (built)",
                    }
                }
            }
        }
    )
    recipes = {
        "Construction": (
            _recipe("Mahogany table", skill="Construction", level=52, experience=840.0),
        )
    }
    valid = {"Construction": {"Build a ~|mahogany table|~": True}}

    priced, _ = computed_rates(info, valid, recipes, _free)

    assert ("Build a ~|mahogany table|~", "Construction") in priced
    assert priced["Build a ~|mahogany table|~", "Construction"].experience == 840.0


def test_a_recipe_priced_in_coins_costs_the_time_to_earn_them() -> None:
    """**Money is time, and it used to be free.** `Coins` has a ground spawn,
    so the item walk found one lying about and priced ten million of them at
    nothing - making a steel dragon in the menagerie the fastest training in
    the game at 3,348,000 xp/hr. Now the caller's pricing decides, and at
    500,000 gp an hour ten million coins is twenty hours."""
    recipe = _recipe(
        "Steel dragon (Construction)",
        skill="Construction",
        materials=(Material("Coins", 10_000_000.0),),
    )

    def earns(item: str, quantity: float) -> float | None:
        return quantity / 500_000.0 * 3600.0 if item == "Coins" else 0.0

    chosen = rate_for([recipe], earns)

    assert chosen is not None
    assert chosen[2] == pytest.approx(20 * 3600)


def test_a_slow_computed_rate_is_kept_rather_than_refused() -> None:
    """**A method slower than the floor is slow, not unpriced**, and conflating
    the two was the cost of the guard this replaced.

    The floor is a stand-in for "nothing has priced this". A computed rate
    below it used to be dropped on the argument that the model was more likely
    missing something than the method was genuinely glacial - Supercompost at
    173 xp/hr, the one Farming method the recipes reached, having priced
    Farming 1 -> 99 at 75,353 hours.

    **What made that safe to remove is that the surrounding models caught up.**
    The band walk takes a running *maximum*, so a slow method can only decide a
    climb where it is the only one - and Tithe Farm now covers Farming from 34,
    so Supercompost is bounded to the stretch below it: 236.4h rather than
    75,353h. Measured across both cached maps, removing the guard priced 218
    more methods, moved 37 off a guide, and changed exactly one climb by 5.5h.
    """
    computed = {
        "Make ~|supercompost|~": ActionRate(
            task="Make ~|supercompost|~", skill="Farming", xp_per_hour=173.0,
            experience=8.5, ticks=60, input_seconds=140.0, output="Supercompost",
        ),
        "Cook a ~|shark|~": ActionRate(
            task="Cook a ~|shark|~", skill="Cooking", xp_per_hour=250_000.0,
            experience=210.0, ticks=4, input_seconds=0.0, output="Shark",
        ),
    }

    merged = apply({}, _keyed(computed))

    assert merged["Make ~|supercompost|~"]["Farming"].value == 173.0
    assert merged["Make ~|supercompost|~"]["Farming"].match == COMPUTED_MATCH
    assert merged["Cook a ~|shark|~"]["Cooking"].value == 250_000.0


def _bar(variant: str, ticks: int, materials: tuple[str, ...]) -> Recipe:
    return Recipe(
        page="Bronze bar", output="Bronze bar", output_quantity=1.0,
        skill="Smithing", level=1, experience=6.2, ticks=ticks,
        materials=tuple(Material(name=name, quantity=1.0) for name in materials),
        variant=variant,
    )


#: The real `Bronze bar` recipes, which are the case that motivated all of this.
_BRONZE = (
    _bar("Normal furnace", 5, ("Copper ore", "Tin ore")),
    _bar("Blast Furnace", 11, ("Copper ore", "Tin ore")),
    _bar("Superheat", 3, ("Copper ore", "Tin ore", "Nature rune", "Fire rune")),
)
_SMELT = "Smelt a ~|bronze bar|~"
_SUPERHEAT = "Smelt a ~|bronze bar|~ with superheat item"


def test_a_variant_is_named_by_whole_words() -> None:
    """`Superheat` is claimed by a task saying "with superheat item", but
    `Blast Furnace` must not be claimed by one that merely says "furnace" -
    which is why this is a subset test over words rather than a substring."""
    assert names_variant("Superheat", _SUPERHEAT)
    assert not names_variant("Superheat", _SMELT)
    assert not names_variant("Blast Furnace", "Smelt a ~|bronze bar|~ at a furnace")
    assert names_variant("Ogre spit-roast", "Cook a ~|cooked chompy|~ on an ogre spit-roast")


def test_an_unlabelled_variant_is_claimed_by_nobody() -> None:
    """Every Runecraft recipe has an empty `variant`, so nothing there can be
    told apart this way and the altar groups stay ambiguous on purpose."""
    assert not names_variant("", _SUPERHEAT)
    assert not names_variant("   ", _SUPERHEAT)


def test_a_task_takes_the_variant_it_names_and_leaves_the_rest() -> None:
    """The partition that stopped one recipe from describing two tasks. The
    qualified task takes `Superheat` alone - not the faster furnace recipe it
    does not describe - and the plain one takes what no sibling claimed."""
    siblings = (_SMELT, _SUPERHEAT)

    assert variant_candidates(_SUPERHEAT, _BRONZE, siblings) == (_BRONZE[2],)
    assert variant_candidates(_SMELT, _BRONZE, siblings) == (_BRONZE[0], _BRONZE[1])


def test_a_lone_task_still_sees_every_variant() -> None:
    """No sibling claims anything, so nothing is held back: an output offered
    by one task keeps the old "fastest variant wins" behaviour exactly."""
    assert variant_candidates(_SMELT, _BRONZE, (_SMELT,)) == _BRONZE


def test_a_partition_that_would_empty_a_task_falls_back() -> None:
    """Fails open rather than dropping a method. If every variant were spoken
    for by a sibling, the unqualified task would have nothing to price - and a
    vocabulary this does not understand should cost a method its precision,
    not its rate."""
    only_superheat = (_BRONZE[2],)

    assert variant_candidates(_SMELT, only_superheat, (_SMELT, _SUPERHEAT)) == only_superheat


def test_two_variants_of_one_output_are_not_ambiguous() -> None:
    """**The join defect the ambiguity guard was covering for.** Both tasks
    make a `Bronze bar`, so keyed on the output they read as one answer given
    twice and neither could replace its guide. Keyed on the recipe they are
    two answers, and both do."""
    def rate(task: str, variant: str, xp_per_hour: float) -> ActionRate:
        return ActionRate(
            task=task, skill="Smithing", xp_per_hour=xp_per_hour, experience=6.2,
            ticks=3, input_seconds=0.0, output="Bronze bar", variant=variant,
        )

    computed = {
        _SMELT: rate(_SMELT, "Normal furnace", 3_680.0),
        _SUPERHEAT: rate(_SUPERHEAT, "Superheat", 1_614.0),
    }
    guide = {"Smithing": Rate(4_960.0, "mmg:Smelting bronze bars", "contained")}
    training = {_SMELT: guide, _SUPERHEAT: guide}

    merged = apply(training, _keyed(computed))

    assert merged[_SMELT]["Smithing"].value == 3_680.0
    assert merged[_SMELT]["Smithing"].match == COMPUTED_MATCH
    assert merged[_SUPERHEAT]["Smithing"].value == 1_614.0
    assert merged[_SUPERHEAT]["Smithing"].match == COMPUTED_MATCH


def test_one_recipe_reaching_two_tasks_is_still_ambiguous() -> None:
    """The guard is unchanged where the variant cannot tell them apart: two
    tasks landing on the *same* recipe still share a key."""
    def rate(task: str) -> ActionRate:
        return ActionRate(
            task=task, skill="Smithing", xp_per_hour=3_680.0, experience=6.2,
            ticks=5, input_seconds=0.0, output="Bronze bar", variant="Normal furnace",
        )

    computed = {_SMELT: rate(_SMELT), _SUPERHEAT: rate(_SUPERHEAT)}
    guide = {"Smithing": Rate(4_960.0, "mmg:Smelting bronze bars", "contained")}

    merged = apply({_SMELT: guide, _SUPERHEAT: guide}, _keyed(computed))

    assert merged[_SMELT]["Smithing"].value == 4_960.0
    assert merged[_SUPERHEAT]["Smithing"].value == 4_960.0


def test_two_inputs_to_one_output_are_not_ambiguous_either() -> None:
    """**The same defect one axis over.** The wiki labels a variant only where
    the *method* differs; where the difference is what goes in, every recipe
    carries an empty label. Ten fish make `Fine fish offcuts`, so four cut-up
    tasks that had each correctly chosen their own fish still read as one
    recipe describing four methods - and the guard then held a money-making
    guide about *cooking* a marlin over the recipe for the knife."""
    def rate(task: str, fish: str, xp_per_hour: float) -> ActionRate:
        return ActionRate(
            task=task, skill="Cooking", xp_per_hour=xp_per_hour, experience=2.0,
            ticks=3, input_seconds=0.0, output="Fine fish offcuts",
            materials=(fish,),
        )

    marlin, yellowfin = "Cut up a ~|raw marlin|~", "Cut up a ~|raw yellowfin|~"
    computed = {
        marlin: rate(marlin, "Raw marlin", 718.0),
        yellowfin: rate(yellowfin, "Raw yellowfin", 1_009.0),
    }
    guide = {"Cooking": Rate(292_500.0, "mmg:Cooking raw marlin", "exact")}

    merged = apply({marlin: guide, yellowfin: guide}, _keyed(computed))

    assert merged[marlin]["Cooking"].value == 718.0
    assert merged[marlin]["Cooking"].match == COMPUTED_MATCH
    assert merged[yellowfin]["Cooking"].value == 1_009.0


def test_an_alt_twin_is_not_a_second_method() -> None:
    """Measured over the whole export there are 20 `(alt)` tasks, every one has
    a non-alt twin, and every difference between a pair is a flag or a second
    route into the same action - never a different thing made. Counting the
    pair as two methods was the other half of what held the marlin's guide."""
    base = "Cut up a ~|raw marlin|~"
    alt = f"{base} (alt)"

    def rate(task: str) -> ActionRate:
        return ActionRate(
            task=task, skill="Cooking", xp_per_hour=718.0, experience=2.0,
            ticks=3, input_seconds=0.0, output="Fine fish offcuts",
            materials=("Raw marlin",),
        )

    guide = {"Cooking": Rate(292_500.0, "mmg:Cooking raw marlin", "exact")}

    merged = apply({base: guide, alt: guide}, _keyed({base: rate(base), alt: rate(alt)}))

    assert merged[base]["Cooking"].value == 718.0
    assert merged[alt]["Cooking"].value == 718.0


def test_a_task_takes_the_recipe_whose_materials_it_lists() -> None:
    """**The field that resolved the other nineteen groups.** Every altar rune
    shared a key with its Guardians of the Rift twin, because `rate_for`
    maximises and pure essence is the fastest thing that prices - so the twin
    took the pure-essence recipe too, and `apply`'s guard then held six runes
    on a money-making guide over a collision that was never real. Upstream
    states the essence: `Items: ["Pure essence*"]` on the altar task, and
    nothing at all on the minigame one."""
    def rune(essence: str, experience: float) -> Recipe:
        return Recipe(
            page="Nature rune", output="Nature rune", output_quantity=1.0,
            skill="Runecraft", level=44, experience=experience, ticks=1,
            materials=(Material(name=essence, quantity=1.0),),
        )

    pure, guardian = rune("Pure essence", 9.0), rune("Guardian essence", 9.0)
    altar = {"Items": ["Pure essence*"], "Primary": True}
    minigame = {"Category": ["Minigame"], "Primary": True}

    assert material_candidates(altar, [pure, guardian], [minigame]) == (pure,)
    assert material_candidates(minigame, [pure, guardian], [altar]) == (guardian,)


def test_the_items_list_beats_the_tasks_words() -> None:
    """**A word-subset test over the name is not enough**, and Fletching is
    where it shows: every `Fletch ~|X logs|~ into shafts` task contains the
    word `logs`, so the magic one reads as describing the plain-log recipe
    too - `names_variant`'s "must not match a task that merely says furnace"
    arriving through a different door. The `Items` list says `Magic logs` and
    stops there."""
    def shaft(log: str, made: float) -> Recipe:
        return Recipe(
            page="Arrow shaft", output="Arrow shaft", output_quantity=made,
            skill="Fletching", level=1, experience=made / 3.0, ticks=2,
            materials=(Material(name=log, quantity=1.0),),
        )

    plain, magic = shaft("Logs", 15.0), shaft("Magic logs", 90.0)
    magic_task = {"Items": ["Magic logs*", "Fletching knife[+]"], "Primary": True}

    assert material_candidates(magic_task, [plain, magic], []) == (magic,)


def test_a_group_the_variant_already_resolved_is_not_widened() -> None:
    """Applied after the variant partition and only where that left more than
    one candidate, so the twelve bar pairs keep what `variant_candidates` gave
    them."""
    one = Recipe(
        page="Bronze bar", output="Bronze bar", output_quantity=1.0, skill="Smithing",
        level=1, experience=6.2, ticks=3, materials=(), variant="Superheat",
    )

    assert material_candidates({"Items": []}, [one], []) == (one,)


def test_the_markers_are_stripped_before_comparing() -> None:
    """`Magic logs*` says the action consumes it and `Fire rune[+]` says any
    member of a family will do - the same two markers `estimate` strips."""
    assert stocks({"Items": ["Magic logs*", "Fire rune[+]", " "]}) == frozenset(
        {"magic logs", "fire rune"}
    )


def test_an_alias_registers_beside_the_name_the_wiki_renamed() -> None:
    """`Bronze javelin heads` became `Bronze javelin tips` on 5 November 2025;
    upstream's export still says `heads`, so the exact join found nothing until
    the wiki's own redirect was consulted."""
    by_output = {"bronze javelin tips": _BRONZE[:1]}

    merged = with_aliases(by_output, {"Bronze javelin heads": "Bronze javelin tips"})

    assert merged["bronze javelin heads"] == _BRONZE[:1]
    assert merged["bronze javelin tips"] == _BRONZE[:1]


def test_an_alias_never_displaces_a_real_recipe() -> None:
    """The wiki redirecting `X` to `Y` says nothing about a recipe whose own
    output is `X`. Letting the redirect win there would trade a real join for a
    guessed one, so this is additive only."""
    by_output = {"bronze bar": _BRONZE, "runite bar": ()}

    merged = with_aliases(by_output, {"Bronze bar": "Runite bar"})

    assert merged["bronze bar"] == _BRONZE


def test_an_alias_pointing_nowhere_is_dropped() -> None:
    """A redirect whose target has no recipe is not a join, and keeping it
    would grow the index without ever changing an answer."""
    assert with_aliases({"bronze bar": _BRONZE}, {"Old name": "Something else"}) == {
        "bronze bar": _BRONZE
    }


def test_unjoined_outputs_asks_only_about_names_a_recipe_could_answer() -> None:
    """**Titles, never sentences.** `Output` is upstream's own name for the
    thing and the marked span is the item the task names - both are titles a
    wiki page could have. `join_keys`' verb-stripped key is a sentence, and
    handing thousands of those to the wiki asks questions whose answer is
    always no.

    The span used to be left out with the sentence, which is what kept a
    challenge carrying no `Output` from ever being asked about - most of
    Construction's furniture, including the `Demon throne` the wiki has filed
    under `Demonic throne` all along."""
    info = ChunkInfo(
        {
            "challenges": {
                "Smithing": {
                    "Smith ~|bronze javelin heads|~": {
                        "Primary": True,
                        "Output": "Bronze javelin heads",
                    },
                    "Smelt a ~|bronze bar|~": {"Primary": True, "Output": "Bronze bar"},
                    "Repair a broken ~|strut|~ in the Motherlode Mine": {"Primary": True},
                    "Smith a ~|secondary|~": {"Primary": False, "Output": "Secondary"},
                }
            }
        }
    )

    wanted = unjoined_outputs(info, {"Smithing": _BRONZE})

    # `Bronze bar` joined and the non-primary row is not a training method.
    # The strut offers no `Output` and is asked about by its span alone - the
    # sentence it sits in ("a broken strut in the Motherlode Mine") never is.
    assert wanted == ("Bronze javelin heads", "Strut")


def test_the_credit_is_per_unit_of_output_not_per_action() -> None:
    """**Superglass Make pays 180 experience and returns 28.8 molten glass.**
    Taking the action's experience credited nine times what a piece is worth
    and made glassblowing the entire Crafting climb - 146.3h to 101.9h off one
    bad number. The walk charges the challenge once per *item*, so the credit
    has to be per item too.

    Where the variants disagree the smallest is taken: this number makes a
    method look faster, and the walk cannot say which variant it used.
    """
    info = ChunkInfo(
        {
            "challenges": {
                "Crafting": {
                    "Craft ~|molten glass|~": {"Primary": True, "Output": "Molten glass"},
                }
            }
        }
    )
    furnace = Recipe(
        page="Molten glass", output="Molten glass", output_quantity=1.0,
        skill="Crafting", level=1, experience=20.0, ticks=2,
        materials=(Material(name="Bucket of sand", quantity=1.0),),
    )
    superglass = Recipe(
        page="Molten glass", output="Molten glass", output_quantity=28.8,
        skill="Crafting", level=77, experience=180.0, ticks=6,
        materials=(Material(name="Bucket of sand", quantity=18.0),),
        variant="Superglass Make - giant seaweed",
    )

    found = challenge_experience(info, {"Crafting": [furnace, superglass]})

    skill, paid = found["Craft ~|molten glass|~"]
    assert skill == "Crafting"
    assert paid == pytest.approx(180.0 / 28.8), "per piece, and the lower of the two"


def test_an_untimed_recipe_offers_no_credit() -> None:
    """`rate_for` refuses an untimed recipe, so crediting one would pay
    experience for a route the walk never took."""
    info = ChunkInfo(
        {"challenges": {"Herblore": {"Mix a ~|raw x|~": {"Primary": True, "Output": "X"}}}}
    )
    untimed = Recipe(
        page="X", output="X", output_quantity=1.0, skill="Herblore",
        level=1, experience=10.0, ticks=None,
        materials=(Material(name="Raw x", quantity=1.0),),
    )

    assert challenge_experience(info, {"Herblore": [untimed]}) == {}
    # The engine states its own durations rather than being handed them: a yew
    # tree is the one the wiki left blank in a family it times everywhere else.
    stated = ChunkInfo(
        {
            "challenges": {
                "Construction": {
                    "Plant a ~|yew tree|~": {"Primary": True, "Output": "Yew tree (Construction)"}
                }
            }
        }
    )
    yew = dataclasses.replace(untimed, output="Yew tree (Construction)", skill="Construction")
    assert challenge_experience(stated, {"Construction": [yew]})


def test_a_method_whose_inputs_have_no_route_keeps_no_scraped_rate() -> None:
    """**A dropped method used to keep its guide rate and pay nothing for
    materials.** `rate_for` returns `None` when an input has no route - rightly
    - but it is also the only source of `material_seconds_per_xp`, so the
    scrape then ranked as though the ingredients were free, and the
    ingredients in question are precisely the ones too hard to price.

    `Mix an ~|ancient mix|~` needs an `Ancient brew(2)` the map cannot route,
    so `wiki:herblore`'s 522,500/hr stood against recipe-priced neighbours at
    30,546 and took the top four bands of the skill.
    """
    training = {
        "Mix an ~|ancient mix|~": {"Herblore": Rate(522_500.0, "wiki:herblore", "exact")},
        "Mix a ~|super restore|~": {"Herblore": Rate(30_546.0, "recipe", "computed")},
        "Catch a ~|leaping trout|~": {"Fishing": Rate(3_841.0, "computed:gathering", "modelled")},
    }

    kept = refuse_dropped(training, ["Mix an ~|ancient mix|~", "Catch a ~|leaping trout|~"])

    assert "Mix an ~|ancient mix|~" not in kept
    assert kept["Mix a ~|super restore|~"]["Herblore"].value == 30_546.0
    # **A modelled rate survives**: a model answering for a whole activity is
    # not a claim about a recipe's inputs.
    assert kept["Catch a ~|leaping trout|~"]["Fishing"].value == 3_841.0


def test_a_hand_pin_survives_being_dropped() -> None:
    """As everywhere else: someone wrote that number down deliberately."""
    training = {"Mix a ~|thing|~": {"Herblore": Rate(1.0, "hand: measured", "exact")}}

    assert refuse_dropped(training, ["Mix a ~|thing|~"], pinned={"Mix a ~|thing|~"})


def test_a_dose_is_a_fallback_join_not_a_first_choice() -> None:
    """**A potion's dose is a vocabulary difference as often as a real one.**
    Upstream calls a challenge's output `Super combat potion(3)` where the only
    recipe makes a `(4)`. But a challenge whose own dose *is* made must keep
    it - an attack potion is not a four-dose recipe."""
    keys = join_keys({"Output": "Attack potion(3)"}, "Mix an ~|attack potion|~")

    assert keys[0] == "Attack potion(3)", "the exact output comes first"
    assert "Attack potion(4)" in keys
    assert keys.index("Attack potion(3)") < keys.index("Attack potion(4)")


def test_a_bare_name_is_offered_each_dose() -> None:
    """`join_keys`' verb-stripped key carries no dose, which is what kept
    `Extreme potion(3)` from reaching `Extreme energy potion(3)`."""
    keys = join_keys({}, "Mix an ~|extreme energy potion|~")

    assert "extreme energy potion" in keys
    assert "extreme energy potion(3)" in keys


class TestTheItemsDecideWhenTheOutputIsWrong:
    """**`Output` is upstream's claim about what is made and `Items` its claim
    about what it is made from.**

    Upstream files `Mix a ~|divine magic potion|~` under `Divine ranging
    potion(3)` and `Mix a ~|divine battlemage potion|~` under `Divine bastion
    potion(3)` - two plain data errors, each of which put two tasks on one
    recipe and got both refused as ambiguous. Their own `Items` say `Magic
    potion[+]` and `Battlemage potion[+]`, and `join_keys` already carried the
    right output further down the list.
    """

    MAGIC = {
        "Output": "Divine ranging potion(3)",
        "Items": ["Magic potion[+]*", "Crystal dust*"],
        "Level": 78,
        "Primary": True,
    }

    def _corpus(self) -> dict[str, tuple[Recipe, ...]]:
        def potion(name: str, base: str) -> Recipe:
            return _recipe(
                f"Divine {name} potion(3)",
                skill="Herblore",
                experience=100.0,
                ticks=2,
                materials=(
                    Material(name=f"{base}(3)", quantity=1.0),
                    Material(name="Crystal dust", quantity=1.0),
                ),
            )

        return {
            "divine ranging potion(3)": (potion("ranging", "Ranging potion"),),
            "divine magic potion(3)": (potion("magic", "Magic potion"),),
        }

    def test_the_task_takes_the_recipe_its_items_own(self) -> None:
        output, found = recipe_rates._joined("Mix a ~|divine magic potion|~", self.MAGIC, self._corpus(), {}, {})

        assert output.lower() == "divine magic potion(3)"
        assert found[0].materials[0].name == "Magic potion(3)"

    def test_a_dose_is_a_vocabulary_difference_here_too(self) -> None:
        """Upstream writes the family - `Magic potion[+]` - where a
        `{{Recipe}}` writes the strength it consumes, `Magic potion(3)`.
        Compared literally the two never meet, which is why every divine potion
        disowned its own recipe."""
        recipe = self._corpus()["divine magic potion(3)"][0]

        assert recipe_rates.names_material(recipe, self.MAGIC)

    def test_a_named_strength_is_still_a_statement(self) -> None:
        """Doses are only dropped once the literal comparison has failed, so a
        challenge naming a *particular* strength still says so."""
        exact = {**self.MAGIC, "Items": ["Magic potion(3)*", "Crystal dust*"]}
        recipe = self._corpus()["divine magic potion(3)"][0]

        assert recipe_rates.names_material(recipe, exact)

    def test_it_is_a_preference_and_not_a_filter(self) -> None:
        """Where nothing the challenge owns joins, the first key still wins -
        so a challenge listing no items, or a family no recipe names, prices
        exactly as it did before this existed."""
        itemless = {"Output": "Divine ranging potion(3)", "Primary": True}

        output, _ = recipe_rates._joined(
            "Mix a ~|divine ranging potion|~", itemless, self._corpus(), {}, {}
        ) or ("", ())

        assert output.lower() == "divine ranging potion(3)"


class TestTheMarkupNamesTheThing:
    """`~|...|~` wraps the item a task names, which is what upstream writes it
    for - and it is the answer where the task carries no `Output` and says
    where the work happens instead."""

    def test_a_facility_in_the_name_does_not_stop_the_join(self) -> None:
        """`Craft a ~|toy cat|~ on a crafting table 4` verb-strips to `toy cat
        on a crafting table 4`, which is a facility rather than a thing. Eight
        Crafting challenges share that shape."""
        keys = recipe_rates.join_keys(
            {"Items": ["Clockwork*", "Plank*"], "Level": 85, "Primary": True},
            "Craft a ~|toy cat|~ on a crafting table 4",
        )

        assert "toy cat" in keys
        assert keys.index("toy cat") > keys.index("toy cat on a crafting table 4")

    def test_it_comes_after_the_output_so_it_can_only_fill_a_gap(self) -> None:
        """Which is what keeps `Craft a ~|nature rune|~ with guardian essence`
        on the minigame rather than collapsing onto the plain altar rune this
        would otherwise name."""
        keys = recipe_rates.join_keys(
            {"Output": "Nature rune", "Primary": True},
            "Craft a ~|nature rune|~ with guardian essence",
        )

        assert keys[0] == "Nature rune"
        assert keys.index("Nature rune") < keys.index("nature rune")


class TestAnAnchorIsTheWikiSection:
    """Upstream writes `~|wooden hull#Raft|~`, and the wiki has one `Wooden
    hull` page carrying three `{{Recipe}}`s labelled `Raft`, `Skiff` and
    `Sloop`. The page is what the thing answers to; the anchor tells the three
    apart, and it does so through the machinery that was already there."""

    def test_the_page_half_is_offered_as_a_key(self) -> None:
        keys = recipe_rates.join_keys(
            {"Items": ["Raft", "Logs*", "Rope*", "Swamp tar*"], "Level": 1},
            "Build a ~|wooden hull#Raft|~",
        )

        # Case-folded at the join, as every key here is.
        assert "wooden hull" in keys

    def test_it_is_the_last_key_so_it_can_only_fill_a_gap(self) -> None:
        """An anchor is usually a place - `coal rock#Miscellania`,
        `soil#Fossil Island` - so the page is offered after everything upstream
        states outright, and the corpus decides whether it means anything."""
        keys = recipe_rates.join_keys(
            {"Output": "Wooden hull parts"}, "Build a ~|wooden hull#Raft|~"
        )

        assert keys[0] == "Wooden hull parts"
        # **After every plain form, so it can only fill a gap.** Not literally
        # last any more - `join_keys` appends an `(empty)` variant of every
        # key after this - but still behind everything the task states
        # directly.
        assert "wooden hull" in keys
        assert keys.index("wooden hull") > keys.index("Wooden hull parts")

    def test_the_anchor_still_reaches_variant_candidates(self) -> None:
        """**Nothing else had to be done about it.** The anchor stays in the
        task's own words, so `names_variant` reads `Raft` out of them exactly
        as it reads `Superheat` out of `with superheat item` - which is why
        this change is one key rather than a variant mechanism."""
        assert recipe_rates.names_variant("Raft", "Build a ~|wooden hull#Raft|~")
        assert not recipe_rates.names_variant("Sloop", "Build a ~|wooden hull#Raft|~")

    def test_a_task_without_an_anchor_is_untouched(self) -> None:
        keys = recipe_rates.join_keys({}, "Build a ~|wooden fence|~")

        assert keys[0] == "wooden fence"
        assert all("#" not in key for key in keys)


class TestASkillSuffixIsTheWikiDisambiguator:
    """The wiki disambiguates by skill where the plain name collides with
    something else's - `thistle (Construction)` next to Farming's `Thistle`,
    a different thing entirely. Upstream's own markup carries the plain name,
    so the suffix only has to be tried."""

    def test_the_suffixed_key_is_offered_last(self) -> None:
        keys = recipe_rates.join_keys({}, "Build a ~|thistle|~", "Construction")

        assert "thistle (Construction)" in keys
        assert keys.index("thistle (Construction)") > keys.index("thistle")

    def test_no_skill_means_no_suffix_offered(self) -> None:
        """A caller that has not threaded a skill through loses nothing it
        had - it just cannot reach this key."""
        keys = recipe_rates.join_keys({}, "Build a ~|thistle|~")

        assert "thistle (Construction)" not in keys
        # The skill suffix specifically; `join_keys` offers an `(empty)`
        # variant of every key regardless, which is a different fallback.
        assert not any(key.endswith(" (Construction)") for key in keys)


class TestATrailingCountIsTheTasksOwnVocabulary:
    """`~|rune case 1|~`, `~|rune case 2|~` and `~|rune case 3|~` are three
    tasks for a wiki page with no numbered variants at all - `Rune case`
    carries `Elemental`/`Low catalytic`/`High catalytic`, told apart by which
    runes the task stocks rather than by a digit anywhere in the recipe."""

    def test_the_bare_page_is_offered(self) -> None:
        keys = recipe_rates.join_keys({}, "Build a ~|rune case 1|~")

        assert "rune case" in keys
        assert keys.index("rune case") > keys.index("rune case 1")

    def test_a_task_with_no_trailing_digit_is_untouched(self) -> None:
        """`wooden fence` ends in a letter, so nothing is stripped from it -
        the dose fallback still runs, which is what the digits in the result
        are."""
        keys = recipe_rates.join_keys({}, "Build a ~|wooden fence|~")

        assert keys[0] == "wooden fence"
        assert "fence" not in keys
        assert "wooden" not in keys

    def test_material_candidates_still_picks_the_right_variant(self) -> None:
        """Offering the bare page is the whole mechanism - `material_candidates`
        already does the rest, exactly as it does for every other unlabelled
        variant."""
        recipes = (
            _recipe(
                "Rune case", level=41, experience=190.0, ticks=5,
                materials=(Material("Air rune", 1.0),), variant="Elemental",
            ),
            _recipe(
                "Rune case", level=41, experience=212.0, ticks=5,
                materials=(Material("Body rune", 1.0),), variant="Low catalytic",
            ),
        )
        chosen = recipe_rates.material_candidates(
            {"Items": ["Air rune*"]}, recipes, []
        )

        assert [recipe.variant for recipe in chosen] == ["Elemental"]


class TestMaterialAliasesAreHandVerified:
    """The reverse direction from `HAND_ALIASES`: a recipe's own material name
    taken to the export's, so the item walk can find a route. Each entry is
    checked against its own wiki page."""

    def test_a_charge_suffix_the_export_models_and_the_recipe_does_not(self) -> None:
        """Upstream's own `Items` for all four challenges that want one say
        `Black mask (10)`, so the mapping is upstream's rather than a guess."""
        assert recipe_rates.MATERIAL_ALIASES["Black mask"] == "Black mask (10)"

    def test_a_rename_the_output_fetch_cannot_see(self) -> None:
        """`wiki_aliases.json` asks about *outputs*; this is the same
        vocabulary lag on the material axis. The item was renamed `sack` ->
        `sac` on 30 June 2026, the wiki followed and the export has not."""
        assert recipe_rates.MATERIAL_ALIASES["Araxyte venom sac"] == (
            "Araxyte venom sack"
        )

    def test_a_redirect_the_output_fetch_cannot_see(self) -> None:
        """The cleanest entry here: `Crab meat` and `Giant crab meat` are one
        wiki page and one item id, so this is a MediaWiki redirect seen on the
        material axis where `wiki_aliases.json` cannot look."""
        assert recipe_rates.MATERIAL_ALIASES["Giant crab meat"] == "Crab meat"

    def test_a_redirect_upstream_is_inconsistent_about(self) -> None:
        """`Grimy buchu` redirects to `Grimy buchu leaf`, and upstream writes
        the grimy form without the word and the clean form with it - so all
        four Chambers of Xeric buchu methods joined their recipe and were
        dropped for an input the raid plainly grows, while golpar and noxifer
        beside them priced."""
        assert recipe_rates.MATERIAL_ALIASES["Grimy buchu leaf"] == "Grimy buchu"

    @pytest.mark.real_export
    def test_upstream_really_does_spell_the_two_forms_differently(
        self, real_export: ChunkInfo
    ) -> None:
        grown = real_export.challenges["Farming"]["Grow a ~|grimy buchu|~"]
        cleaned = real_export.challenges["Herblore"]["Clean a ~|grimy buchu leaf|~"]

        assert grown.get("Output") == "Grimy buchu"
        assert cleaned.get("Output") == "Buchu leaf"

    def test_the_gnome_dough_entries_were_retired_rather_than_kept(self) -> None:
        """**They were the wrong fix, not an obsolete one.** `Raw batta` and
        its two siblings were mapped to `Gianne dough` because the wiki
        appeared to state no `{{Recipe}}` for pressing dough into a tin. It
        states one - the recipe just pays no skill, and the per-skill Bucket
        sweep could not see it. `remote/recipes.parse_unskilled` fetches those
        now, and 53 materials had no route for the same reason: an alias each
        would have been 53 hand entries."""
        for raw in ("Raw batta", "Raw crunchies", "Raw gnomebowl"):
            assert raw not in recipe_rates.MATERIAL_ALIASES

    def test_they_run_the_opposite_way_to_the_output_aliases(self) -> None:
        """Conflating the two would search the wrong dictionary - one takes an
        export name to a wiki title, the other a wiki material to an export
        name."""
        assert not set(recipe_rates.MATERIAL_ALIASES) & set(
            recipe_rates.HAND_ALIASES
        )


class TestUnroutableNamesTheBlockingInput:
    """`rate_for` returns a bare `None` because it is the hot path and needs
    a yes-or-no; this is the diagnosis behind it, walked only once that has
    already failed."""

    def _refuses(self, *names: str) -> Callable[[str, float], float | None]:
        def priced(item: str, quantity: float) -> float | None:
            return None if item in names else 1.0

        return priced

    def test_the_first_unroutable_material_is_named(self) -> None:
        recipe = _recipe(
            "Volcanic theme",
            materials=(Material("Granite (5kg)", 2.0), Material("Onyx", 6.0)),
        )

        assert recipe_rates.unroutable([recipe], self._refuses("Granite (5kg)")) == (
            "Granite (5kg)"
        )

    def test_everything_routing_names_nothing(self) -> None:
        """Not "nothing was wrong" - `rate_for` also refuses a recipe with no
        tick cost, before its materials are ever asked about."""
        recipe = _recipe("Thing", materials=(Material("Plank", 2.0),))

        assert recipe_rates.unroutable([recipe], _free) == ""

    def test_a_returned_material_is_never_blamed(self) -> None:
        """Skipped for the reason `material_seconds` skips it: destroying the
        object returns the sword, so the loop never buys a second."""
        recipe = _recipe(
            "Darklight (mounted)",
            materials=(Material("Teak plank", 2.0), Material("Darklight", 1.0)),
        )

        assert recipe_rates.unroutable([recipe], self._refuses("Darklight")) == ""


class TestAStatedInstantIsChargedOneTick:
    """**`ticks = 0` is a claim and `ticks = ""` is a blank**, and the join
    used to refuse both. The wiki says the *game* imposes no delay; a player
    still has to click, and two actions cannot resolve in one tick, so one
    tick is the shortest cycle the game allows - a ceiling on the rate rather
    than a fitted number."""

    def test_the_floor_is_one_tick(self) -> None:
        assert recipe_rates.ZERO_TICK_TICKS == 1.0
        assert recipe_rates.ticks_for(_recipe("Thing", ticks=0.0)) == 1.0

    def test_a_published_duration_is_untouched(self) -> None:
        assert recipe_rates.ticks_for(_recipe("Thing", ticks=3.0)) == 3.0

    def test_a_blank_still_drops_the_method(self) -> None:
        """Which is the half that must not change: an untimed action priced at
        no time is the fastest method in the game."""
        assert recipe_rates.ticks_for(_recipe("Thing", ticks=None)) is None
        assert rate_for([_recipe("Thing", ticks=None)], _free) is None

    def test_a_stated_duration_beats_the_floor(self) -> None:
        """**A module that counted the cycle wins**, because it is answering a
        different question: `costing/chisel.py` says a dark essence block is
        genuinely free on a run already being paid for, and
        `costing/herblore.py` counts the bank trip a clean herb sits inside.
        Both target recipes the wiki marks `0`, so a floor that ignored them
        would silently retire two modules."""
        recipe = _recipe("Dark essence fragments", ticks=0.0)

        assert recipe_rates.ticks_for(recipe, {"Dark essence fragments": 0.0}) == 0.0
        assert recipe_rates.ticks_for(recipe, {"Dark essence fragments": 18 / 28}) == 18 / 28

    def test_a_stated_duration_still_only_fills_an_untimed_action(self) -> None:
        recipe = _recipe("Thing", ticks=4.0)

        assert recipe_rates.ticks_for(recipe, {"Thing": 99.0}) == 4.0

    def test_the_rate_it_produces(self) -> None:
        """One tick and, since this recipe eats one thing, one action's share
        of a bank trip - the same cycle any other recipe is charged."""
        recipe = _recipe(
            "Thing", ticks=0.0, experience=6.0, materials=(Material("Bit", 1.0),)
        )
        found = rate_for([recipe], _free)

        assert found is not None
        _, rate, _ = found
        assert rate == pytest.approx(
            6.0 * 3600.0 / (TICK_SECONDS + ACTION_OVERHEAD_SECONDS)
        )

    def test_it_is_slower_than_reading_the_zero_literally(self) -> None:
        """Which is the point: a literal zero on a recipe that eats nothing is
        an infinite rate, and `rate_for`'s `seconds <= 0` guard used to be the
        only thing between the corpus and one."""
        instant = _recipe("Thing", ticks=0.0, experience=6.0)
        found = rate_for([instant], _free)

        assert found is not None
        assert found[1] == pytest.approx(6.0 * 3600.0 / TICK_SECONDS)


class TestOneChallengeUnderTwoSkills:
    """**The key is `(task, skill)` and used to be the task alone**, so a
    challenge upstream files under both skills it pays kept only whichever
    skill this loop reached last - in *alphabetical* order, which is as silent
    a failure as this project has had. `Fletch a ~|wolfbone arrowtip|~` kept
    Fletching and read `unpriced` under Crafting."""

    _INFO = ChunkInfo(
        {
            "challenges": {
                "Crafting": {"Make a ~|thing|~": {"Primary": True, "Output": "Thing"}},
                "Fletching": {"Make a ~|thing|~": {"Primary": True, "Output": "Thing"}},
            }
        }
    )
    _RECIPES = {
        "Crafting": (_recipe("Thing", skill="Crafting", experience=10.0),),
        "Fletching": (_recipe("Thing", skill="Fletching", experience=40.0),),
    }
    _VALID = {
        "Crafting": {"Make a ~|thing|~": True},
        "Fletching": {"Make a ~|thing|~": True},
    }

    def test_both_skills_are_priced(self) -> None:
        priced, _ = computed_rates(self._INFO, self._VALID, self._RECIPES, _free)

        assert set(priced) == {
            ("Make a ~|thing|~", "Crafting"),
            ("Make a ~|thing|~", "Fletching"),
        }

    def test_each_keeps_its_own_experience(self) -> None:
        priced, _ = computed_rates(self._INFO, self._VALID, self._RECIPES, _free)

        assert priced["Make a ~|thing|~", "Crafting"].experience == 10.0
        assert priced["Make a ~|thing|~", "Fletching"].experience == 40.0

    def test_apply_writes_both(self) -> None:
        priced, _ = computed_rates(self._INFO, self._VALID, self._RECIPES, _free)
        merged = apply({}, priced)

        assert set(merged["Make a ~|thing|~"]) == {"Crafting", "Fletching"}

    def test_they_are_not_ambiguous_with_each_other(self) -> None:
        """`ActionRate.key` leads with the skill, so two skills paying for one
        action are two answers rather than one recipe describing two tasks."""
        priced, _ = computed_rates(self._INFO, self._VALID, self._RECIPES, _free)
        merged = apply(
            {"Make a ~|thing|~": {"Crafting": Rate(5.0, "mmg", "exact")}}, priced
        )

        assert merged["Make a ~|thing|~"]["Crafting"].source.startswith("recipe")


class TestTheCraftingHandAliases:
    """Four names the join missed, each checked against its own wiki page.
    Two are a **state** the recipe's output carries and upstream's does not;
    three are a **family** where upstream names no variant and the wiki has a
    page per colour."""

    def test_a_state_the_recipe_output_carries(self) -> None:
        """Chiselling a serpentine visage makes a helm the wiki titles
        `(uncharged)`, because scales are what charge it afterwards. Glass
        blows into an `Empty fishbowl`, which is the filled one's name on the
        wiki. Levels agree exactly on both - 52 and 42."""
        assert recipe_rates.HAND_ALIASES["Serpentine helm"] == (
            "Serpentine helm (uncharged)"
        )
        assert recipe_rates.HAND_ALIASES["Fishbowl"] == "Empty fishbowl"

    def test_a_family_where_every_variant_is_identical(self) -> None:
        """Four toy horseys, nine snelms and every dyed cape agree on level,
        experience and ticks - so the alias fixes which *material* the walk
        reaches rather than what the method pays."""
        assert recipe_rates.HAND_ALIASES["toy horsey"] == "Grey toy horsey"
        assert recipe_rates.HAND_ALIASES["snelm"] == "Myre snelm"
        assert recipe_rates.HAND_ALIASES["cape"] == "Blue cape"

    def test_the_heraldic_pair_names_the_cheapest_metal(self) -> None:
        """**96 variants, three metals by sixteen crests**, and the crest is
        invisible to a rate. The metal is only what the base costs, so steel
        is named - `rate_for` maximises, so given all forty-eight it would
        choose the cheapest base itself."""
        assert recipe_rates.HAND_ALIASES["heraldic helmet (construction)"] == (
            "Steel heraldic helm (Arrav)"
        )
        assert recipe_rates.HAND_ALIASES["heraldic kiteshield (construction)"] == (
            "Steel kiteshield (Arrav)"
        )

    def test_the_heraldic_family_really_is_uniform(self) -> None:
        """The whole of the argument, against the shipped corpus: if a game
        update splits the family by metal or crest this fails rather than
        letting one variant stand for ninety-six."""
        from engine.costing.inputs import load_reference

        rows = load_reference(None, None).recipes["Crafting"]
        helms = {
            (r.level, r.experience, r.ticks)
            for r in rows
            if "heraldic helm" in r.output.lower()
        }
        shields = {
            (r.level, r.experience, r.ticks)
            for r in rows
            if r.materials and r.materials[0].name.endswith("kiteshield")
        }

        assert helms == {(38, 37.0, 6.0)}
        assert shields == {(43, 40.0, 6.0)}

    def test_the_lowercase_suffix_was_never_the_problem(self) -> None:
        """`by_output` is matched case-insensitively, so upstream's
        `(construction)` would have found a `(Construction)` page carrying a
        recipe. That page is prose; the recipes live on the 96 variants."""
        recipes = {"heraldic helmet (construction)": (_recipe("X"),)}

        assert "heraldic helmet (construction)" in recipe_rates.with_aliases(
            recipes, recipe_rates.HAND_ALIASES
        )

    @pytest.mark.real_export
    def test_the_family_keys_are_upstreams_own_and_unambiguous(
        self, real_export: ChunkInfo
    ) -> None:
        """**`cape` is a generic word**, so the check that matters is that
        exactly one primary challenge in the whole export offers it."""
        from engine.costing.recipe_rates import join_keys

        for key in ("cape", "snelm", "toy horsey"):
            offering = [
                task
                for skill, challenges in real_export.challenges.items()
                if isinstance(challenges, dict)
                for task, body in challenges.items()
                if isinstance(body, dict)
                and body.get("Primary") is True
                and key in [k.lower() for k in join_keys(body, task, skill)]
            ]
            assert len(offering) == 1, (key, offering)

    def test_an_alias_never_displaces_a_real_recipe(self) -> None:
        """`with_aliases` is additive: a recipe whose own output is `Cape`
        would keep the key. Pinned because these three keys are common
        words."""
        recipes = {"cape": (_recipe("Cape"),)}

        merged = recipe_rates.with_aliases(recipes, {"cape": "Blue cape"})

        assert merged["cape"][0].output == "Cape"


class TestRecipeForTask:
    """`recipe_for_task` re-runs `computed_rates`' own join and selection for
    one task, so `training.trace_option` can get the `Recipe` back -
    `ActionRate` deliberately does not keep it. Pinned against
    `computed_rates`' own answer: the two must never disagree."""

    _INFO = ChunkInfo(
        {
            "challenges": {
                "Crafting": {
                    "Cut a ~|ruby|~": {
                        "Primary": True,
                        "Output": "Ruby",
                        "Items": ["Chisel", "Uncut ruby*"],
                    }
                }
            }
        }
    )
    _RECIPES = {
        "Crafting": (
            _recipe(
                "Ruby",
                skill="Crafting",
                experience=85.0,
                ticks=2,
                materials=(Material("Uncut ruby", 1.0),),
            ),
        )
    }
    _VALID = {"Crafting": {"Cut a ~|ruby|~": True}}

    def test_it_finds_the_same_recipe_computed_rates_picked(self) -> None:
        priced, _ = computed_rates(self._INFO, self._VALID, self._RECIPES, _free)
        wanted = priced["Cut a ~|ruby|~", "Crafting"]

        found = recipe_rates.recipe_for_task(
            self._INFO, self._VALID, self._RECIPES, "Cut a ~|ruby|~", "Crafting", _free
        )

        assert found is not None
        recipe, rate, materials = found
        assert recipe.experience == wanted.experience
        assert rate == pytest.approx(wanted.xp_per_hour)
        assert materials == pytest.approx(wanted.input_seconds)

    def test_the_real_materials_survive_with_their_quantities(self) -> None:
        """The one thing `ActionRate.materials` cannot answer - see its own
        docstring - and the whole reason this function exists rather than
        reading the rate that already won."""
        found = recipe_rates.recipe_for_task(
            self._INFO, self._VALID, self._RECIPES, "Cut a ~|ruby|~", "Crafting", _free
        )

        assert found is not None
        recipe, _rate, _materials = found
        assert recipe.materials == (Material("Uncut ruby", 1.0),)

    def test_an_unknown_task_finds_nothing(self) -> None:
        found = recipe_rates.recipe_for_task(
            self._INFO, self._VALID, self._RECIPES, "Cut a ~|sapphire|~", "Crafting", _free
        )

        assert found is None

    def test_a_task_not_valid_on_this_map_finds_nothing(self) -> None:
        found = recipe_rates.recipe_for_task(
            self._INFO, {"Crafting": {}}, self._RECIPES, "Cut a ~|ruby|~", "Crafting", _free
        )

        assert found is None
