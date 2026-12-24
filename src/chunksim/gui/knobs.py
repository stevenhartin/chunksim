"""What an override *path* means, as opposed to where it is stored.

`costing/estimate.py` records which entries a priced number was read off, as
paths into the override file (`monsters/Abyssal demon`). This module is what
turns one of those back into something a person can look at and change: which
layer each value came from, what the layers underneath say, and whether a
proposed replacement is allowed.

**Two files, and which one a write goes to is the caller's decision, not
this module's.** `heuristics/overrides.json` is checked in and applies to
every map; `cache/overrides/<map_id>.json` belongs to one. Both are ordinary
merged config (`heuristics.CONFIG_BRANCHES`), so the same path addresses the
same thing in either, and `resolve` reports all four layers at once - a value
you cannot see being overridden is a number that looks wrong for no reason.

**Refuse rather than coerce**, following `gui/settings.py`: a path that is not
a known branch, or a value that is not finite, is rejected outright rather
than clamped or dropped. The estimator's whole stance is that it would rather
say nothing than say something plausible, and a knob quietly rounded to
something else would be exactly that failure moved into the editor.

**A leaf is a number; a branch is a group.** The file's shapes are not
uniform - `currencies/Coins` is a bare float, `monsters/Goblin` is an object
with a `value`, `slayer/Duradel/Abyssal demons` is an object with five - so
`NUMERIC_FIELD` says, per branch, which field carries the number a person
would edit. `None` means the branch's leaves *are* numbers. A path naming a
branch rather than a leaf (`slayer/Duradel`, which is what the superior
shared table reads) resolves to everything under it, and is shown rather than
edited: the number came off the whole table, so there is no single entry to
change.
"""

from __future__ import annotations

import math
from collections.abc import Mapping
from typing import Any

from chunksim import _engine

#: Which field of a branch's leaf carries the number worth editing, or `None`
#: where the leaf is the number. Branches absent from here are readable and
#: not editable - `monster_stats` and `spell_costs` are scraped structure
#: rather than a figure someone would argue with, and `training` and `quests`
#: belong to the skilling and quest buckets, which do not record knobs yet.
NUMERIC_FIELD: Mapping[str, str | None] = {
    "actions": None,
    "currencies": None,
    "rarities": None,
    "runs": None,
    "wait": None,
    "monsters": "value",
    "quests": "hours",
    "shops": "price",
    "slayer": "kills_per_hour",
    "superiors": "spawn_rate",
    "training": "value",
}

#: A branch whose editable figure needs a sentence of explanation to be
#: trusted rather than second-guessed. **One sentence of what the number
#: means, one of where it comes from** - the same two things `knobLayers`
#: draws underneath, in words rather than a stack of layer rows. A branch
#: whose leaf is self-explanatory once you can see its path
#: (`superiors/Colossal Hydra`, `quests/Dragon Slayer II`) has no entry:
#: adding one for every branch would bury the ones that actually correct a
#: wrong assumption under ones that only restate the label.
BRANCH_NOTES: Mapping[str, str] = {
    "actions": (
        "Seconds for one performance of this action - one imbue, one dose, "
        "one recipe step. Read off a guide's own actions-per-hour or a "
        "recipe's tick cost; an action nothing publishes falls back to a "
        "flat default. Overriding it moves every route that performs it."
    ),
    "currencies": (
        "How much of this currency can be earned an hour - Slayer points, "
        "shop tokens, anything that is not coins. Divides a shop price into "
        "hours, so a currency with no rate here prices nothing it buys "
        "either - those read as unpriced, not free."
    ),
    # **The one branch a simulated fight can outrank.** `monsters` and
    # `slayer` are the two places a number can be spent that this dialog's
    # own three config layers never held - see `app.js`'s `knobLayers`
    # `computed` line, which is what actually shows it. The note here only
    # has to say that this can happen, not repeat the number: the layer
    # stack above already does that.
    "monsters": (
        "Kills per hour for this monster. Simulated from this map's own "
        "BiS gear and levels wherever the fight can be priced that way, "
        "ahead of the scrape below - which only applies where the "
        "simulation can't run (gear out of reach, or a fight nothing here "
        "models). Set a number here to pin it against both."
    ),
    "quests": (
        "Hours to complete this quest once, start to finish. Read off the "
        "wiki's own stated length where it gives one; a quest that states "
        "none falls back to a flat default."
    ),
    "runs": (
        "Seconds for one completion of this raid or instance. The wiki "
        "publishes no duration for these at all, so every figure here is "
        "this project's own estimate rather than a scrape - correcting one "
        "is not disagreeing with a source, there isn't one."
    ),
    "shops": (
        "What this shop charges for this item, in whatever it sells in - "
        "paired with that currency's own rate (see `currencies`) to turn a "
        "price into hours."
    ),
    "slayer": (
        "One master's whole assignment table: how many of each task it "
        "hands out, and how fast each is killed. Sizes are per master; kill "
        "rates are shared across every master that can assign the same "
        "monster, and simulated the same way `monsters` are. The hours "
        "spent *waiting* for a gated task to come back around is a "
        "separate number - see `wait` - not this table."
    ),
    "superiors": (
        "How often this superior spawns from its ordinary counterpart's "
        "death while on a slayer task - roughly 1/200 unmodified. Raising "
        "it is what the Bigger and Badder unlock buys, per monster."
    ),
    "training": (
        "Experience an hour for this method, at the level it's read at. A "
        "number here is a hand pin and beats everything else, including "
        "this project's own modelled curve - which is what the estimate "
        "actually spends when nothing is pinned, so an empty box does not "
        "mean the method goes unpriced."
    ),
    # **`wait/<master>/<task>` is what a task-gated item's own knob list
    # names now** - it used to be `slayer/<master>/<task>`, whose
    # `kills_per_hour` looked like the wait but was never read by one
    # (`MasterRate.hours_to_be_assigned` excludes the gate task from its own
    # wait; that number feeds Slayer XP and other tasks' waits instead - a
    # real thing, just not this one). Rather than show a real-but-unrelated
    # figure next to a misleading label, this branch exists so the number
    # shown *is* the one thing the price actually depends on.
    "wait": (
        "Hours until this task is next assigned. Computed by default from "
        "the master's whole task list - weighted by how long each other "
        "task takes, preferring this map's own combat simulations where "
        "reachable - so there is no single wiki figure behind it. Set a "
        "number here to override that computation directly for this map."
    ),
}

#: How many keys deep a branch's leaves sit. **Not inferable from the path**,
#: which is why it is written down: real quest names contain the separator -
#: `Recipe for Disaster/Another Cook's Quest` is one key, not two - so
#: splitting on every `/` reads that as a two-level path into a branch that is
#: one level deep. It resolves to nothing, and a *write* would build a nested
#: object `load` then ignores, which is a correction that silently does not
#: apply.
#:
#: So the branch decides how many pieces there are, and the split takes the
#: last separator rather than the first: the leaf key of a two-level branch
#: (a skill, an item, an assignment) is the simple half, and the container (a
#: shop, a quest, a master) is where a slash would turn up.
BRANCH_DEPTH: Mapping[str, int] = {
    "shops": 2,
    "slayer": 2,
    "training": 2,
    "wait": 2,
}

#: Where a write may go. `site` is `heuristics/overrides.json`, which is
#: checked in and moves every map; `map` is the open map's own file.
SCOPES: tuple[str, ...] = ("site", "map")

#: The layers a value can come from, weakest first. Named rather than
#: numbered so a payload says `"scraped"` rather than `1`, which is the same
#: reason `Rate.source` is a string.
#:
#: **There is no `default` layer, and that is a fact about the file rather
#: than an omission here.** A default is applied per field inside
#: `heuristics.load` and `Heuristics`' own accessors - `kills_per_hour` falls
#: back to `DEFAULT_KPH` by what kind of monster it is - so there is no
#: config-shaped dictionary of them to lay underneath. A knob with no value
#: at any of these three is one the estimator is answering from somewhere
#: else - **usually a model rather than a default**, which is the part this
#: note used to get wrong. `effective` says which of those two it can speak
#: to; where it cannot, it says nothing rather than quoting a fallback the
#: estimate never spent.
LAYERS: tuple[str, ...] = ("scraped", "site", "map")


#: Every branch `load` reads out of a merged config - which is to say every
#: place a correction can be written in `heuristics/overrides.json` or a map's
#: own file.
#:
#: **Named here because the branch names and the `Heuristics` field names are
#: not the same**, and three of them differ: `currencies` becomes
#: `currency_per_hour`, `actions` becomes `action_seconds`, `shops` becomes
#: `shop_prices`. Anything that hands a user a path to go and edit has to
#: speak the file's names. The engine's `load` reads the same list.
CONFIG_BRANCHES: frozenset[str] = frozenset(
    {
        "actions",
        "burning",
        "conversions",
        "currencies",
        "farming",
        "gotr",
        "masters",
        "monster_stats",
        "monsters",
        "pickpockets",
        "quests",
        "rarities",
        "runs",
        "shops",
        "slayer",
        "spell_costs",
        "superiors",
        "training",
        "wait",
    }
)


def effective(path: str, heuristics: Any) -> float | None:
    """What this knob resolves to right now, with every fallback applied.

    **Because "default" is not a number and a reader wants the number.** There
    is no config-shaped layer of defaults to lay under the other three (see
    `LAYERS`) - a fallback is applied per field, by the accessor, and often
    depends on something the config does not hold. So it is asked of the rates
    the engine built, rather than reconstructed from the file.

    `None` where the branch is two levels deep and only one was given
    (`slayer/Duradel` is a table, not a figure), or where nothing has an
    opinion. A caller showing this must treat `None` as "no single number"
    rather than as zero. Three branches need saying:

    - **`training` never answers with the flat 1,000/hr fallback**, which the
      estimate almost never spends: a pin, then the *highest* band a model
      stamped with this path (`training_bands` takes a running maximum), then
      nothing. Reaching the second is why `routes_view.resolve_knob` pays for
      priced rates; config-only ones fall through to the third.
    - **`runs` has a model's figure for its default, not a constant**, since
      the wiki publishes no duration to scrape.
    - **`wait` reports only an override.** The computed figure needs the
      master's whole task list, so `resolve_knob` fills it in itself, precisely
      when this returns `None`.
    """
    parts = split(path)
    if len(parts) != 1 + BRANCH_DEPTH.get(parts[0], 1):
        return None
    found: float | None = _engine.panels.effective(list(parts), heuristics)
    return found


class KnobError(ValueError):
    """A path or value this module refuses. Carries what to tell the user."""


def split(path: str) -> tuple[str, ...]:
    """`monsters/Abyssal demon` -> `("monsters", "Abyssal demon")`.

    Raises `KnobError` for anything that is not a known branch followed by at
    least one key. **The branch check is the guard**: these paths address a
    file that is read back and parsed, so an unchecked one is a way to write
    arbitrary JSON into it - the discipline `settings.sanitise` applies to
    keys, applied to paths.

    **The branch decides how many keys follow, not the separator** - see
    `BRANCH_DEPTH`. A one-level branch keeps everything after it as a single
    key, slashes and all, which is what makes `quests/Recipe for
    Disaster/Freeing Evil Dave` address the quest it names rather than a
    nesting that does not exist.

    A two-level branch also accepts one key, which addresses the container
    rather than a leaf: `slayer/Duradel` is a real thing to ask about, since
    that is what the superior shared table is priced off.
    """
    branch, separator, rest = path.partition("/")
    if not separator or not rest:
        raise KnobError(f"{path!r} is not a knob: expected '<branch>/<key>'")
    if branch not in CONFIG_BRANCHES:
        raise KnobError(f"{branch!r} is not an override branch")
    if BRANCH_DEPTH.get(branch, 1) == 1 or "/" not in rest:
        return (branch, rest)
    container, _, leaf = rest.rpartition("/")
    if not container or not leaf:
        raise KnobError(f"{path!r} is not a knob: expected '<branch>/<key>/<key>'")
    return (branch, container, leaf)


def at(config: Mapping[str, Any], parts: tuple[str, ...]) -> Any:
    """What `parts` addresses in one layer, or `None` when it holds nothing."""
    found: Any = config
    for part in parts:
        if not isinstance(found, Mapping) or part not in found:
            return None
        found = found[part]
    return found


def _number(value: Any, branch: str) -> float | None:
    """The editable number inside a leaf, or `None` if there is not one."""
    field = NUMERIC_FIELD.get(branch)
    if field is not None:
        value = value.get(field) if isinstance(value, Mapping) else None
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    return float(value)


def resolve(
    path: str,
    *,
    scraped: Mapping[str, Any],
    site: Mapping[str, Any],
    map_overrides: Mapping[str, Any],
) -> dict[str, Any]:
    """One knob, at every layer, and which layer is in force.

    All three are reported rather than only the winner, because the question a
    person opens this to answer is usually "why is that number what it is" -
    and "because you set it three maps ago" is an answer only a full stack can
    give.

    `editable` is false for a branch-shaped path and for a leaf whose shape
    this module has no numeric field for. Saying so is the point: an editor
    that offered a box for something it could not write would be a lie with a
    cursor in it.
    """
    parts = split(path)
    branch = parts[0]
    layers = {
        "scraped": at(scraped, parts),
        "site": at(site, parts),
        "map": at(map_overrides, parts),
    }
    winner = next(
        (name for name in reversed(LAYERS) if layers[name] is not None), None
    )
    value = layers[winner] if winner is not None else None
    number = _number(value, branch)
    # A branch-shaped path (`slayer/Duradel`) is a group of leaves, and a leaf
    # whose branch has no single figure is structure. Neither has one number
    # to put in a box - and they are not the same reason, so they do not get
    # the same sentence. A dialog that said "read from the whole branch" over
    # a monster's hitpoints would be explaining the wrong thing.
    editable = number is not None or (winner is None and _editable_shape(parts))
    if editable:
        why = ""
    elif branch not in NUMERIC_FIELD:
        why = "several numbers, not one — read but not edited here"
    else:
        why = "read from the whole branch, not from one entry"
    return {
        "path": path,
        "branch": branch,
        # **The split, so the page does not have to know `BRANCH_DEPTH`.** A
        # second copy of that rule in JavaScript is a second thing to get
        # wrong about `Recipe for Disaster/Freeing Evil Dave`, and the page
        # only wants it to draw the path readably.
        "parts": list(parts),
        "layers": {
            name: {"value": held, "number": _number(held, branch)}
            for name, held in layers.items()
        },
        "layer": winner,
        "value": value,
        "number": number,
        "editable": editable,
        "why": why,
        "note": BRANCH_NOTES.get(branch, ""),
    }


def _editable_shape(parts: tuple[str, ...]) -> bool:
    """Whether a path that currently holds nothing could be written.

    A knob with no value anywhere is the normal case for a rate that has only
    ever been a default, and it must still be offerable - otherwise the only
    numbers you can correct are the ones somebody already corrected.
    """
    return parts[0] in NUMERIC_FIELD


def written(
    path: str, number: float | None, current: Mapping[str, Any]
) -> dict[str, Any]:
    """`current` with `path` set to `number`, or cleared when it is `None`.

    Returns a whole new config rather than mutating: this is what gets written
    to disk, and a half-applied edit is the one outcome worse than a refused
    one. Clearing prunes the branches it empties, so removing the last
    correction leaves `{}` and `cache.write_map_overrides` can delete the file
    - which keeps "no corrections" a single state rather than two.
    """
    parts = split(path)
    branch = parts[0]
    if branch not in NUMERIC_FIELD:
        raise KnobError(f"{branch!r} entries are not editable here")
    if number is not None and (
        isinstance(number, bool) or not math.isfinite(number) or number <= 0
    ):
        raise KnobError(f"{number!r} is not a positive, finite number")

    updated = _deepcopy(current)
    if number is None:
        _prune(updated, parts)
        return updated

    field = NUMERIC_FIELD[branch]
    holder: dict[str, Any] = updated
    for part in parts[:-1]:
        nested = holder.get(part)
        holder[part] = dict(nested) if isinstance(nested, Mapping) else {}
        holder = holder[part]
    leaf = parts[-1]
    if field is None:
        holder[leaf] = number
    else:
        existing = holder.get(leaf)
        entry = dict(existing) if isinstance(existing, Mapping) else {}
        entry[field] = number
        # **Say who set it.** Every other entry in the file carries a `source`
        # and `heuristics/README.md` is built on them being readable; an entry
        # that appeared with no provenance would be indistinguishable from a
        # scrape that went wrong.
        entry.setdefault("source", "hand: edited in the estimate panel")
        holder[leaf] = entry
    return updated


def _deepcopy(config: Mapping[str, Any]) -> dict[str, Any]:
    return {
        key: _deepcopy(value) if isinstance(value, Mapping) else value
        for key, value in config.items()
    }


def _prune(config: dict[str, Any], parts: tuple[str, ...]) -> None:
    """Remove `parts`, and any branch it leaves empty."""
    head, rest = parts[0], parts[1:]
    if head not in config:
        return
    if not rest:
        del config[head]
        return
    nested = config[head]
    if isinstance(nested, dict):
        _prune(nested, rest)
        if not nested:
            del config[head]


__all__ = ["KnobError", "LAYERS", "NUMERIC_FIELD", "SCOPES", "at", "resolve", "split", "written"]
