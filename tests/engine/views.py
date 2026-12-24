"""Where a test's spelling and the engine's differ, and nothing more.

**An entry here may rename, reorder or gather arguments; it may never compute.**
Anything that works an answer out belongs in the engine, or the test that calls
it is testing this file.
"""

from __future__ import annotations

import dataclasses
import functools
import importlib
from functools import cached_property
from types import ModuleType
from typing import Any, Callable

import engine._reflected as _reflected
from engine.spelling import MOVED

ADAPT: dict[str, Callable[[ModuleType], None]] = {}


def adapts(name: str) -> Callable[[Callable[[ModuleType], None]], Callable[[ModuleType], None]]:
    def keep(call: Callable[[ModuleType], None]) -> Callable[[ModuleType], None]:
        ADAPT[name] = call
        return call

    return keep


def of(name: str) -> Any:
    """Another engine module, by the name a test would import."""
    return importlib.import_module("engine." + name)


def resolver(module: ModuleType, inner: str) -> Callable[[str], Any]:
    """`module.__getattr__`: a name the engine spells or files differently.

    `_helper` is `helper`, since an anonymous namespace says it already, and a
    table built on first use is a function there: `SCRIPT` is `script()`.
    """

    def find(name: str) -> Any:
        if name.startswith("__"):
            raise AttributeError(name)
        held = vars(module)
        if path := MOVED.get(f"{inner}.{name}"):
            package, _, other = path.removesuffix("()").rpartition(".")
            found = getattr(of(package), other)
            return found() if path.endswith("()") else found
        plain = name.lstrip("_")
        if plain in held:
            return held[plain]
        if plain.isupper() and callable(held.get(plain.lower())):
            return held[plain.lower()]()
        raise AttributeError(f"engine.{inner} has no {name}")

    return find


class ChunkInfo:
    """An export as a test writes one: the dict, and the engine's reading of it.

    The dict is kept so that a test may look back at what it wrote; every
    engine function is handed the compiled one.
    """

    def __init__(self, data: Any) -> None:
        self.data = data

    @cached_property
    def _compiled(self) -> Any:
        return _reflected.chunk_info(self.data)

    @property
    def _native_held(self) -> Any:
        return self._compiled._native_held

    @property
    def challenges(self) -> Any:
        return self.data.get("challenges", {})

    def __getattr__(self, name: str) -> Any:
        if name.startswith("_"):
            raise AttributeError(name)
        return getattr(self._compiled, name)


# A parameter of the tests' and what the engine calls it.
SAME = {
    "chunk_info": ("info",),
    "challenges": ("info",),
    "reachable_sections": ("reachable",),
    "source_index": ("index",),
    "material_seconds": ("collect",),
    "input_seconds": ("collect",),
    "chunk_id": ("chunk",),
    "opt_out_sections": ("opt_out",),
    "opt_out_sections_water": ("opt_out_water",),
    "unresolved_sections_open": ("unresolved_open",),
    "task_name": ("task", "name"),
    "value": ("text",),
    "level": ("skill_level", "sailing", "mining", "fishing"),
    "fishing_level": ("fishing",),
    "firemaking_level": ("firemaking",),
    "woodcutting_level": ("woodcutting",),
    "strength_level": ("strength",),
    "bucket_rows": ("rows",),
    "costs": ("spell_costs",),
    "linked_experience": ("linked",),
    "experience": ("set",),
    "base_payload": ("base",),
    "start_time_ms": ("start_ms",),
    "base_held": ("base",),
    "batch_dir": ("batch",),
    "template": ("name",),
    "clue_complete_amount": ("amount",),
    "rare_drop_amount": ("amount",),
    "secondary_primary_amount": ("amount",),
}
# The engine takes a struct where the tests pass keywords: which one, and as what.
GATHERED = {
    "derive.challenges.calc_challenges": ("in", "derive.challenges.ChallengeInputs"),
    "derive.sources.gather_chunks_info": ("in", "derive.sources.GatherInputs"),
    "derive.bis.compute_bis": ("in", "derive.bis.BisInputs"),
    "derive.active_tasks.classify_tasks": ("in", "derive.active_tasks.ClassifyInputs"),
    "derive.sections.unlocked_sections": ("options", "derive.sections.SectionOptions"),
    "store.cache.write_player": ("player", "store.cache.Player"),
    "store.cache.write_sim_run": ("run", "store.cache.SimRun"),
}


def _field(mine: str, known: set[str]) -> str:
    return next((name for name in (mine, *SAME.get(mine, ())) if name in known), mine)


def respell(call: Any, spelt: str, gathered: tuple[str, str] | None) -> Any:
    """`call`, taking its arguments in the order and by the names `spelt` gives."""
    names = spelt.split()

    @functools.wraps(call)
    def run(*args: Any, **kwargs: Any) -> Any:
        given = dict(zip(names, args, strict=False)) | kwargs
        if len(args) > len(names) or not given.keys() <= set(names):
            return call(*args, **kwargs)  # already the engine's own spelling
        for wanted in call.names:
            left = dict(given)
            out: dict[str, Any] = {}
            for name in wanted:
                for mine in names:
                    if mine in left and (mine == name or name in SAME.get(mine, ())):
                        value = left.pop(mine)
                        if mine == "challenges" and not hasattr(value, "_native_held"):
                            value = ChunkInfo({"challenges": value})
                        out[name] = value
                        break
            if gathered is not None:
                name, path = gathered
                package, _, record = path.rpartition(".")
                fields = getattr(of(package), record)
                known = set(fields.__dataclass_fields__)
                left |= {k: out.pop(k) for k in list(out) if k in known and k not in wanted}
                out[name] = fields(**{_field(k, known): v for k, v in left.items() if v is not None})
                left = {}
            if not left:
                ordered = [out.get(name) for name in wanted]
                while ordered and wanted[len(ordered) - 1] not in out:
                    ordered.pop()
                return call(*ordered)
        raise TypeError(f"{call.__name__}: no parameter of the engine's for {sorted(left)}; it takes {call.names}")

    return run


def _by_name(rows: Any) -> dict[str, Any]:
    return {row.category: row for row in rows}


def field_names(cls: str, **spelt: Any) -> None:
    """What a test calls a class's fields: the engine's name, or `(name, reading, writing)`."""
    _reflected.ALIASES.setdefault(cls, {}).update(spelt)
