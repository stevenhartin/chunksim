"""Tests for the on-disk derivation cache.

The one that matters is `a hit and a miss are the same derivation` - everything
else here guards the ways a cache can be silently wrong (a stale key that still
loads, a corrupt entry raising instead of missing) rather than merely slow.
"""

from __future__ import annotations

import dataclasses
import pickle
import re
from pathlib import Path
from typing import Any

import pytest

from engine import SOURCES
from engine.costing import dps_bridge, heuristics
from engine.costing.heuristics import Heuristics, Rate
from engine.derive.active_tasks import SkillTasks
from engine.derive.bis import BisResult
from engine.derive.challenges import ChallengeResult
from engine.derive.other_tasks import CategoryTasks, TaskGroup
from engine.derive.pipeline import Derived, MapState, derive, same_answer
from engine.derive.sources import SourceIndex
from engine.model.chunkinfo import ChunkInfo
from engine.store.cache import (
    RECIPES_BLOB_NAME,
    WIKI_RATES_BLOB_NAME,
    blob_path,
    gathering_path,
    map_overrides_path,
    overrides_path,
)
from engine.store.derived_cache import (
    CacheBehaviour,
    Digests,
    PricingDigests,
    RollCache,
    cached_derive,
    cached_enrich,
    decode,
    decode_pricing,
    derivation_key,
    encode,
    enrichment_key,
    pricing_digests,
)

_DIGESTS = Digests(chunkinfo="abc123", tasks_map="def456")


def _chunk_info(**data: Any) -> ChunkInfo:
    return ChunkInfo(data)


def _state(**overrides: Any) -> MapState:
    defaults: dict[str, Any] = {
        "chunk_info": _chunk_info(
            chunks={"100": {"Monster": {"Goblin": True}}},
            drops={"Goblin": {"Bones": {"1": "Always"}}},
            challenges={"Prayer": {"Bury bones": {"Items": ["Bones"], "Level": 1}}},
        ),
        "rules": {},
        "settings": {},
        "manual_sections": {},
        "manual_areas": {},
        "manual_monsters": {},
        "manual_equipment": {},
        "backlogged_sources": {},
        "max_skill": {},
        "passive_skill": {},
        "completed_challenges": {},
        "checked_challenges": {},
        "manual_tasks": {},
        "backlog": {},
        "active_tasks": {},
    }
    defaults.update(overrides)
    return MapState(**defaults)


def _entries(root: Path) -> list[Path]:
    directory = root / "cache" / "derived"
    return sorted(directory.iterdir()) if directory.is_dir() else []


def test_a_hit_and_a_miss_are_the_same_derivation(tmp_path: Path) -> None:
    """The whole point: reading the cache must be indistinguishable from
    computing, or the cache is a bug generator."""
    state, unlocked = _state(), {"100": True}
    expected = derive(state, unlocked)

    miss = cached_derive(state, unlocked, _DIGESTS, root=tmp_path)
    hit = cached_derive(state, unlocked, _DIGESTS, root=tmp_path)

    assert len(_entries(tmp_path)) == 1
    for result in (miss, hit):
        assert same_answer(result, expected)


def test_encoding_round_trips_every_field(tmp_path: Path) -> None:
    derived = derive(_state(), {"100": True})

    restored = decode(encode(derived))

    assert restored is not None
    assert same_answer(restored, derived)
    assert encode(restored) == encode(derived)


def test_the_same_inputs_produce_the_same_key() -> None:
    """Determinism across processes is what lets parallel workers share
    entries without coordinating."""
    assert derivation_key(_state(), {"100": True}, _DIGESTS) == derivation_key(
        _state(), {"100": True}, _DIGESTS
    )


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
        ("construction_locked", True),
    ],
)
def test_any_change_to_the_state_changes_the_key(field: str, value: Any) -> None:
    base = derivation_key(_state(), {"100": True}, _DIGESTS)

    assert derivation_key(_state(**{field: value}), {"100": True}, _DIGESTS) != base


def test_a_different_unlocked_set_changes_the_key() -> None:
    """`unlock` and `simulate` derive states the map itself never had."""
    base = derivation_key(_state(), {"100": True}, _DIGESTS)

    assert derivation_key(_state(), {"100": True, "101": True}, _DIGESTS) != base
    # Order is not identity: the same set keyed either way is the same state.
    assert derivation_key(_state(), {"101": True, "100": True}, _DIGESTS) == derivation_key(
        _state(), {"100": True, "101": True}, _DIGESTS
    )


@pytest.mark.parametrize("digests", [Digests("other", "def456"), Digests("abc123", "other")])
def test_new_reference_data_changes_the_key(digests: Digests) -> None:
    """A re-run `chunksim chunkinfo` must not be served last week's answer."""
    assert derivation_key(_state(), {"100": True}, digests) != derivation_key(
        _state(), {"100": True}, _DIGESTS
    )


def _archived() -> dict[str, tuple[str, ...]]:
    """What `store/archive.hpp` writes of each class: `{class: its fields}`."""
    text = (SOURCES / "store" / "archive.hpp").read_text("utf-8")
    listed = re.findall(r"void fields\(A& a, ([\w:]+)& v\)\s*\{\s*a\((.*?)\);", text, re.S)
    return {name.rpartition("::")[2]: tuple(re.findall(r"v\.(\w+)", body)) for name, body in listed}


_ARCHIVED_CLASSES = [
    SourceIndex, ChallengeResult, BisResult, SkillTasks, TaskGroup, CategoryTasks, Derived,
    *(getattr(heuristics, name) for name in (
        "Rate", "ComputedMethod", "QuestRate", "SlayerTask", "Superior", "MaterialCost", "ShopPrice",
        "MonsterStats", "AttackSpell", "Bone", "Altar", "Crop", "Pickpocket", "Heuristics",
    )),
    dps_bridge.Coverage,
]


@pytest.mark.parametrize("cls", _ARCHIVED_CLASSES, ids=lambda cls: cls.__name__)
def test_the_archive_writes_every_field_of_every_class(cls: type) -> None:
    """**A field nobody wrote reads back empty, and nothing says so.**

    The one way this cache can be wrong rather than merely useless. A class
    `archive.hpp` has no list for does not compile, so a nested result cannot
    be forgotten; a *field* missing from a list can, and `ComputedMethod`'s
    override path once was - every stored enrichment went on serving methods
    without it, and the symptom was a skilling row that had lost its knobs.
    """
    owned = {"arena"} if cls is Derived else set()  # what the names are read into, not a result

    assert set(_archived()[cls.__name__]) == {field.name for field in dataclasses.fields(cls)} - owned


def test_every_class_the_archive_lists_is_checked() -> None:
    assert set(_archived()) == {cls.__name__ for cls in _ARCHIVED_CLASSES}


@pytest.mark.parametrize(
    "blob",
    [b"", b"not a pickle at all", b"\x28\xb5\x2f\xfd\x00", pickle.dumps({"not": "derived"})],
)
def test_an_unusable_entry_reads_as_a_miss(blob: bytes) -> None:
    """Truncated, corrupt, foreign or simply the wrong object - every one of
    them means recompute, and none of them means raise."""
    assert decode(blob) is None


def test_an_entry_cut_anywhere_reads_as_a_miss() -> None:
    whole = encode(derive(_state(), {"100": True}))

    assert decode(whole) is not None
    assert [size for size in range(len(whole)) if decode(whole[:size]) is not None] == []


def test_a_corrupt_entry_is_recomputed_and_replaced(tmp_path: Path) -> None:
    state, unlocked = _state(), {"100": True}
    cached_derive(state, unlocked, _DIGESTS, root=tmp_path)
    entry = _entries(tmp_path)[0]
    entry.write_bytes(b"shredded")

    result = cached_derive(state, unlocked, _DIGESTS, root=tmp_path)

    assert same_answer(result, derive(state, unlocked))
    assert entry.read_bytes() != b"shredded"


def test_refresh_ignores_a_stored_entry_and_rewrites_it(tmp_path: Path) -> None:
    state, unlocked = _state(), {"100": True}
    cached_derive(state, unlocked, _DIGESTS, root=tmp_path)
    entry = _entries(tmp_path)[0]
    entry.write_bytes(encode(derive(_state(rules={"F2P": True}), {})))

    refreshed = cached_derive(state, unlocked, _DIGESTS, root=tmp_path, refresh=True)

    assert same_answer(refreshed, derive(state, unlocked))
    assert decode(entry.read_bytes()) is not None


def test_store_off_computes_without_writing(tmp_path: Path) -> None:
    """How `simulate` keeps its per-roll states out of the cache."""
    result = cached_derive(_state(), {"100": True}, _DIGESTS, root=tmp_path, store=False)

    assert same_answer(result, derive(_state(), {"100": True}))
    assert _entries(tmp_path) == []


def test_store_off_still_reads_an_existing_entry(tmp_path: Path) -> None:
    state, unlocked = _state(), {"100": True}
    cached_derive(state, unlocked, _DIGESTS, root=tmp_path)

    result = cached_derive(state, unlocked, _DIGESTS, root=tmp_path, store=False)

    assert len(_entries(tmp_path)) == 1
    assert same_answer(result, derive(state, unlocked))


# --- which of a simulation's states are kept ---------------------------------


def _roll_cache(behaviour: CacheBehaviour, root: Path, carry_areas: bool = False) -> RollCache:
    return RollCache(_state(), _DIGESTS, behaviour, root, carry_areas)


def test_all_keeps_every_state_it_derives(tmp_path: Path) -> None:
    cache = _roll_cache(CacheBehaviour.ALL, tmp_path)
    state = _state()

    cache.start(state, {"100": True})
    cache.rolled(state, {"100": True, "101": True}, None)

    assert len(_entries(tmp_path)) == 2


def test_extremities_keeps_the_start_but_not_what_it_passes_through(tmp_path: Path) -> None:
    cache = _roll_cache(CacheBehaviour.EXTREMITIES, tmp_path)
    state = _state()

    cache.start(state, {"100": True})
    cache.rolled(state, {"100": True, "101": True}, None)

    assert len(_entries(tmp_path)) == 1


def test_extremities_keeps_the_state_the_run_finished_on(tmp_path: Path) -> None:
    """`keep_final` exists because a run's last roll is only identifiable after
    the loop - it ends at `rolls` or at the first empty pool, and the second is
    a whole iteration late."""
    cache = _roll_cache(CacheBehaviour.EXTREMITIES, tmp_path)
    state, final = _state(), {"100": True, "101": True}
    derived = cache.rolled(state, final, None)
    assert _entries(tmp_path) == []

    cache.keep_final(final, derived)

    key = derivation_key(state, final, _DIGESTS)
    assert [path.name for path in _entries(tmp_path)] == [key]


def test_none_keeps_nothing_at_all(tmp_path: Path) -> None:
    cache = _roll_cache(CacheBehaviour.NONE, tmp_path)
    state = _state()

    derived = cache.start(state, {"100": True})
    cache.keep_final({"100": True}, derived)

    assert _entries(tmp_path) == []


def test_none_does_not_read_the_cache_either(tmp_path: Path) -> None:
    """"None" means "don't touch it", not "no new entries" - so a stored answer
    is not consulted, which is also why it is the slowest setting."""
    state, unlocked = _state(), {"100": True}
    cached_derive(state, unlocked, _DIGESTS, root=tmp_path)
    _entries(tmp_path)[0].write_bytes(encode(derive(_state(rules={"F2P": True}), {})))

    result = _roll_cache(CacheBehaviour.NONE, tmp_path).start(state, unlocked)

    assert same_answer(result, derive(state, unlocked))


def test_keep_final_is_a_no_op_when_every_state_was_already_kept(tmp_path: Path) -> None:
    cache = _roll_cache(CacheBehaviour.ALL, tmp_path)
    state, final = _state(), {"100": True}
    derived = cache.rolled(state, final, None)
    before = _entries(tmp_path)[0].stat().st_mtime_ns

    cache.keep_final(final, derived)

    assert len(_entries(tmp_path)) == 1
    assert _entries(tmp_path)[0].stat().st_mtime_ns == before


def test_a_cached_state_is_the_same_derivation_whichever_behaviour_stored_it(
    tmp_path: Path,
) -> None:
    expected = derive(_state(), {"100": True})

    for behaviour in CacheBehaviour:
        result = _roll_cache(behaviour, tmp_path).start(_state(), {"100": True})
        assert same_answer(result, expected)


# --- the enrichment cache --------------------------------------------------

_PRICING = PricingDigests(rates="r1", overrides="o1", library="l1")


def test_an_enrichment_can_never_collide_with_a_derivation() -> None:
    """They share `cache/derived/`, so one `chunksim derived clean` ages out both.
    A `kind` tag in the material makes that safe by construction rather than
    by the two happening to hash differently."""
    state = _state()

    assert enrichment_key(state, {"100": True}, _DIGESTS, _PRICING) != derivation_key(
        state, {"100": True}, _DIGESTS
    )


@pytest.mark.parametrize("field", ["rates", "overrides", "library"])
def test_every_pricing_input_moves_the_key(field: str) -> None:
    """**The derivation key covers none of these**, which is why an enrichment
    needs its own. Storing one under the plain derivation key would serve
    stale kill rates after a `chunksim heuristics`, an edit to
    `heuristics/overrides.json` or an `osrs-dps` upgrade - and the symptom
    would be a total that failed to move, which is invisible."""
    state = _state()
    moved = dataclasses.replace(_PRICING, **{field: "changed"})

    assert enrichment_key(state, {"100": True}, _DIGESTS, moved) != enrichment_key(
        state, {"100": True}, _DIGESTS, _PRICING
    )


def test_a_pricing_digest_is_not_the_library_version(tmp_path: Path) -> None:
    """`osrs-dps` is installed editable, so its version is `0.0.1` and stays
    there however much of the calculator changes underneath - and a calculator
    change moves every kill rate. The digest is of the source, so it moves."""
    from engine.store.derived_cache import dps_library_digest

    digest = dps_library_digest()

    # Either the extra is absent (empty) or we got a content hash, never a
    # version string.
    assert digest == "" or (len(digest) == 16 and digest != "0.0.1")


def test_an_enrichment_is_computed_once_and_then_read(tmp_path: Path) -> None:
    calls = []
    coverage = dps_bridge.Coverage(monsters=3, offered=4)

    def price() -> tuple[Heuristics, dps_bridge.Coverage]:
        calls.append(1)
        return Heuristics(monsters={"Goblin": Rate(42.0)}), coverage

    state = _state()
    first = cached_enrich(price, state, {"100": True}, _DIGESTS, _PRICING, root=tmp_path)
    second = cached_enrich(price, state, {"100": True}, _DIGESTS, _PRICING, root=tmp_path)

    assert len(calls) == 1
    assert first[0].kills_per_hour("Goblin").value == 42.0
    assert second[0].kills_per_hour("Goblin").value == 42.0
    assert second[1] == coverage, "the coverage half survives the round trip"


def test_refresh_recomputes_an_enrichment(tmp_path: Path) -> None:
    """`--recompute` has to mean the same thing here as for a derivation."""
    values = iter([1.0, 2.0])

    def price() -> tuple[Heuristics, None]:
        return Heuristics(monsters={"Goblin": Rate(next(values))}), None

    state = _state()
    cached_enrich(price, state, {"100": True}, _DIGESTS, _PRICING, root=tmp_path)
    again = cached_enrich(
        price, state, {"100": True}, _DIGESTS, _PRICING, root=tmp_path, refresh=True
    )

    assert again[0].kills_per_hour("Goblin").value == 2.0


def test_a_corrupt_enrichment_is_a_miss_rather_than_a_crash(tmp_path: Path) -> None:
    """Same posture as a corrupt derivation: every failure mode answers "not
    there", because the caller's response to all of them is to recompute."""
    assert decode_pricing(b"not a pickle") is None
    assert decode_pricing(encode(derive(_state(), {"100": True}))) is None, (
        "a stored *derivation* must not read back as an enrichment"
    )


def test_a_carrying_roll_cache_holds_its_states_until_the_run_checks_out(
    tmp_path: Path,
) -> None:
    """**Held, then released - not discarded.**

    A carried state is not this key's answer to give until the run has checked
    itself against a cold derivation, so it waits in memory. `keep_final` is
    the run saying it checked out, and that is when the lot is written.
    """
    state = _state()
    cache = _roll_cache(CacheBehaviour.ALL, tmp_path, carry_areas=True)

    first = derive(state, {"100": True})
    cache.rolled(state, {"100": True}, first)
    cache.rolled(state, {"100": True, "101": True}, first)

    assert _entries(tmp_path) == [], "a carried state reached disk before the check"

    cache.keep_final({"100": True, "101": True}, first)

    assert len(_entries(tmp_path)) == 2, "the checked run should release what it held"


def test_a_run_that_never_checks_out_writes_nothing(tmp_path: Path) -> None:
    """The reason the buffer exists rather than a write-then-retract. A run
    that diverges raises before `keep_final`, so the states it computed are
    still only in memory and go with it."""
    state = _state()
    cache = _roll_cache(CacheBehaviour.ALL, tmp_path, carry_areas=True)

    cache.rolled(state, {"100": True}, derive(state, {"100": True}))
    del cache  # what `simulate_rolls` raising amounts to

    assert _entries(tmp_path) == []


def test_a_carrying_roll_cache_still_reads_what_is_already_there(tmp_path: Path) -> None:
    """Reading is wanted - a stored entry is by definition the cold answer, so
    a hit both skips the work and re-anchors the carry chain on a verified
    state."""
    state = _state()
    unlocked = {"100": True}
    plain = _roll_cache(CacheBehaviour.ALL, tmp_path)
    stored = plain.start(state, unlocked)
    assert len(_entries(tmp_path)) == 1

    carrying = _roll_cache(CacheBehaviour.ALL, tmp_path, carry_areas=True)
    assert same_answer(carrying.rolled(state, unlocked, stored), stored)


def test_the_enrichment_key_covers_every_pricing_digest() -> None:
    """**A digest that has to be remembered is a digest that gets forgotten.**

    This key listed `PricingDigests`' fields by hand and fell behind the
    dataclass twice: `recipes`, so `chunksim recipes` landing after an estimate
    left every stored enrichment holding the recipe-free rates; then
    `map_overrides`, so a per-map correction changed no key and the total
    simply failed to move. Both are the same bug and neither was catchable by
    reading the key - the inputs really had changed and the key said they had
    not. So the assertion is structural: move any field, and the key moves.
    """
    state = _state()
    digests = Digests(chunkinfo="a", tasks_map="b")
    base = PricingDigests(rates="r", overrides="o", library="l", recipes="c")

    keys = {enrichment_key(state, {}, digests, base)}
    for field in dataclasses.fields(PricingDigests):
        moved = dataclasses.replace(base, **{field.name: "moved"})
        keys.add(enrichment_key(state, {}, digests, moved))

    assert len(keys) == 1 + len(dataclasses.fields(PricingDigests)), (
        "some PricingDigests field does not reach the enrichment key"
    )


def test_the_pricing_digests_cover_every_file_the_pricing_reads(tmp_path: Path) -> None:
    """**The other half of the key, and the half that actually broke.**

    `test_the_enrichment_key_covers_every_pricing_digest` proves every *field*
    reaches the key. It cannot prove the fields describe every *file*, and
    that is the gap the gathering tables fell through: `heuristics/gathering.json`
    ships inside the package rather than under `cache/`, so no field watched
    it, the key never moved, and every stored enrichment went on serving the
    scraped rates the model was meant to replace. The symptom was a
    Woodcutting climb reading 176.4h from `wiki:woodcutting` on a machine
    where the model said 210.3h.

    So this walks the files rather than the fields: write one, digest, change
    it, digest again. A file nothing hashes shows up here as two equal
    digests.
    """
    locations = {
        "rates": blob_path(WIKI_RATES_BLOB_NAME, tmp_path),
        "recipes": blob_path(RECIPES_BLOB_NAME, tmp_path),
        "overrides": overrides_path(tmp_path),
        "map_overrides": map_overrides_path("fray", tmp_path),
        "gathering": gathering_path(tmp_path),
    }
    for path in locations.values():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('{"data": {}}', encoding="utf-8")

    for name, path in locations.items():
        before = pricing_digests(tmp_path, "fray")
        path.write_text('{"data": {"moved": true}}', encoding="utf-8")
        after = pricing_digests(tmp_path, "fray")
        assert before != after, f"nothing in PricingDigests watches {name} ({path.name})"


def test_an_installed_build_digests_the_files_that_shipped_with_it(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """**The `_source` half of both fixes, on the build where it is visible.**

    An install that has never had a knob edited and has never run
    `chunksim gather-tables` reads two files from inside the package and
    writes neither. Digesting the *write* paths says both inputs are empty on
    exactly those builds - so two installs with different shipped corrections
    would share a cache key. It resolves to the same file in a checkout, which
    is why this needs a root with no `src/chunksim` under it.
    """
    monkeypatch.setenv("CHUNKSIM_CACHE", str(tmp_path))

    digests = pricing_digests()

    assert digests.overrides != "", "the shipped corrections must reach the key"
    assert digests.gathering != "", "the shipped gathering tables must reach the key"
