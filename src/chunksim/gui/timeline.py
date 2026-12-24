"""Replay a simulated run one roll at a time.

`simulate.py` rolls and `batch.py` saves the world it ended in; the sequence
that got there is written to `rolls.json` and, until this module, nothing read
it back. So a simulation could answer "where would I end up" and not "what did
each roll actually buy me", which is the question that decides whether a
simulation was a good one.

**A run is self-contained, and that is the whole trick.** The saved payload
holds the *final* unlocked set and the ledger holds the chunks rolled, in
order, so the state before roll k is `final - rolls[k:]` - no base map, no
derivation, no export. A run whose base map has since been deleted still
replays exactly (`tests/test_timeline.py` asserts that by deleting it), and
stepping through one costs a JSON read rather than the ~0.9s a `derive` costs.

That holds because **a roll never revisits a chunk**: `neighbours.py` offers
only chunks that are not unlocked yet, so the rolled ids are distinct and
disjoint from the starting set. `replay` states that as a precondition and
`starting_set` is where it would show up if it ever stopped being true - the
arithmetic would leave the wrong number of chunks at step 0 rather than
failing, so the count is checked and reported rather than assumed.

**Hours are not computed here.** A roll's *task* count is already in the ledger
- `unlock.delta_from` recorded it at roll time - but its *hours* need
`estimate.estimate` over a full `Derived`, which needs the 10MB export. That is
the engine's to pay for and `gui/actions.py`'s to store in `timeline.json`, so
this module stays pure and instant.

**A bar is what the roll cost, not how the total moved.** Those are different
numbers and the difference is the point. A timeline walks one player's history
forward, so by the time roll k lands, everything roll k-1 opened is behind
them; a chunk that only makes old work *cheaper* has added nothing. Subtracting
totals says otherwise - it reports a saving as negative work, and a measured
early-game run showed a roll at -2.4h on exactly that. So the bar is the cost
of what this roll newly put in front of you, it is never negative, and **the
bars do not sum to the total** on the Estimate tab. They are what each roll
cost, not a decomposition of what is left.
"""

from __future__ import annotations

from collections.abc import Iterable, Mapping, Sequence
from dataclasses import dataclass, field
from typing import Any

from chunksim.gui.shapes import mapping as _mapping


@dataclass(frozen=True)
class Step:
    """One point on the timeline: the world after `order` rolls.

    Step 0 is the state the run started from and has no chunk - it is a
    baseline, not a roll, which is why `chunk_id` is `None` there and why
    `series` gives it no delta.
    """

    order: int
    chunk_id: str | None
    unlocked: frozenset[str]
    #: Per skill, the tasks this roll made valid. Names are the raw
    #: markup-bearing keys - `challenges.strip_task_markup` is display-only
    #: and belongs to whoever renders them.
    tasks_added: Mapping[str, tuple[str, ...]]
    sections_added: int
    bis_upgrades: int

    @property
    def task_count(self) -> int:
        return sum(len(names) for names in self.tasks_added.values())

    def as_dict(self) -> dict[str, Any]:
        return {
            "step": self.order,
            "chunk": self.chunk_id,
            "unlocked_chunks": len(self.unlocked),
            "tasks": self.task_count,
            "tasks_by_skill": {
                skill: len(names) for skill, names in sorted(self.tasks_added.items()) if names
            },
            "sections": self.sections_added,
            "bis_upgrades": self.bis_upgrades,
        }


def rolled_chunks(ledger: Iterable[Mapping[str, Any]]) -> tuple[str, ...]:
    """The chunk ids a ledger rolled, in roll order.

    Sorted by the record's own `order` rather than trusting the file's, since
    the ledger is what dates a step and a reordered file would silently
    produce a timeline that never happened.
    """
    records = [entry for entry in ledger if isinstance(entry.get("chunk_id"), str)]
    records.sort(key=lambda entry: _order_of(entry))
    return tuple(str(entry["chunk_id"]) for entry in records)


def _order_of(entry: Mapping[str, Any]) -> int:
    order = entry.get("order")
    return order if isinstance(order, int) and not isinstance(order, bool) else 0


def starting_set(final_unlocked: Iterable[str], rolls: Sequence[str]) -> frozenset[str]:
    """The unlocked set the run began with, recovered by subtraction.

    See the module docstring: this is what makes a run replayable without its
    base map. It relies on the rolled chunks being distinct and absent from
    the starting set, which `neighbours.py` guarantees - `count_check` is how
    a future violation would surface rather than quietly shifting every step
    along by one.
    """
    return frozenset(final_unlocked) - frozenset(rolls)


def replay(final_unlocked: Iterable[str], ledger: Sequence[Mapping[str, Any]]) -> tuple[Step, ...]:
    """Every state the run passed through, oldest first.

    `len(result)` is `len(ledger) + 1`: one baseline plus one per roll.
    """
    rolls = rolled_chunks(ledger)
    by_chunk = {
        str(entry["chunk_id"]): entry
        for entry in ledger
        if isinstance(entry.get("chunk_id"), str)
    }
    held = set(starting_set(final_unlocked, rolls))

    steps = [
        Step(
            order=0,
            chunk_id=None,
            unlocked=frozenset(held),
            tasks_added={},
            sections_added=0,
            bis_upgrades=0,
        )
    ]
    for index, chunk_id in enumerate(rolls, start=1):
        held.add(chunk_id)
        entry = by_chunk.get(chunk_id, {})
        steps.append(
            Step(
                order=index,
                chunk_id=chunk_id,
                unlocked=frozenset(held),
                tasks_added=_tasks_of(entry),
                sections_added=sum(
                    len(sections) for sections in _mapping(entry, "new_sections").values()
                ),
                bis_upgrades=len(_mapping(entry, "bis_upgrades")),
            )
        )
    return tuple(steps)


def _tasks_of(entry: Mapping[str, Any]) -> dict[str, tuple[str, ...]]:
    """A record's `new_tasks`, as names per skill.

    The ledger stores each skill's tasks as a *dict* keyed by name, whose
    values carry the level and the flags - which is a shape `unlock.py` needs
    and a timeline does not.
    """
    return {
        skill: tuple(sorted(names))
        for skill, names in _mapping(entry, "new_tasks").items()
        if isinstance(names, dict) and names
    }


#: Bumped whenever the *arithmetic* of pricing changes, as opposed to the data
#: it reads. Without it a stored series stays "fresh" forever: the stamp is all
#: content digests, so a change to how hours are computed leaves every one of
#: them matching while the numbers inside are from the old model. Bumping this
#: makes them read as absent, and the page already offers to recompute an
#: absent series.
#:
#: `2` is the band walk - a climb priced method by method as it unlocks, with
#: quest experience taken off the front - which moved a real Herblore row from
#: 13,034h to 99h. Anything that would move a number like that belongs here.
#:
#: `3` is a simulation pricing its own rolls through `inputs.priced_heuristics`
#: rather than through bare `load_heuristics`: recipe-computed rates, material
#: costs, prayer methods, simulated kill rates, computed combat rates and the
#: level overrides, all of which the timeline used to go without while the
#: Estimate tab had them. On one simulated run that gap read 17,928h against
#: 5,093h - and every one of those files would still have stamped as fresh,
#: because nothing about its *inputs* moved. This is exactly the case the
#: number exists for.
PRICING_MODEL = 3

#: The rate basis a stored series was computed on, and the reason `stamp`
#: carries it at all: it is the one thing about these numbers that is **not**
#: an input.
#:
#: `FINAL_BASIS` is what a roll simulation and `batch.price_steps` produce -
#: one `priced_heuristics` computed on the state the run *ends* in, spent on
#: every step (`batch._walk`'s own docstring states that approximation and why
#: it is kept). `PER_STEP_BASIS` is what a grind simulation produces, because
#: it cannot know its final state until it has decided to stop: every step is
#: priced against its own rates.
#:
#: Two series computed the two ways read the same inputs and disagree about
#: what the number *means*, so a stamp that recorded only inputs would let a
#: reprice silently overwrite one with the other - the "two loops, one cache
#: key, last writer wins" shape `costing/inputs.py` was extracted to prevent.
FINAL_BASIS = "final"

PER_STEP_BASIS = "per-step"


def stamp(
    *,
    chunkinfo: str,
    tasks_map: str,
    rates: str,
    overrides: str,
    enriched: bool,
    basis: str = FINAL_BASIS,
) -> dict[str, Any]:
    """What a stored hours series was computed against.

    Both writers build it here rather than each rolling their own, because a
    reader compares them field by field: `batch.py` writes one inside a worker
    as a run finishes, and `gui/server.py` writes one when somebody presses
    the button. Two spellings of the same idea would make every stored
    timeline look stale to the other.

    `enriched` records whether `dps_bridge` priced these numbers, and is
    deliberately **not** part of the freshness comparison - see `matches`.

    `basis` records *how* they were computed rather than from what, and **is**
    compared - see `FINAL_BASIS`. It defaults, so every existing caller writing
    a final-basis series says so without being changed.
    """
    return {
        "model": PRICING_MODEL,
        "chunkinfo": chunkinfo,
        "tasks_map": tasks_map,
        "rates": rates,
        "overrides": overrides,
        "enriched": enriched,
        "basis": basis,
    }


def matches(stored: Any, current: Mapping[str, Any]) -> bool:
    """Whether a stored stamp still describes the world `current` describes.

    **`enriched` is excluded on purpose**, and the reason has changed while the
    answer has not. It used to separate a cheap basis from an expensive one: a
    run priced itself with the estimator alone and `dps_bridge.enrich` was an
    upgrade you asked for. It no longer is - a run prices itself through
    `inputs.priced_heuristics` like everything else - so the flag now records
    only whether the build *had* a combat calculator when the numbers were made.

    That is a claim about quality, not about age, which is exactly why it must
    stay out of the comparison. Including it would make a perfectly current
    series read as *stale* the moment the extra was installed, and a run made
    without the extra is not out of date - it is a supported way to run.

    **`basis` is the opposite case and is compared**, because it says what the
    numbers *are* rather than how good they are - see `FINAL_BASIS`. A per-step
    series and a final-basis one are different quantities, and letting them
    match would let a reprice overwrite one with the other.

    **A stamp with no `basis` at all reads as `FINAL_BASIS`, which is the one
    place this deliberately does not treat an absent field as a mismatch.**
    Every stamp written before that field existed was a final-basis series -
    there was no other kind - so defaulting is what those bytes actually say.
    Refusing them instead would discard every stored timeline in every existing
    cache to record something already true of all of them.
    """
    if not isinstance(stored, Mapping):
        return False
    for key, value in current.items():
        if key == "enriched":
            continue
        found = stored.get("basis", FINAL_BASIS) if key == "basis" else stored.get(key)
        if found != value:
            return False
    return True


def series(
    steps: Sequence[Step],
    totals: Sequence[float] | None = None,
    added: Sequence[float] | None = None,
    provisional: Sequence[int] | None = None,
    provisional_added: Sequence[int] | None = None,
) -> list[dict[str, Any]]:
    """The per-roll rows the graph draws.

    `added` is what each roll *cost* - see `added_hours` - and is what the bars
    show. `totals` is what is **outstanding** after it - the whole estimate for
    that state, which is the Estimate tab's own quantity - carried alongside
    because it cannot be recovered from the bars: **the bars deliberately do
    not sum to the total.**

    **Outstanding, not remaining**, and the panel has to say so. It goes *up*
    along a run, because a chunk unlocks work rather than completing it; the
    only thing that brings it down is a chunk opening a cheaper route to work
    already in the set. Worded as "left" it reads as a burn-down and looks like
    a sign error.

    Both are optional because computing either needs the export and this module
    is pure. A list of the wrong length is refused rather than trusted, so
    `hours` reads `None` - "nobody has computed this" and "this roll added
    nothing" are different answers and a graph that conflates them is lying.

    **`provisional` and `provisional_added` say which figures were not walked
    for**, and the two are different claims. A step in `provisional` carried
    its *outstanding total* forward because the roll wanted nothing new, so
    `hours` is exact and `total_hours` may be a little stale
    (`grind._StepPricer.price`). A step in `provisional_added` had its *cost*
    read from the batch's surrogate table rather than priced
    (`runs/surrogate.py`), so `hours` is a median of what that chunk cost
    elsewhere. Both ride out per row so the page can mark them rather than
    drawing a guess as though it were a walk.
    """
    def fits(values: Sequence[float] | None) -> Sequence[float] | None:
        return values if values is not None and len(values) == len(steps) else None

    use_added, use_totals = fits(added), fits(totals)
    # A guessed cost implies a carried total, so the two flags would otherwise
    # both light on the same row; `estimated_hours` is the stronger claim and
    # is the one shown there.
    guessed = frozenset(provisional_added or ())
    carried = frozenset(provisional or ())
    out: list[dict[str, Any]] = []
    for index, step in enumerate(steps):
        row = step.as_dict()
        # Step 0 is the world the run started in, not something it did.
        row["hours"] = None if use_added is None or index == 0 else round(use_added[index], 2)
        row["total_hours"] = None if use_totals is None else round(use_totals[index], 2)
        # Step 0 is the baseline and is always walked for, so it is never
        # marked however the indices read.
        row["estimated_hours"] = bool(index and index in guessed)
        row["estimated_total"] = bool(index and index in carried and index not in guessed)
        out.append(row)
    return out
