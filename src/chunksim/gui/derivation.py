"""Deriving a map for the GUI, and paying for it only when asked.

**The map view deliberately needs none of this.** A chunk's square is fixed by
its id, so rendering the world costs a 36KB read and no more - which is what
makes every view request milliseconds and why nothing has to be invalidated.
Everything *else* the CLI can answer - which sections you reach, what a chunk
gives you, which tasks are valid, what a candidate would add - needs the 10MB
export parsed and a full `derive` behind it.

So this module is the boundary between the two, and the rule it exists to keep
is: **a request that does not need a derivation must not pay for one.**
`server.py` calls `view_state` for the map and `derived_state` only for the
panels.

**The export is loaded once and held**, because a request that parses it pays
~50ms for the export, ~20ms more for the tasks map and ~7ms to digest both -
and it is not one request but every one that touches a derivation, on a server
that lives as long as the window does. That makes this the first cached mutable state in the server, and
it is worth naming rather than discovering: the pure layer's no-module-state
rule is about `simulate --jobs` running it in worker processes, and none of
this is on that path. The cache lives on a `Context` instance, not in a module
global, so two servers in one process would not share it.

Derivations themselves go through the engine's own cache of them, the same
on-disk one every subcommand uses, so a panel opened here is warm if you have
already run `chunksim tasks` and vice versa.
"""

from __future__ import annotations

import threading
from collections.abc import Callable, Mapping
from dataclasses import dataclass
from functools import cached_property
from pathlib import Path
from typing import Any

from chunksim import _engine
from chunksim.gui import cache
from chunksim.gui.shapes import mapping as _mapping
from chunksim.gui.timeline import replay

_panels = _engine.panels


class Export:
    """The parsed export: as the engine holds it, and as plain data for a panel."""

    def __init__(self, data: dict[str, Any], stock: Callable[[dict[str, Any]], Any]) -> None:
        self.data = data
        self._stock = stock

    @cached_property
    def shelf(self) -> Any:
        """What every question put to the engine starts from.

        Built when the first one is asked: naming an area needs the export's
        text and nothing else, and must not need the task names to be fetched.
        """
        return self._stock(self.data)

    @property
    def chunks(self) -> dict[str, Any]:
        return _mapping(self.data, "chunks")

    @property
    def sections(self) -> dict[str, Any]:
        return _mapping(self.data, "sections")

    @property
    def challenges(self) -> dict[str, Any]:
        return _mapping(self.data, "challenges")

    def chunk(self, chunk_id: str) -> dict[str, Any]:
        return _mapping(self.chunks, chunk_id)

    @cached_property
    def index(self) -> Any:
        """Where everything is, for the search box. Built on the first search."""
        return self.shelf.index()

    def area_names(self) -> dict[str, str]:
        """`chunk id -> the named area it is part of`, for every chunk in one.

        **This is where a named area's location comes from, and it is exact
        rather than a name match.** The export stores such a place twice: once
        under its *name* as a top-level `chunks` key holding its contents, and
        once as one or more ordinary numbered chunks carrying `Name` - and a
        numbered chunk is a region, so it has a square. `6727` is region
        (26, 71) and says `Name: "Grotesque Guardians' Lair"`; that region *is*
        where the lair is.

        Measured on the real export: all 315 named areas are reachable this
        way, 301 of them landing somewhere drawable, and **502 of the 719
        placeable underground chunks get a label** out of it. Nothing here is
        fuzzy, so there is no provenance to record and no tier to tune -
        contrast the wiki rates, whose joins are between two vocabularies
        nobody reconciled.

        The mapping is many-to-one and stays that way: 70 areas span several
        chunks (Hallowed Sepulchre is 24) but **no chunk carries two names**,
        so inverting it is lossless.

        The engine's `area_connections` walks the same `Name` fields for a
        different question - which chunks *unlock* an area - and the two are
        deliberately separate: connectivity is upstream's rule set, and this
        is geometry.
        """
        found: dict[str, str] = {}
        for chunk_id, entry in self.chunks.items():
            if not isinstance(entry, dict):
                continue
            name = entry.get("Name")
            if isinstance(name, str) and name:
                found[chunk_id] = name
        return found

    def chunk_labels(self) -> dict[str, str]:
        """Chunk id -> the name a person would call it, where there is one.

        **Two fields, and they are complementary rather than alternatives.**
        `Nickname` names the ordinary regions (`5179` is Mount Karuulm); `Name`
        names the places the export stores by name instead of by square (`6727`
        is Grotesque Guardians' Lair, and has no nickname).
        """
        found: dict[str, str] = {}
        for chunk_id, entry in self.chunks.items():
            if not isinstance(entry, dict):
                continue
            for key in ("Nickname", "Name"):
                label = entry.get(key)
                if isinstance(label, str) and label:
                    found[chunk_id] = label
                    break
        return found


@dataclass(frozen=True)
class DerivedState:
    """One map, parsed and derived: everything a panel could want."""

    map_id: str
    export: Export
    #: The engine's own map and derivation, handed back to it with each question.
    state: Any
    unlocked: dict[str, bool]
    derived: Any
    #: Which roll of a run this describes, or `None` for the map itself.
    #: Carried so a route can say what it answered about rather than trusting
    #: the caller to remember what it asked - a panel that silently describes
    #: a different world than the map beside it is the bug this whole seam
    #: exists to prevent.
    step: int | None = None

    @cached_property
    def branches(self) -> dict[str, Any]:
        """What was derived, as plain data: `other_tasks`, `task_classification`,
        `bis`, `reachable_sections` and `expanded_chunks`."""
        found: dict[str, Any] = _panels.branches(self.derived)
        return found

    @cached_property
    def checked(self) -> dict[str, Any]:
        """What was ticked during the chunk in play, by category."""
        found: dict[str, Any] = _panels.checked_challenges(self.state)
        return found

    def requirement(self, skill: str, name: str) -> tuple[float, float] | None:
        """The level a skill task needs and how much of it a boost could supply."""
        found: tuple[float, float] | None = _panels.requirement(self.state, self.derived, skill, name)
        return found

    def ask(self, question: Any, *args: Any, root: Path | None, prices: Any = None) -> Any:
        """Put one of the engine's panel questions to this map."""
        given = (self.export.shelf,) if prices is None else (self.export.shelf, prices)
        return question(*given, self.state, self.unlocked, self.derived, *args, root=root)


class Derivations:
    """The export, the tasks map and their digests, loaded on demand.

    One instance per `Context`. Loading is guarded by a lock so two requests
    arriving together parse the export once rather than twice - the browser
    opening a panel and polling at the same time is the normal case, not a
    contrived one.
    """

    def __init__(self, root: Path | None = None, chunkinfo: Path | None = None) -> None:
        self._root = root
        self._chunkinfo_override = chunkinfo
        self._lock = threading.RLock()
        self._export: Export | None = None
        self._digests: tuple[str, str] | None = None
        self._reference: dict[str | None, tuple[Any, tuple[tuple[int, int], ...]]] = {}
        self._prices: dict[str | None, Any] = {}

    @property
    def loaded(self) -> bool:
        """Whether the export has been parsed yet. For reporting, not logic."""
        return self._export is not None

    def export(self) -> Export:
        """The parsed export, loading it the first time it is wanted."""
        with self._lock:
            if self._export is None:
                data = cache.read_chunkinfo(override=self._chunkinfo_override, root=self._root)
                self._export = Export(data, self._shelf)
            return self._export

    def _shelf(self, data: dict[str, Any]) -> Any:
        names = cache.read_blob(cache.TASKS_MAP_BLOB_NAME, self._root)["data"]
        return _panels.Shelf(data, names, *self.digests())

    def digests(self) -> tuple[str, str]:
        """Content hashes of the export and the tasks map, which key every stored
        derivation. Hashed rather than parsed, so a caller comparing a stamp
        does not load either."""
        with self._lock:
            if self._digests is None:
                self._digests = (
                    cache.file_digest(cache.chunkinfo_source(self._chunkinfo_override, self._root)),
                    cache.file_digest(cache.blob_path(cache.TASKS_MAP_BLOB_NAME, self._root)),
                )
            return self._digests

    def layers(self, map_id: str | None = None) -> Any:
        """The reference files as they are written down, read once and re-read only when they move.

        **The one memo here that can go stale into a wrong answer.** The
        export is replaced by an explicit `chunksim chunkinfo`, which calls
        `reset`; `heuristics/overrides.json` is a checked-in file someone
        edits by hand, and the loop that makes it worth editing is save, then
        reload the tab. A plain memo would serve the old numbers until the
        server restarted, and - worse - its digests key the enrichment cache,
        so a stale copy would file fresh numbers under a pre-edit key.

        So it is validated, not just remembered: a handful of `stat` calls
        per access against re-reading 2.5MB. See `cache.reference_stamp`.

        **One entry per map**, because a map's own corrections are one of the
        layers. Keyed rather than replaced, so
        opening a second map does not throw away the first's - the whole point
        of the memo is a server that answers about one map many times, and
        stepping a timeline asks about the same map over and over. `None` is
        the site-wide answer and has its own entry.
        """
        with self._lock:
            stamp = cache.reference_stamp(self._root, map_id)
            held = self._reference.get(map_id)
            if held is None or held[1] != stamp:
                self._reference[map_id] = (_panels.layers(self._root, map_id), stamp)
                self._prices.pop(map_id, None)
            return self._reference[map_id][0]

    def reference(self, map_id: str | None = None) -> Any:
        """`layers` laid over the export, which is what prices anything.

        Built from the same memo and dropped with it, so a saved correction
        reaches both or neither.
        """
        shelf = self.export().shelf
        with self._lock:
            found = self.layers(map_id)
            if map_id not in self._prices:
                self._prices[map_id] = _panels.Prices(shelf, found, self._root, map_id)
            return self._prices[map_id]

    def forget_reference(self) -> None:
        """Drop the reference memo, for a caller that just rewrote a blob."""
        with self._lock:
            self._reference.clear()
            self._prices.clear()

    def reset(self) -> None:
        """Forget the parsed export, so the next request reloads it.

        Called when `chunksim chunkinfo` refreshes the file underneath us. The
        alternative - reasoning about which parts of a parsed export a new one
        invalidates - is the invalidation problem this server was built to
        avoid, and dropping the lot costs the ~50ms to parse it again.
        """
        with self._lock:
            self._export = None
            self._digests = None
            self._reference.clear()
            self._prices.clear()

    def base(self, payload: Mapping[str, Any]) -> DerivedState:
        """A raw payload parsed and derived, through the same on-disk cache.

        For a run's *base*, which is a payload stored inside `batch.json` and
        deliberately not a map anyone can name - a name is a pointer that can
        dangle and the payload is the thing. It is very often already in
        `cache/derived/`, because the simulation derived it to roll from.
        """
        return self._derived("", payload)

    def _derived(self, map_id: str, payload: Mapping[str, Any]) -> DerivedState:
        export = self.export()
        state, unlocked = _panels.load_map(export.shelf, payload)
        derived = _panels.derive(export.shelf, state, unlocked, root=self._root)
        return DerivedState(map_id, export, state, unlocked, derived)

    def load_step(self, map_id: str, step: int) -> DerivedState:
        """One run rewound to the world it was in after `step` rolls.

        **The map view has always rewound and the panels never did.** Both
        halves of that were right when written: a square's position is fixed
        by its id, so redrawing the world after each roll is a 36KB read,
        where a panel needs a derivation and following a drag at ~0.8s each
        would have cost the strip the whole reason it is instant. What
        changed is the cache - `--cache-behaviour all` is the default and a
        run stores every intermediate state it passes through, so a step is
        a ~3ms read from `cache/derived/`. What is left to avoid is asking
        per drag frame, which is the page's business, not this one's.

        **From the run's base payload, with the ticked half committed.**
        `simulate.simulated_payload` folds `checkedChallenges` into
        `completedChallenges` and clears it, because that is what rolling a
        chunk does upstream - so the base state and the run's own differ by
        exactly that branch. `load_map_state` merges the two ledgers anyway,
        which is why `derive` computes the same answers from either; what
        `checked_challenges` still decides is the "ticked during the chunk in
        play" marker on `other_tasks.current_chunk` and `bis.current_chunk`,
        and both modules say so - it labels output and gates nothing. For a
        world reached by rolling, that marker's correct value is empty:
        nothing was ticked during a simulated chunk. Deriving from the base
        state *unmodified* reproduced the pre-simulation ticks and the panel
        for the last step disagreed with the panel for the map itself, in
        three groups, on that marker alone.

        So the state is the base with `checked_challenges` cleared, which
        makes the last step's panel identical to `load(map_id)`'s - asserted
        rather than assumed, in `tests/test_gui_derivation.py`.

        **The cost that buys is a first look, not every look.** That state
        hashes differently from the one the run rolled with, so a step is not
        already in `cache/derived/` from the simulation: ~0.6s the first time
        and ~3ms after, self-warming as you step. Rolling the simulation from
        the committed state would make even the first free and is deliberately
        not done here - it would change what every run stores, for a gain only
        this route sees.

        A run with no recorded base falls back to its own payload, which
        `cache.read_base_payload` already documents as slower and not
        different.

        Raises `IndexError` for a step outside the run, and `CacheMissError`
        when `map_id` is not a run at all.
        """
        envelope = cache.read_cache(map_id, self._root)
        steps = replay(unlocked_of(envelope), cache.read_rolls(map_id, self._root))
        if not 0 <= step < len(steps):
            raise IndexError(f"step {step} is outside this run's 0..{len(steps) - 1}")
        payload = cache.read_base_payload(map_id, self._root)
        export = self.export()
        state = _panels.committed(
            _panels.load_map(export.shelf, payload if payload is not None else envelope["data"])[0]
        )
        unlocked = {chunk_id: True for chunk_id in sorted(steps[step].unlocked)}
        derived = _panels.derive(export.shelf, state, unlocked, root=self._root)
        return DerivedState(map_id, export, state, unlocked, derived, step)

    def load(self, map_id: str) -> DerivedState:
        """Parse and derive one map.

        Not memoised per map on purpose. The engine already caches the
        expensive half on disk, keyed by everything that could change it, so a
        second call is ~0.15s; a memo here would instead have to notice a
        `chunksim fetch` landing under it, which is the invalidation problem this
        server exists without.
        """
        self.export()
        return self._derived(map_id, cache.read_cache(map_id, self._root)["data"])


def unlocked_of(envelope: Mapping[str, Any]) -> dict[str, Any]:
    """The unlocked set out of a raw envelope, tolerating a missing branch.

    The map view's whole input. Kept here beside `Derivations` so the cheap
    path and the expensive one are visibly the same boundary.
    """
    chunks = envelope.get("data", {}).get("chunks", {})
    unlocked = chunks.get("unlocked") if isinstance(chunks, dict) else None
    return unlocked if isinstance(unlocked, dict) else {}


__all__ = ["DerivedState", "Export", "Derivations", "unlocked_of"]
