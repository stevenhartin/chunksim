"""What a grind batch says, for the page that draws it.

The rolling is the engine's; this folds the runs it stored into the rows, the
distribution and the walls the results screen shows.
"""

from __future__ import annotations

from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from typing import Any

from chunksim.gui.shapes import mapping as _mapping

#: Why a grind stopped. `OVER` is the answer one was run to get; the other two
#: are the ways it can fail to find one, and they are kept apart because they
#: say opposite things about the map - `STUCK` means there was no wall to find,
#: `CAPPED` means the search gave up before finding it.
#:
#: Pinned against the front end by `tests/test_gui_contract.py`, the way
#: `players.py`'s own state names are: one vocabulary, named once.
OVER = "over"

STUCK = "stuck"

CAPPED = "capped"

OUTCOMES: tuple[str, ...] = (OVER, STUCK, CAPPED)

#: A hard ceiling on one grind's rolls: a safety rail rather than a parameter,
#: which is why it is a constant here and not a third input box.
#:
#: A threshold nothing crosses runs until the pool is empty, and the pool is
#: every rollable chunk on the map - 1,172 of the export's 2,234. At ~2.5s a
#: roll that is nearly an hour for a *single* simulation, and the batch's own
#: `should_stop` cannot end it: pooled, that is checked **between** runs,
#: because stopping a worker mid-roll needs a channel the pool does not have
#: (`batch.run_batch`). So a runaway grind is not cancellable and this is the
#: only place to bound one.
#:
#: 200 is far past any threshold a player would set and still about eight
#: minutes. A run that reaches it reports `CAPPED` rather than a wall, so a
#: capped grind is visibly different from one that found its answer and can
#: never be silently counted as though it had.
MAX_ROLLS = 200


@dataclass(frozen=True)
class ChunkWall:
    """One chunk that ended at least one grind, and how it did.

    `share` is of *every* grind, not only of those that found a wall - so the
    shares of the walls plus the unwalled runs sum to one, and a map where most
    grinds simply run out of chunks cannot read as though one chunk were
    responsible for all of them.
    """

    chunk: str
    share: float
    mean_hours: float
    #: The grinds that ended here, longest first - the drill-down's own order,
    #: sorted once here so the page never has to.
    at: tuple[Mapping[str, Any], ...]

    def as_dict(self) -> dict[str, Any]:
        return {
            "chunk": self.chunk,
            "runs": len(self.at),
            "share": self.share,
            "mean_hours": self.mean_hours,
            "at": [dict(entry) for entry in self.at],
        }


def collate(runs: Sequence[Mapping[str, Any]]) -> dict[str, Any]:
    """A batch's runs, turned into what the results overlay draws.

    Pure, and **names no chunk**: `runs/` is self-contained and never parses
    the export, so a chunk is an id here and the page joins the name it already
    holds from `/api/areas`. The same division `/api/roll` makes.

    Three keys:

    - `runs` - one row per simulation. A row with no `grind` block is carried
      with a null outcome rather than dropped, so the count on screen and the
      directory on disk cannot disagree.
    - `distribution` - `[{chunks, runs}]` over the **dense** range from the
      shortest grind to the longest. Dense on purpose: a chunk count nobody hit
      is a real zero and has to be a zero column, or the histogram misreports
      the shape of the distribution rather than merely omitting a bar.
    - `chunks` - the collation, most runs first and ties broken by id so the
      order is stable between two identical batches.
    """
    rows: list[dict[str, Any]] = []
    by_chunk: dict[str, list[dict[str, Any]]] = {}
    unwalled: dict[str, int] = {}
    for entry in runs:
        name = entry.get("run")
        if not isinstance(name, str) or not name:
            continue
        found = _mapping(entry, "grind")
        reason = found.get("reason")
        chunks = entry.get("rolls")
        row = {
            "run": name,
            "chunks": len(chunks) if isinstance(chunks, list) else 0,
            "outcome": reason if isinstance(reason, str) else None,
            "chunk": found.get("chunk") if isinstance(found.get("chunk"), str) else None,
            "step": _number(found.get("step")),
            "hours": _number(found.get("hours")),
            "total_hours": _number(found.get("total_hours")),
        }
        rows.append(row)
        if row["outcome"] == OVER and row["chunk"] is not None and row["hours"] is not None:
            by_chunk.setdefault(str(row["chunk"]), []).append(row)
        elif row["outcome"] is not None:
            unwalled[str(row["outcome"])] = unwalled.get(str(row["outcome"]), 0) + 1

    total = len(rows)
    walls = [
        ChunkWall(
            chunk=chunk,
            share=(len(hit) / total) if total else 0.0,
            mean_hours=round(sum(float(row["hours"] or 0.0) for row in hit) / len(hit), 4),
            at=tuple(sorted(hit, key=lambda row: (-float(row["hours"] or 0.0), row["run"]))),
        )
        for chunk, hit in by_chunk.items()
    ]
    walls.sort(key=lambda wall: (-len(wall.at), wall.chunk))
    return {
        "runs": rows,
        "distribution": _distribution(rows),
        "chunks": [wall.as_dict() for wall in walls],
        "unwalled": dict(sorted(unwalled.items())),
    }


def _distribution(rows: Sequence[Mapping[str, Any]]) -> list[dict[str, int]]:
    """`[{chunks, runs}]` over every count from the shortest grind to the
    longest, zeroes included. See `collate` on why it is dense."""
    counts: dict[int, int] = {}
    for row in rows:
        chunks = row.get("chunks")
        if isinstance(chunks, int) and not isinstance(chunks, bool):
            counts[chunks] = counts.get(chunks, 0) + 1
    if not counts:
        return []
    return [
        {"chunks": chunks, "runs": counts.get(chunks, 0)}
        for chunks in range(min(counts), max(counts) + 1)
    ]


def _number(value: Any) -> float | None:
    """A JSON number, or `None` - `True` is an `int` in Python and would
    otherwise read as 1."""
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    return float(value)
