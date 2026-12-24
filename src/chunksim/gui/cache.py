"""The disk, as the GUI sees it.

**Most of this is the C++ engine's `store/cache`, said in Python.** The command
line and the server share one cache directory, so there is one implementation of
where a file goes and how it is written, and this module is the face of it: the
functions in the first half are bound rather than written here, and their
rationale is in `engine/store/cache.hpp`.

What *is* written here belongs to the page alone and the command line never
reads it - the window's geometry, the settings, the icons and section masks, the
remembered tile version and update check - along with the two stamps the page
polls to notice that something underneath it moved.

**The only module in the package that touches disk**, `routes_reference`'s own
packaged resources aside. Every write is atomic, here as in the engine.
"""

from __future__ import annotations

import os
import re
from collections.abc import Mapping
from dataclasses import dataclass
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

from chunksim import _engine

_store = _engine.store

# The blobs that ship beside this package, wherever it was installed.
_store.set_packaged_heuristics(Path(__file__).resolve().parent.parent / "heuristics")

#: Asked for something the cache does not hold. The message says what to run.
CacheMissError = _engine.CacheMissError

data_root = _store.data_root
cache_root = _store.cache_root
kind_root = _store.kind_root
cache_path = _store.cache_path
split_map_id = _store.split_map_id
resolve_map_path = _store.resolve_map_path
read_cache = _store.read_cache
write_cache = _store.write_cache
map_size = _store.map_size
remove_map = _store.remove_map
remove_computed = _store.remove_computed
blob_path = _store.blob_path
blob_source = _store.blob_source
read_blob = _store.read_blob
write_blob = _store.write_blob
chunkinfo_source = _store.chunkinfo_source
read_chunkinfo = _store.read_chunkinfo
file_digest = _store.file_digest
overrides_path = _store.overrides_path
overrides_source = _store.overrides_source
read_overrides = _store.read_overrides
write_overrides = _store.write_overrides
map_overrides_path = _store.map_overrides_path
read_map_overrides = _store.read_map_overrides
write_map_overrides = _store.write_map_overrides
player_path = _store.player_path
read_player = _store.read_player
write_player = _store.write_player
read_base_payload = _store.read_base_payload
read_batch = _store.read_batch
read_rolls = _store.read_rolls
read_timeline = _store.read_timeline
write_timeline = _store.write_timeline
gui_root = _store.gui_root
list_maps = _store.list_maps

#: The three kinds, one directory each. `fetched` came from Firebase;
#: `simulated` was rolled by `chunksim simulate`; `unlocked` is what
#: `chunksim unlock --cache-map` writes - a map with one chunk added.
#:
#: **`unlocked` used to be filed under `simulated`**, and this file argued for
#: that: both mean "this project computed it, upstream never saw it", and a
#: third kind would have to be taught to every removal path to buy nothing.
#: What it buys is being able to *tell them apart*, which is what the picker
#: needed and what that argument did not weigh.
FETCHED = "fetched"

SIMULATED = "simulated"

#: A map a person changed by hand and committed under a new name - tasks
#: ticked off, chunks unlocked, one at a time or six at once.
EDITED = "edited"

#: Everything this project computed, as opposed to fetched. The removal paths
#: take this rather than naming `SIMULATED`, so a new kind is one line here
#: instead of a hunt.
COMPUTED_KINDS = (SIMULATED, EDITED)

CHUNKINFO_BLOB_NAME = "chunkinfo"

TASKS_MAP_BLOB_NAME = "tasks_map"

#: The scraped half of the estimator's numbers - see `heuristics.py` for why
#: the hand-edited half lives outside `cache/` instead.
WIKI_RATES_BLOB_NAME = "wiki_rates"

#: Per-action experience and tick costs from the wiki's `recipe` table.
#: Its own blob rather than part of `wiki_rates`: a different API, a much
#: lower refresh cadence, and `derived_cache.PricingDigests` hashes the rates
#: blob - folding recipes in would throw away every stored enrichment each
#: time they were refetched.
RECIPES_BLOB_NAME = "wiki_recipes"

#: Upstream item names the wiki now files under a different title, written by
#: `chunksim recipes` beside the recipes it exists to make joinable.
#:
#: **Its own blob because it is about a different thing.** `wiki_recipes` is
#: what the wiki knows; this is what upstream's vocabulary and the wiki's
#: disagree about, which changes when the *game* renames an item rather than
#: when a recipe does. Keeping it out of `wiki_recipes` also leaves that
#: blob's `data` a plain skill -> rows mapping, which `recipes_from`
#: iterates as skills.
ALIASES_BLOB_NAME = "wiki_aliases"

#: The courier task table and the coordinates that place its ports, written by
#: `chunksim heuristics` beside the rates.
#:
#: **Its own blob for `wiki_aliases`' reason**: it is a different kind of fact.
#: `wiki_rates` is what somebody observed an hour of a method to pay and moves
#: when a guide is re-timed; this is the game's own table of deliveries and
#: moves only when Jagex adds a port. Keeping it out also leaves `wiki_rates`'
#: `data` the flat section -> rates mapping every reader of it iterates.
COURIER_BLOB_NAME = "courier_tasks"

#: The bounty table and the sea monsters' health, written on the same trip.
#:
#: **Its own blob rather than part of `courier_tasks`** for that blob's own
#: reason: a courier task is a delivery between two ports and a bounty is a
#: monster with a drop rate, and the second carries `Boat combat`'s health
#: table with it. One blob holding both would make `data` a union nobody
#: iterates.
BOUNTY_BLOB_NAME = "bounty_tasks"

#: The wiki-derived blobs that **ship with the code** rather than being fetched
#: by a user.
#:
#: **Wiki parsing is a developer activity and its output is a config file.**
#: `chunksim heuristics` and `chunksim recipes` reach ~200 wiki pages between
#: them to answer questions whose answers only move on a game update - what one
#: action pays, how long it takes, what it consumes - so making every install
#: ask them again is a network dependency the estimator does not otherwise
#: have, and it is the difference between a GUI that works offline and one
#: that does not. Measured before this: of 2,411 reachable training methods,
#: **1,229 priced only when the fetched blobs were present** and 348 without.
#:
#: The precedent is `gathering.json`, which was already this: scraped by a
#: developer command, checked in, shipped as package data, corrected through
#: `overrides.json` like everything else. These three join it, read by
#: `blob_source` and written by `blob_write_path`.
SHIPPED_BLOB_NAMES: tuple[str, ...] = (
    WIKI_RATES_BLOB_NAME,
    RECIPES_BLOB_NAME,
    ALIASES_BLOB_NAME,
    COURIER_BLOB_NAME,
    BOUNTY_BLOB_NAME,
)

#: Binary assets the GUI needs, kept beside the JSON blobs. Every one of them
#: is fetched rather than committed, because all of it is somebody else's
#: artwork - see `api.SECTION_OVERLAY_URL`.
#:
#: **The world map is deliberately not among them.** It is the wiki's
#: cartography tiles now and the browser loads them straight from the wiki's
#: CDN, so nothing here ever holds one; a checkout that predates the change has
#: a stale `world_map.jpg` (or `.png`) in here, which nothing reads and which
#: is safe to delete. See `api.MAP_TILE_URL` for why that is a licence
#: decision rather than a saving.
ASSET_DIR_NAME = "assets"

#: The map-tile render the browser should ask for, remembered so a restart
#: does not re-scrape the wiki. An ordinary blob: `{"data": "2026-07-29_a",
#: "fetched_at": ..., "source": ...}`.
TILE_VERSION_BLOB_NAME = "tile_version"

#: The last answer from the release check. Remembered so opening the GUI five
#: times in an afternoon asks GitHub once, the same bargain `tile_version`
#: makes with the wiki.
UPDATE_BLOB_NAME = "update"

#: How long that answer stands. A day is short enough that an update is noticed
#: the day after it ships and long enough that the check is not part of what
#: opening the app costs.
UPDATE_MAX_AGE_HOURS = 24.0

TILE_VERSION_ENV_VAR = "CHUNKSIM_TILE_VERSION"

#: How long a remembered tile version is used before the wiki is asked again.
#: The wiki re-renders every few weeks, and a version that has moved costs a
#: blank map rather than a stale one - the old paths 404 - so this is short
#: enough to self-heal within a day and long enough that opening the GUI
#: repeatedly does not scrape a page each time.
TILE_VERSION_MAX_AGE_HOURS = 24.0

#: Subdirectories of `assets/` holding the many-small-files kinds: one
#: 192x192 mask per (chunk, section), one icon per skill, and one per Combat
#: Achievement tier. All are fetched lazily, one file at a time, because a
#: chunk has a handful of sections and nobody opens all 1,534 masks.
SECTION_OVERLAY_DIR = "section_overlays"

SKILL_ICON_DIR = "skill_icons"

CA_ICON_DIR = "ca_icons"

#: The six Combat Achievement tiers, in the order the game ranks them. An
#: allowlist rather than a pattern, because there are six of them for ever -
#: which also makes it the validation `ca_tier_icon_path` needs.
CA_TIERS: tuple[str, ...] = ("easy", "medium", "hard", "elite", "master", "grandmaster")

#: Where the GUI remembers how its window was left. Not a blob: it has no
#: upstream source, no `fetched_at`, and is rewritten many times a session.
GUI_WINDOW_FILE = "window.json"

#: The interface's own preferences - which axis the hours graph draws, where the
#: time bands sit. A sibling of `window.json` for the same reasons, plus one:
#: it belongs to the *person*, not to any map, so it must not live under
#: `cache/maps/`. What it means is `gui/settings.py`'s; this module only knows
#: it is JSON on disk.
GUI_SETTINGS_FILE = "settings.json"

GUI_PROFILE_DIR = "profile"

#: A batch's `origin`: which *kind* of computed batch it is, within one `kind`.
#: A grind batch is `SIMULATED` like any other - the runs in it really are
#: simulations, which is what `kind` is for and what the picker says - but it
#: answers a different question and opens a different dialog. That is a finer
#: fact than the kind, so it rides in the metadata rather than splitting one.
GRIND_ORIGIN = "grind"

#: A section overlay's identity: `<chunk>-<section>`, where a section is a
#: number or upstream's `W`-prefixed water variant (`12850-W1`). This is the
#: one asset name that comes from a URL, so it is matched whole - the digits
#: and the `W` are the entire alphabet, which leaves `.` and `/` nothing to
#: hide in.
_OVERLAY_RE = re.compile(r"\d+-W?\d+")

#: A skill's name, which indexes an icon. Letters only, so the same argument
#: applies.
_SKILL_RE = re.compile(r"[A-Za-z]+")

@dataclass(frozen=True)
class DerivedEntry:
    """One stored derivation: its key, its size, and when it was last read."""

    key: str
    size: int
    accessed_at: datetime


def _entries(found: list[tuple[str, int, float]]) -> list[DerivedEntry]:
    return [DerivedEntry(key, size, datetime.fromtimestamp(at, UTC)) for key, size, at in found]


def list_derived(root: Path | None = None) -> list[DerivedEntry]:
    """Every stored derivation, most recently read first."""
    return _entries(_store.list_derived(root))


def prune_derived(root: Path | None = None, *, max_age_days: float | None = None) -> list[DerivedEntry]:
    """Drop what has not been read for `max_age_days`, and say what went."""
    return _entries(_store.prune_derived(root, max_age_days))


def gui_profile_dir(root: Path | None = None) -> Path:
    """The browser profile `chunksim-gui`'s app window runs in.

    Its own, and not the user's, for a reason that is mechanical rather than
    tidy: Chrome hands a URL to an already-running instance unless pointed at a
    separate profile, and the launched process then exits immediately - taking
    the server with it. See `gui/browser.py`.
    """
    return gui_root(root) / GUI_PROFILE_DIR


def asset_path(name: str, root: Path | None = None) -> Path:
    """Where a binary asset lives. `name` is a fixed constant, never user input."""
    return cache_root(root) / ASSET_DIR_NAME / name


def section_overlay_path(name: str, root: Path | None = None) -> Path:
    """Where one section mask is cached. `name` is `<chunk>-<section>`.

    **This is the only asset name that reaches here from a URL**, so it is
    validated against `_OVERLAY_RE` in full rather than sanitised. `fullmatch`
    on an alphabet of digits and one `W` is not a filter that something can be
    smuggled through - there is no `.`, no `/` and no `%` in the language at
    all - which is the same argument the GUI's static allowlist makes and the
    reason neither needs a second check downstream.
    """
    if not _OVERLAY_RE.fullmatch(name):
        raise ValueError(f"not a section overlay name: {name!r}")
    return asset_path(f"{SECTION_OVERLAY_DIR}/{name}.png", root)


def skill_icon_path(skill: str, root: Path | None = None) -> Path:
    """Where one skill's icon is cached. Validated like `section_overlay_path`."""
    if not _SKILL_RE.fullmatch(skill):
        raise ValueError(f"not a skill name: {skill!r}")
    return asset_path(f"{SKILL_ICON_DIR}/{skill}.png", root)


def stats_icon_path(root: Path | None = None) -> Path:
    """Where the Stats tab icon is cached. No argument, so nothing to
    validate - the one icon standing for all twenty-four skills."""
    return asset_path("stats.png", root)


def ca_tier_icon_path(tier: str, root: Path | None = None) -> Path:
    """Where one Combat Achievement tier badge is cached.

    Validated against `CA_TIERS` outright rather than against a pattern: the
    set is six names and will stay six, so membership is a stronger check than
    any alphabet - see `section_overlay_path` on why that matters here.
    """
    if tier not in CA_TIERS:
        raise ValueError(f"not a combat achievement tier: {tier!r}")
    return asset_path(f"{CA_ICON_DIR}/{tier}.png", root)


def write_asset_at(path: Path, blob: bytes) -> Path:
    """Store a binary asset, atomically, at a path the caller already decided.

    The path comes in rather than a name because every asset left here is a
    *nested* one - a section mask, a skill icon - whose name has to be
    validated by `section_overlay_path` or `skill_icon_path` before anything
    joins it onto a directory.

    Same temp-file-plus-`os.replace` as `write_derived`, for the same reason:
    a reader never sees a partial file, so a mask being refetched under a
    request serves one version or the other rather than a truncated PNG.
    """
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_name(f".{path.name}.{os.getpid()}.tmp")
    temp.write_bytes(blob)
    os.replace(temp, path)
    return path


def gui_window_path(root: Path | None = None) -> Path:
    """Where the GUI's remembered window geometry lives."""
    return gui_root(root) / GUI_WINDOW_FILE


def read_gui_window(root: Path | None = None) -> dict[str, Any]:
    """How the window was last left, or `{}` if it never has been.

    Empty rather than an error because the caller's response to "no saved
    geometry" is to pick a default, and a first run is not a fault.
    """
    try:
        return _store.read_json_object(gui_window_path(root))
    except (CacheMissError, OSError):
        return {}


def write_gui_window(geometry: dict[str, Any], root: Path | None = None) -> Path:
    """Remember how the window was left. Atomic, like everything else here."""
    path = gui_window_path(root)
    path.parent.mkdir(parents=True, exist_ok=True)
    return _store.write_json(path, geometry)


def gui_settings_path(root: Path | None = None) -> Path:
    """Where the interface's preferences live."""
    return gui_root(root) / GUI_SETTINGS_FILE


def read_gui_settings(root: Path | None = None) -> dict[str, Any]:
    """What the user has changed, or `{}` if they never have.

    Empty rather than an error, exactly as `read_gui_window` is: the caller's
    answer to "nothing saved" is `gui.settings.DEFAULTS`, and a first run is
    not a fault. **Unvalidated** - this returns whatever object is on disk and
    `gui.settings.sanitise` decides what any of it means, so a hand-edited file
    cannot put a nonsense band into the page by going round the POST handler.
    """
    try:
        return _store.read_json_object(gui_settings_path(root))
    except (CacheMissError, OSError):
        return {}


def write_gui_settings(settings: dict[str, Any], root: Path | None = None) -> Path:
    """Remember the interface's preferences. Atomic, like everything else here."""
    path = gui_settings_path(root)
    path.parent.mkdir(parents=True, exist_ok=True)
    return _store.write_json(path, settings)


def tile_version_override() -> str | None:
    """`CHUNKSIM_TILE_VERSION`, for pinning a render the wiki no longer advertises.

    The escape hatch for the one fragile thing about the tile source: the
    version is scraped out of a page, and a page can change shape. Set this and
    nothing is scraped at all.
    """
    value = (os.environ.get(TILE_VERSION_ENV_VAR) or "").strip()
    return value or None


def read_tile_version(root: Path | None = None) -> tuple[str, float]:
    """The remembered tile version and its age in hours.

    The age is returned rather than judged here, because `cache.py` decides
    nothing about the network: whether an old version is worth re-scraping is
    the caller's call, and the caller is also the one that can fall back to
    this value when the scrape fails.
    """
    envelope = read_blob(TILE_VERSION_BLOB_NAME, root, hint="the GUI fetches this itself")
    data = envelope.get("data")
    version = data.get("version") if isinstance(data, dict) else None
    if not isinstance(version, str) or not version:
        raise CacheMissError(f"no tile version in {blob_path(TILE_VERSION_BLOB_NAME, root)}")
    try:
        fetched = datetime.fromisoformat(str(envelope.get("fetched_at")))
    except ValueError:
        # An unreadable timestamp means "as old as it gets", which sends the
        # caller to the network - the safe direction, since the cost is one
        # request and the alternative is trusting a version forever.
        return version, float("inf")
    return version, (datetime.now(UTC) - fetched).total_seconds() / 3600


def write_tile_version(version: str, source: str, root: Path | None = None) -> Path:
    """Remember `version`, so a restart does not scrape the wiki again."""
    return write_blob(TILE_VERSION_BLOB_NAME, {"version": version}, source, root)


def read_update(root: Path | None = None) -> tuple[dict[str, Any], float]:
    """The remembered release check and its age in hours.

    Shaped like `read_tile_version` and for the same reason: this module says
    how old the answer is and nothing about whether that is too old. An empty
    dict is a real answer - it is what "checked, and there are no releases"
    looks like, and it must be remembered or every launch re-asks.
    """
    envelope = read_blob(UPDATE_BLOB_NAME, root, hint="the GUI checks this itself")
    data = envelope.get("data")
    if not isinstance(data, dict):
        raise CacheMissError(f"no update check in {blob_path(UPDATE_BLOB_NAME, root)}")
    try:
        fetched = datetime.fromisoformat(str(envelope.get("fetched_at")))
    except ValueError:
        return data, float("inf")
    return data, (datetime.now(UTC) - fetched).total_seconds() / 3600


def write_update(release: Mapping[str, Any], source: str, root: Path | None = None) -> Path:
    """Remember a release check, answer and timestamp together."""
    return write_blob(UPDATE_BLOB_NAME, dict(release), source, root)


def data_stamp(root: Path | None = None, map_id: str | None = None) -> tuple[tuple[int, int], ...]:
    """`(mtime_ns, size)` per file a panel's answer is computed from.

    **A different question from `reference_stamp`, which is why it is a
    different function.** That one asks "is my in-process memo of the wiki
    files still good"; this asks "has anything the browser drew from changed on
    disk". The sets overlap but the export is the difference, and the export is
    the whole point: a panel that rendered before `chunkinfo.json` existed has
    to notice when it arrives, and nothing else on disk moves when it does.

    Cheap for the same reason as `reference_stamp` - five `stat` calls, asked
    on a timer - and a missing file stamps `(0, 0)`, so *appearing* moves it.
    That is the case this exists for.
    """
    stamps = [
        _stat_stamp(blob_path(CHUNKINFO_BLOB_NAME, root)),
        _stat_stamp(blob_path(TASKS_MAP_BLOB_NAME, root)),
    ]
    # **The map directories too, or a map *appearing* is invisible.** A
    # directory's mtime moves when an entry is added or removed, which is
    # exactly the event - the first `fetch` finishing is what turns "nothing
    # cached yet" into a world, and nothing else on disk moves when it does.
    # Three more `stat`s; the contents are not walked.
    stamps += [_stat_stamp(kind_root(kind, root)) for kind in (FETCHED, *COMPUTED_KINDS)]
    return tuple(stamps) + reference_stamp(root, map_id)


def _stat_stamp(path: Path) -> tuple[int, int]:
    """`(mtime_ns, size)`, or `(0, 0)` when the file is not there yet."""
    try:
        info = path.stat()
    except OSError:
        return (0, 0)
    return (info.st_mtime_ns, info.st_size)


def reference_stamp(
    root: Path | None = None, map_id: str | None = None
) -> tuple[tuple[int, int], ...]:
    """`(mtime_ns, size)` per reference file, for spotting an edit cheaply.

    **Not a content hash, and not a substitute for one.** `file_digest` keys
    the caches, where being wrong means serving numbers computed against data
    that has since changed; this only decides whether an in-process memo of
    those files is still worth keeping, where being wrong once in a while
    means re-reading 2.5MB. A handful of `stat` calls against ~9ms of hashing is what
    makes it worth having a separate answer.

    A missing file stamps as `(0, 0)`, so appearing or vanishing both move it.
    """
    stamps: list[tuple[int, int]] = []
    paths = [
        blob_source(WIKI_RATES_BLOB_NAME, root),
        blob_source(RECIPES_BLOB_NAME, root),
        blob_source(ALIASES_BLOB_NAME, root),
        blob_source(COURIER_BLOB_NAME, root),
        blob_source(BOUNTY_BLOB_NAME, root),
        overrides_path(root),
    ]
    if map_id is not None:
        # The map's own two, and the ones most likely to move while the
        # server is up: this is what the Estimate tab writes when someone
        # corrects a number, so a memo that did not watch it would serve the
        # pre-edit answer back to the person who just made the edit.
        paths.append(map_overrides_path(map_id, root))
        # And its sibling, for the same reason: the linked account's experience is
        # a layer under `resolve_levels`, and the Skills panel writes it while
        # the server is up. **Both files a run resolves through** - see
        # `read_player` - or linking an account on a batch would leave every
        # run of it drawing the levels it had before.
        paths.append(player_path(map_id, root))
        name, run = split_map_id(map_id)
        if run:
            paths.append(player_path(name, root))
    for path in paths:
        try:
            info = path.stat()
        except OSError:
            stamps.append((0, 0))
        else:
            stamps.append((info.st_mtime_ns, info.st_size))
    return tuple(stamps)
