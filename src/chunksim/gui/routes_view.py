"""The cheap path: everything answerable without parsing the export.

`/api/{view,revision,summary,timeline,roll}` and the pieces they are built
from. **A request here is milliseconds, which is why nothing is cached**: the
map view needs only `chunks.unlocked`, since a chunk's square is fixed by its
id, so every request re-reads the map file and a `chunksim fetch` in another
terminal shows up in the browser two seconds later with no invalidation
machinery at all.

Keeping these in one module makes that property checkable rather than
remembered: **no route on the map's own redraw path may call
`ctx.derivations.load`** - the view, the revision poll, the timeline and the
roll panel, which are the ones a dragging slider hits.

That rule used to be written as "nothing in this file", and that is no longer
what the file does. Three routes here do parse, each because the *question*
needs the derivation rather than because the route was careless, and each is
off the redraw path:

- `_areas_for`, which parses only when the unlocked set holds a non-numeric id.
- `_skill_tooltips`, which needs the rates a roll was priced against.
- `resolve_knob`'s effective figure, which needs the priced layers - see
  `_knob_heuristics` for why nothing cheaper is honest. A `slayer` knob pays
  further still: it reruns `slayer.master_rates` (the same call `estimate()`
  made, on the same goal levels) to show `hours_to_be_assigned` in hours -
  the actual downtime before a gated boss's task comes up, which no single
  config leaf holds on its own.

`tests/test_gui_view.py` pins the property that matters, which was always the
real one: the map view does not trigger a parse. Restating it as "nothing in
this file" made the *file* the unit when the **redraw path** is.

The timeline is here for the same reason. A run is self-contained - the state
before roll k is `final - rolls[k:]` - so replaying one needs no base map, no
export and no `derive`, which is what lets the slider redraw as you drag it.
"""

from __future__ import annotations

from collections.abc import Mapping
from typing import Any

from chunksim import _engine
from chunksim.gui import cache, grind, knobs
from chunksim.gui.cache import CacheMissError
from chunksim.gui.derivation import unlocked_of
from chunksim.gui.http import Context
from chunksim.gui.panels import roll_panel
from chunksim.gui.shapes import mapping as _mapping
from chunksim.gui.timeline import FINAL_BASIS, PER_STEP_BASIS, Step, replay, rolled_chunks, series
from chunksim.gui.timeline import matches as timeline_matches
from chunksim.gui.timeline import stamp as timeline_stamp
from chunksim.gui.worldmap import MapView, build_view

_panels = _engine.panels


def _unlocked(map_id: str, ctx: Context) -> tuple[dict[str, Any], int]:
    """One map's unlocked set and the mtime that dates it.

    The mtime is the live-reload token. It is deliberately not a hash of the
    payload: a `stat` is cheaper than a read, and the cost of a false positive
    is one redraw the user cannot see.
    """
    path = cache.resolve_map_path(map_id, ctx.root)
    envelope = cache.read_cache(map_id, ctx.root)
    revision = path.stat().st_mtime_ns
    return unlocked_of(envelope), revision


def _areas_for(unlocked: Mapping[str, Any], ctx: Context) -> dict[str, str] | None:
    """`chunkinfo.area_names()`, but **only when something needs it**.

    Resolving `Abyss` to the regions it occupies needs the 10MB export parsed,
    and the whole reason `/api/view` is milliseconds is that it does not do
    that. So the parse is conditional on the map actually holding a
    non-numeric id: every ordinary map has none, keeps the fast path, and a
    test pins that. A map that *does* hold one has no cheaper way to be drawn
    correctly, and pays the ~50ms parse, once.
    """
    if not any(not chunk_id.isdigit() for chunk_id in unlocked):
        return None
    return ctx.derivations.export().area_names()


def build_map_view(
    map_id: str, compare: str | None, ctx: Context, step: int | None = None
) -> MapView:
    """The payload for one map, or for one map against another.

    `map_id` is the base and `compare` the other side, so `added` is what
    `compare` has and the base does not. That matches
    `chunksim diff --map1 <base> --map2 <compare> chunks` exactly.

    `step` rewinds a simulated run to the world after that many rolls. It is
    **exclusive of `compare`** - a comparison asks about two maps and a step
    asks about one map's past, and answering both at once would need a third
    colour for "gained by the roll, lost against the other side".
    """
    if step is not None:
        return _step_view(map_id, step, ctx)

    base, revision = _unlocked(map_id, ctx)
    if compare is None:
        return build_view(
            map_id=map_id,
            unlocked=base,
            revision=revision,
            areas=_areas_for(base, ctx),
        )

    other, other_revision = _unlocked(compare, ctx)
    return build_view(
        map_id=map_id,
        unlocked=base,
        # The two key sets compared, which is all this may cost: `/api/diff` derives.
        added=other.keys() - base.keys(),
        removed=base.keys() - other.keys(),
        compare_map_id=compare,
        # Either side changing has to invalidate the view, so the token spans
        # both. Summing is enough - it moves whenever either mtime does.
        revision=revision + other_revision,
        areas=_areas_for({**base, **other}, ctx),
    )


def _run_steps(map_id: str, ctx: Context) -> tuple[Step, ...]:
    """One run replayed, or `CacheMissError` when the map is not a run.

    **No export, no derivation** - the ledger and the saved payload are the
    whole input, which is what makes dragging the slider a JSON read. See
    `timeline.py`; a test asserts this route never loads `ChunkInfo`.
    """
    envelope = cache.read_cache(map_id, ctx.root)
    return replay(unlocked_of(envelope), cache.read_rolls(map_id, ctx.root))


def roll_record(map_id: str, chunk_id: str, ctx: Context) -> dict[str, Any]:
    """The **ledger entry** one roll wrote, as opposed to its timeline `Step`.

    `Step.tasks_added` is names per skill and `Step.bis_upgrades` a count -
    which is right for a fifty-step series and not enough to shape one roll
    the way the Tasks tab shapes a map. The record still carries what was
    thrown away: each challenge's value (its `Level`, or an `Extra`'s `Label`)
    and which item each BiS slot gained. See `panels.roll_panel`.

    Still no export and no derivation, so `/api/roll` stays a JSON read.
    """
    for entry in cache.read_rolls(map_id, ctx.root):
        if entry.get("chunk_id") == chunk_id:
            return dict(entry)
    return {}


def roll_panels(map_id: str, ctx: Context) -> list[dict[str, Any]]:
    """Every roll of a run, shaped the way the Tasks tab shapes a map.

    **One pass, one answer, three readers.** The overlay draws one of these,
    the graph's bars measure them and the tooltip breaks one down - and until
    they came from here the graph counted the raw ledger while the overlay
    showed the filtered set, so hovering a column said 18 and opening it showed
    two rows.

    The ceiling is carried forward as the walk goes: a roll is filtered against
    everything before it, then folds its own levels in for the rolls after. It
    is the same arithmetic `roll_baseline` does for a single step, done once
    for the run instead of once per step - which is the only reason this can
    sit on `/api/timeline` at all.

    Index-aligned with `replay`'s steps, so `[0]` is the baseline and empty.
    """
    ledger = cache.read_rolls(map_id, ctx.root)
    by_chunk = {
        str(entry["chunk_id"]): entry
        for entry in ledger
        if isinstance(entry.get("chunk_id"), str)
    }
    ceiling = _completed_levels(map_id, ctx)
    challenges = ctx.derivations.export().challenges if ceiling else {}
    panels: list[dict[str, Any]] = [roll_panel({})]
    for chunk_id in rolled_chunks(ledger):
        record = by_chunk.get(chunk_id, {})
        panels.append(roll_panel(record, ceiling, challenges))
        _raise_ceiling(ceiling, record)
    return panels


def _raise_ceiling(ceiling: dict[str, float], record: Mapping[str, Any]) -> None:
    """Fold one roll's levels into the running high-water mark, in place.

    **Both branches, because both are things the roll put in front of you.**
    A skill this roll made trainable contributes its whole standing backlog
    (`unlock.newly_trainable_backlog`), and the panel just proposed the
    furthest of it - so a later roll has to filter against that level, not
    against the additions' lower one.

    **The completed clamp, not the candidate one.** A task the panel proposed
    is being treated as done, and what a completion *proves* is
    `boosts.completed_ceiling`, which a boost lowers: a shortcut you only
    managed with a summer pie is not evidence of its face level. Ranking uses
    the other clamp (`unlock._clamped_levels` holds both and says why neither
    derives from the other); folding this one raw put an Agility ceiling at 88
    where the derivation had 83, and hid the roll that opened the Karuulm
    shortcut.
    """
    proven = _mapping(record, "proven_levels")
    for branch in ("new_tasks", "newly_trainable"):
        for skill, tasks in _mapping(record, branch).items():
            clamped = _mapping(proven, skill)
            for name, level in (tasks or {}).items():
                level = clamped.get(name, level)
                if isinstance(level, (int, float)) and not isinstance(level, bool):
                    ceiling[skill] = max(ceiling.get(skill, 0.0), float(level))


def panel_counts(panel: Mapping[str, Any]) -> tuple[int, dict[str, int]]:
    """A shaped roll as the graph reads it: a total, and a total per section.

    **Per section rather than per skill**, which the tooltip used to print.
    After the filter a skill contributes at most one row, so a per-skill
    breakdown is a list of ones; the sections are the headings the overlay
    actually draws, which is what "the numbers match" has to mean.
    """
    by_group = {
        str(section["label"]): int(section["active_total"])
        for section in panel.get("sections", ())
        if section.get("active_total")
    }
    return sum(by_group.values()), by_group


def roll_baseline(map_id: str, step: int, ctx: Context) -> dict[str, float]:
    """Per skill, the level a run had already reached before roll `step`.

    **What makes a roll's tasks news is that they are *better*.** Unlocking a
    Crafting chunk opens `Cook a ~|cup of tea (porcelain)|~` at Cooking 20;
    on a map that has already ticked the 99 Cooking cape that is not a new
    Cooking goal, and the Tasks tab does not show it - `active_tasks` gates
    candidacy on `highestChallengeLevelArr`, the highest level among a skill's
    *completed* challenges. The roll overlay had no such gate and listed it.

    Two contributions, and the run's ledger only carries one of them:

    - **What the base map had already proved**, which is the case above and
      the reason this route now parses the export. A completed challenge's
      level comes from `challenges[skill][name]['Level']`, and the completed
      set itself from the base payload - constant for the whole run, since
      rolling adds chunks and never ticks anything.
    - **What earlier rolls opened.** A level-20 task is not news if roll three
      already opened a level-70 one, which is the same rule applied to the
      run's own past.

    **The parse is the cheap half of the export, which is why this is
    affordable.** Reading `challenges` off a freshly parsed export is a
    fraction of what deriving from it costs. A run with no recorded base map answers `{}` without
    touching it at all.

    The one approximation is stated rather than hidden: the level read is the
    challenge's face value where `active_tasks._highest_completed_level` uses
    `boosts.completed_ceiling`, which is *lower* when a boost was needed. So
    this baseline can be a few levels high and hide a marginal task. Porting
    the boost arithmetic here would need a `SourceIndex`, and that means a
    derivation - an order of magnitude more than this whole route costs.
    """
    highest = _completed_levels(map_id, ctx)
    ledger = cache.read_rolls(map_id, ctx.root)
    by_chunk = {
        str(entry["chunk_id"]): entry
        for entry in ledger
        if isinstance(entry.get("chunk_id"), str)
    }
    # Ordered as `replay` orders them, so "before this step" means the same
    # thing here as it does to the slider.
    for chunk_id in rolled_chunks(ledger)[: max(0, step - 1)]:
        _raise_ceiling(highest, by_chunk.get(chunk_id, {}))
    return highest


def _completed_levels(map_id: str, ctx: Context) -> dict[str, float]:
    """The level each skill had already reached on the map a run was rolled from.

    **Two contributions, and both were found by playing a run out by hand.**
    The check is the one this is here to satisfy: take the base map, tick off
    every task it is currently showing, unlock the chunk the simulation rolled,
    derive, and see whether the newly-active task is the one the roll panel
    named. Two disagreements came out of it and each is a term below.

    - **What a completion proves, including elsewhere in the export.** Real
      data files a task under the skill it exercises while defining it in
      another category: `completedChallenges.Thieving` holds `~|Wilderness
      Diary#Elite|~ Task 5`, which lives in `challenges.Diary` with
      `Skills: {Thieving: 84}`. Reading only `challenges['Thieving']` put the
      ceiling at 58, and a level-75 gem stall three rolls later read as news
      where the active list called it obsolete.
    - **What the map is already working on.** A skill's *active* task is the
      highest-level valid one it has; a roll opening something below it changes
      nothing, and the played-out check says so by ticking that task off before
      the roll. This is the term that costs a derivation - `base`, through
      the same on-disk cache, ~0.15s where the run left its base state
      behind and ~0.8s where it did not.
    - **What a completion proves is boost-adjusted, and downwards.** This is
      the active list's own quantity, so it has to be that function's number:
      `boosts::completed_ceiling`, not the export's `Level`.
      A task only reachable with a boost proves less than its face value, and
      reading the face value put the ceiling *above* what the derivation had -
      which does not merely mis-rank a roll, it deletes one, since a candidate
      must strictly exceed the ceiling to be news at all.
    """
    payload = cache.read_base_payload(map_id, ctx.root)
    if payload is None:
        return {}
    base = ctx.derivations.base(payload)
    highest: dict[str, float] = _panels.proven_levels(base.state, base.derived)
    return highest


def resolve_knob(path: str, map_id: str, ctx: Context) -> dict[str, Any]:
    """One override path, at every layer, for the panel that edits it.

    **The three layers are cheap; the effective figure is not, and it is worth
    it.** Reading `scraped`/`site`/`map` needs no export at all, which is what
    lets a long-running server answer before it has parsed 10MB. The bottom
    line - what the number actually resolves to - is a different question, and
    answering it from the config alone was **wrong for almost every training
    method**: the rate the estimate spends comes from the modelled layer,
    which only pricing a map fills, so rates laid from the config alone
    reported `Burn wood at ~|Wintertodt|~` as `DEFAULT_XP_PER_HOUR` - a flat
    1,000/hr against a modelled curve running to 418,176.

    So with a map in hand this pays for the real stack. It is affordable
    because the priced rates are content-cached: the Estimate tab has
    almost always built it already, and a second asker pays a read. Without a
    map there is nothing to derive, so it falls back to the config-only
    figure - which is right for the branches that genuinely have defaults and
    silent for `training`, where `knobs.effective` refuses to guess.

    `map_id` may be empty, for a page not looking at a map. The map layer is
    then absent, which is the honest answer rather than a guess at which map
    was meant.
    """
    layers = ctx.derivations.layers(map_id or None)
    resolved = knobs.resolve(
        path,
        scraped=layers.scraped,
        site=cache.read_overrides(ctx.root),
        map_overrides=cache.read_map_overrides(map_id, ctx.root) if map_id else {},
    )
    # **What the number actually is, not the word "default".** A knob nobody
    # has set still has an answer, and it is the one the estimate spent - so
    # the dialog has to be able to say it.
    #
    # **Best effort, and the only part of this that is.** It is also the only
    # part needing a built `Heuristics`, which needs the export - and where
    # the layers are the answer to "why is this number what it is", the
    # effective figure is a convenience on top. So a cache with no export
    # still gets a working dialog rather than a 400, which is the same trade
    # `_skill_tooltips` makes one screen away.
    try:
        heuristics = _knob_heuristics(map_id, ctx)
        resolved["effective"] = knobs.effective(path, heuristics)
        # **A `wait` knob's "effective" figure needs more than a
        # `Heuristics` to be honest.** The branch holds only what has been
        # *overridden* (`knobs.effective` already read that back, correctly,
        # off the rates themselves) - the number a player actually cares
        # about when nothing is set is the slayer model's `hours_to_be_assigned`,
        # a computation of its own, which needs the whole master's task list and so
        # cannot be answered by a generic `(Heuristics, parts)` lambda. This
        # is the same trade `training`'s `_training_rate` already makes for
        # the same reason.
        if map_id and resolved["branch"] == "wait" and resolved["effective"] is None:
            loaded = ctx.derivations.load(map_id)
            master_name, task = str(resolved["parts"][1]), str(resolved["parts"][2])
            # **Priced at goal levels, not today's.** `Gargoyles` needs Slayer
            # 75, and at the account's present floor a master never offers it,
            # which read as "no answer" for a task the estimate prices every
            # day - the skilling bucket is already costing the climb there.
            resolved["effective"] = _panels.wait_hours(
                loaded.export.shelf, heuristics, loaded.state, loaded.derived, master_name, task
            )
    except (CacheMissError, OSError, ValueError):
        resolved["effective"] = None
    return resolved


def _knob_heuristics(map_id: str, ctx: Context) -> Any:
    """The deepest rates this request can afford.

    With a map, the priced stack - every computed and simulated layer, which
    is what the estimate spent and therefore the only honest answer to "what
    is this knob worth". Without one, the merged config, which is all there is
    to have.

    **Laid by the engine rather than here**: a second way to build the layers
    is a second answer to the same question, and the dialog quoting a different
    number from the row that opened it is exactly the drift being fixed.
    """
    prices = ctx.derivations.reference(map_id or None)
    if not map_id:
        return prices.heuristics
    return ctx.derivations.load(map_id).ask(_panels.price, root=ctx.root, prices=prices)


def _step_view(map_id: str, step: int, ctx: Context) -> MapView:
    """The world after `step` rolls of a simulated run.

    Everything the run has rolled *so far* is `added`, so the simulation's
    growth accumulates green against the map it started from and the hull
    traces the world as it stood. No new drawing concept: `added` already
    means "this side has it and the base does not", and here the base is the
    run's own past.
    """
    steps = _run_steps(map_id, ctx)
    if not 0 <= step < len(steps):
        raise ValueError(f"step {step} is outside this run's 0..{len(steps) - 1}")
    unlocked = {chunk_id: True for chunk_id in sorted(steps[step].unlocked)}
    return build_view(
        map_id=map_id,
        unlocked=unlocked,
        added=[s.chunk_id for s in steps[1 : step + 1] if s.chunk_id],
        revision=cache.resolve_map_path(map_id, ctx.root).stat().st_mtime_ns,
        areas=_areas_for(unlocked, ctx),
    )


def _timeline_stamp(
    ctx: Context, *, enriched: bool, basis: str = FINAL_BASIS
) -> dict[str, Any]:
    """What a stored hours series was computed against. See `timeline.stamp`.

    `enriched` says whether `dps_bridge` priced these numbers. It is recorded
    but **not compared**, because it is a claim about quality rather than age -
    see `timeline.matches`, which owns that reasoning.

    `basis` says *how* they were computed, and **is** compared. It defaults to
    `FINAL_BASIS` because that is what every reader on this path is asking
    about: a roll simulation's series, and the reprice that refreshes one. A
    grind simulation's is the other basis and is read by passing it here - see
    `timeline.FINAL_BASIS` for why the two must not match each other.
    """
    chunkinfo, tasks_map = ctx.derivations.digests()
    return timeline_stamp(
        chunkinfo=chunkinfo,
        tasks_map=tasks_map,
        # **`blob_source`, not `blob_path`** - the file a reader opens, not the
        # one a developer command writes. `wiki_rates.json` ships in
        # `src/chunksim/heuristics/` and `cache/reference/` is only its
        # migration path, so on any ordinary checkout `blob_path` names a file
        # that is not there and digests to `""`. That disagreed with
        # the engine's stamp, which reads the file it opened: a freshly
        # rolled run's timeline read as stale the moment it was written, and
        # the page offered to recompute numbers that were already current.
        # `cache.blob_source` is the one answer to "which file is this".
        rates=cache.file_digest(cache.blob_source(cache.WIKI_RATES_BLOB_NAME, ctx.root)),
        overrides=_overrides_digest(ctx),
        enriched=enriched,
        basis=basis,
    )


def _overrides_digest(ctx: Context) -> str:
    """`heuristics/overrides.json` is checked in and hand-edited, so it moves
    without any fetch having happened - which is exactly the case a digest of
    the *fetched* inputs alone would miss."""
    try:
        return cache.file_digest(cache.overrides_source(ctx.root))
    except (OSError, cache.CacheMissError):
        return ""


def _floats(value: Any) -> list[float] | None:
    if not isinstance(value, list) or not all(
        isinstance(v, (int, float)) and not isinstance(v, bool) for v in value
    ):
        return None
    return [float(v) for v in value]


def _stored_basis(map_id: str, ctx: Context) -> str:
    """Which rate basis a run's stored hours were computed on.

    `FINAL_BASIS` when there is no file, no stamp, or no `basis` in it, for
    `timeline.matches`' own reason: nothing wrote a per-step series before that
    field existed, so the absence of one is an answer rather than a gap. Read
    by `actions._timeline_job` to refuse a reprice that would cross the two.
    """
    try:
        stored = cache.read_timeline(map_id, ctx.root)
    except cache.CacheMissError:
        return FINAL_BASIS
    basis = _mapping(stored, "stamp").get("basis", FINAL_BASIS)
    return basis if isinstance(basis, str) else FINAL_BASIS


def _cached_hours(
    map_id: str, ctx: Context
) -> tuple[list[float] | None, list[float] | None, bool]:
    """A run's stored hours - what each roll added, what was left - and whether
    `dps_bridge` priced them.

    A stamp mismatch reads as absent rather than as an error: the numbers are
    recomputable, and offering to recompute is a better answer than refusing
    to draw anything. **A file without `added` is one written under the old
    delta-of-totals meaning**, and is refused for the same reason - the bars
    would be drawn under a meaning they were never computed for.

    **Both rate bases are readable here, which is not the same as being
    interchangeable.** A grind run's series is priced per step and a roll
    simulation's on its final state (`timeline.FINAL_BASIS`), and either is a
    real answer worth drawing - so the stamp is checked against the basis the
    file itself claims rather than against one this route picked. Where the two
    must not cross is a *re*price, and `actions._timeline_job` is what refuses
    there: it can only produce the final basis, so overwriting a per-step
    series with its output would silently change what the bars mean.
    """
    try:
        stored = cache.read_timeline(map_id, ctx.root)
    except cache.CacheMissError:
        return None, None, False
    basis = _mapping(stored, "stamp").get("basis", FINAL_BASIS)
    if not isinstance(basis, str):
        return None, None, False
    if not timeline_matches(
        stored.get("stamp"), _timeline_stamp(ctx, enriched=False, basis=basis)
    ):
        return None, None, False
    added = _floats(stored.get("added"))
    if added is None:
        return None, None, False
    enriched = bool(_mapping(stored, "stamp").get("enriched"))
    return added, _floats(stored.get("totals")), enriched


def _flag_indices(map_id: str, ctx: Context, field: str) -> list[int]:
    """The step indices a grind recorded under `field`, or none.

    Read straight off the stored timeline rather than recomputed: a roll's
    cost was guessed, or its total carried, at the moment it was rolled, and
    nothing later can re-derive which. A run of another kind carries neither.
    """
    try:
        stored = cache.read_timeline(map_id, ctx.root)
    except cache.CacheMissError:
        return []
    found = stored.get(field)
    if not isinstance(found, list):
        return []
    return [value for value in found if isinstance(value, int) and not isinstance(value, bool)]


def _timeline_payload(map_id: str, ctx: Context) -> dict[str, Any]:
    """Every step, plus whatever hours are already on disk.

    **Fetched once when a run is opened, not per drag** - which is the thing
    to keep in mind about its cost. The slider redraws from the rows this
    returns; nothing here runs again while you scrub.

    That is what pays for `roll_panels`, and it is a change from what this
    docstring used to promise. The steps and the hours still come from the
    ledger, the saved payload and the disk - but the *counts* are now the
    filtered ones the overlay draws, and filtering needs the base map's
    completed levels, which live in the export. A graph counting one thing
    while the panel under it listed another was the worse answer, and the bill
    is small: **0.09s cold and 0.01s warm** on a 50-roll run of the real map,
    because reading `challenges` off the export is cheap where
    deriving from it is not.

    `_cached_hours` still reads a digest stamp rather than the file it
    describes, so the hours half remains free.
    """
    steps = _run_steps(map_id, ctx)
    added, totals, enriched = _cached_hours(map_id, ctx)
    rows = series(
        steps,
        totals=totals,
        added=added,
        # Which figures a grind did not walk for - a carried total, or a cost
        # taken from the batch's surrogate table. See `timeline.series`.
        provisional=_flag_indices(map_id, ctx, "provisional"),
        provisional_added=_flag_indices(map_id, ctx, "provisional_added"),
    )
    # **The bars measure what the overlay lists.** `Step.task_count` is the raw
    # ledger; these are the same rolls after the Tasks tab's own rules.
    # `tasks_by_skill` goes rather than sitting beside the new field: it is a
    # perfectly good answer to a different question, and a payload carrying two
    # counts of "this roll's tasks" is one where somebody reads the wrong one.
    for row, panel in zip(rows, roll_panels(map_id, ctx)):
        row["tasks"], row["tasks_by_group"] = panel_counts(panel)
        row.pop("tasks_by_skill", None)
    # **Read back off the shaped rows, not off the stored list.** `series`
    # refuses a totals list that does not fit the run - a run re-rolled under
    # one name has a different number of steps - so asking the store instead
    # would let the flag promise hours the graph never got.
    has_hours = any(row["hours"] is not None for row in rows)
    basis = _stored_basis(map_id, ctx)
    return {
        "map_id": map_id,
        "steps": rows,
        "has_hours": has_hours,
        "enriched": enriched and has_hours,
        # How these hours were made, so the page can say - and so it can stop
        # offering an upgrade that is not one. See `timeline.FINAL_BASIS`.
        "basis": basis,
        # Whether there is a better answer available than the one on screen.
        # Without the extra there is not, however the numbers were computed -
        # and **a per-step series is never repriceable**, whatever is
        # installed: `price_steps` can only produce the other basis, so the
        # offer would be to replace a real answer with a different quantity.
        # Without this, gaining the combat calculator after a grind batch would
        # light the button up over numbers it must not touch.
        "can_enrich": (
            _engine.DPS_AVAILABLE
            and not (enriched and has_hours)
            and basis != PER_STEP_BASIS
        ),
        "dps": _engine.DPS_AVAILABLE,
    }


def grind_payload(batch: str, ctx: Context) -> dict[str, Any]:
    """What N grinds said together - the results overlay's whole input.

    **One file read, not one request per run.** `read_batch` opens `batch.json`
    plus each small `run.json`; no payload, no export, no derivation - which is
    what puts this route on the cheap side of the split this module is, and
    means a hundred simulations cost the browser one fetch rather than a
    hundred.

    **The aggregate is computed here rather than stored**, which is the same
    call `cache/derived/` embodies: a statistic kept beside its inputs goes
    stale silently, and adding one later would mean re-running the batch. An
    interrupted grind still collates from whatever finished, exactly as an
    interrupted roll batch still lists.
    """
    summary = cache.read_batch(batch, ctx.root, kind=cache.SIMULATED)
    request = _mapping(summary, "grind")
    if not request:
        raise ValueError(f"{batch!r} is not a grind simulation")
    runs = summary.get("runs")
    return {
        "batch": batch,
        **request,
        **grind.collate(runs if isinstance(runs, list) else []),
    }


def roll_detail(map_id: str, index: int, ctx: Context) -> dict[str, Any] | None:
    """The hours behind one roll, broken down the way the Estimate tab is.

    **Computed on the click, not stored with the run.** `timeline.json` keeps
    one number per step because that is what the bars need, and a run of the
    real export opens 239 tasks in a single roll - storing every item and its
    hours for every step would be most of a megabyte written on every
    simulation, for a dialog most runs never open.

    So this prices two steps, `k-1` and `k`, through the same walk the bars go
    through, on the same basis: the rates of the state the run *ends* in.
    Pricing the pair against themselves would put a pie under a bar that
    measured something else. On a run whose timeline has been computed both
    derivations are already in `cache/derived/`, which is the case this is
    fast in.

    `None` rather than an error when it cannot be priced - no export, no
    scraped rates, or step 0, which is a baseline and not a roll. The overlay
    then draws what it always drew; the pie is an addition, not a precondition.
    """
    steps = _run_steps(map_id, ctx)
    if not 0 < index < len(steps):
        return None
    held = [sorted(steps[at].unlocked) for at in (index - 1, index)]
    try:
        payload = cache.read_base_payload(map_id, ctx.root)
        if payload is None:
            payload = cache.read_cache(map_id, ctx.root)["data"]
        # The run's own corrections, so this and the Estimate tab spend the
        # same numbers.
        if not ctx.derivations.layers(map_id).scraped_found:
            return None
        prices = ctx.derivations.reference(map_id)
        shelf = ctx.derivations.export().shelf
        result = _panels.roll_cost(
            shelf, prices, payload, held, sorted(steps[-1].unlocked), root=ctx.root
        )
    except (CacheMissError, OSError):
        return None
    options = _training_options_for(result["skills"], map_id, prices, ctx)
    # **Two decimals, because `timeline.series` uses two.** The pie sits
    # directly under the bar it explains, so a total that renders as a
    # hundredth apart from it invites the reader to look for a reason there
    # is not one.
    return {
        "total_hours": round(sum(result["buckets"].values()), 2),
        "buckets": {name: round(value, 2) for name, value in result["buckets"].items()},
        # **The same rows the Estimate tab is sent**, raw markup and all, rather than a hand-built subset that
        # pre-stripped names here and dropped `group`/`knobs`. That
        # divergence is exactly what let this panel drift from the Estimate
        # tab's own rendering: without `group` the frontend cannot merge
        # these into the same source-grouped list `renderBucketSections`
        # draws there, and without `knobs` a row here could never open the
        # numbers behind it the way an Estimate row can. `strip_task_markup`
        # is gone with it - `app.js`'s `marked()`/`plain()` do that from the
        # raw form on display, the same as every other panel.
        "items": sorted(result["items"], key=_dearest),
        "tasks": sorted(result["tasks"], key=_dearest),
        # **The whole skilling row, not just its hours.** "Herblore 13,034h" is
        # a number you have to take on trust; the rate, the method it came from
        # and the levels either side are the reasoning behind it, and `options`
        # is what the estimator knew about and could not use.
        "skills": [
            {
                **skill,
                "hours": round(skill["hours"], 2),
                "options": options.get(skill["skill"], [])[:6],
                "options_total": len(options.get(skill["skill"], [])),
            }
            for skill in sorted(result["skills"], key=_dearest)
            if skill["hours"] > 0
        ],
    }


def _dearest(row: Mapping[str, Any]) -> float:
    return -float(row["hours"])


def _training_options_for(
    skills: list[dict[str, Any]], map_id: str, prices: Any, ctx: Context
) -> dict[str, list[dict[str, Any]]]:
    """What else could have trained each skill this roll charged for.

    Needs the derivation and the rates the estimate was made against, both off
    the context, and returns `{}` rather than failing when anything is missing.
    A tooltip is worth a lookup; it is not worth an error.
    """
    if not skills:
        return {}
    try:
        state = ctx.derivations.load(map_id)
    except (CacheMissError, OSError):
        return {}
    return {
        skill["skill"]: _panels.training_options(
            state.export.shelf, state.derived, prices.heuristics, skill["skill"]
        )
        for skill in skills
    }
