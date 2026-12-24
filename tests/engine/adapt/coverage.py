"""`costing/coverage` and the report `cli/training` prints from it. See `engine/views.py`."""

from __future__ import annotations

from typing import Any

from engine.views import ChunkInfo, adapts, of

# The engine's enumerators, in the order of the words it prints them as.
_ENUMERATORS = ("Uncompletable", "Unreachable", "OneOff", "Refused", "Unpriced", "Guess", "Published", "Pinned", "Modelled")


def _status(word: str) -> str:
    return dict(zip(of("costing.coverage").STATUSES, _ENUMERATORS, strict=True))[word]


def _word(status: str) -> str:
    return str(dict(zip(_ENUMERATORS, of("costing.coverage").STATUSES, strict=True))[status])


@adapts("costing.coverage")
def _coverage(module: Any) -> None:
    module.STATUSES, module.BLOCKERS = tuple(module.STATUSES), tuple(module.BLOCKERS)
    module.UNCOMPLETABLE, module.UNREACHABLE, module.ONE_OFF, module.REFUSED = module.STATUSES[:4]
    module.INPUT = "input"
    module.SKILLS = tuple(module.skills())
    said, listed, held, compiled = module.status_of, module.statuses_for, module.MethodStatus, module.Reachability

    def status_of(match: str, *, absent: str = module.UNREACHABLE, **rest: bool) -> str:
        return _word(said(match, module.StatusOf(absent=_status(absent), **rest)))

    def reachability(
        *, items: Any, objects: Any, tasks: Any, npcs: Any, chunks: Any, rules_off: Any = (), families: Any = None
    ) -> Any:
        """The world these say, as a derivation and the state it came from would."""
        found = of("derive.challenges").ChallengeResult(
            valid={"Nonskill": dict.fromkeys(tasks, True)},
            available_items={name: {"a source": "a tag"} for name in items},
            available_objects={name: {"a chunk": True} for name in objects},
        )
        world = of("derive.pipeline").Derived(
            challenges=found,
            source_index=of("derive.sources").SourceIndex(npcs={name: {"a chunk": "a tag"} for name in npcs}),
            expanded_chunks=dict.fromkeys(chunks, True),
        )
        plus = {name: list(members) for name, members in (families or {}).items()}
        info = ChunkInfo({"codeItems": {"itemsPlus": plus}})
        return compiled(world, of("derive.pipeline").MapState(chunk_info=info, rules=dict.fromkeys(rules_off, False)))

    def statuses_for(info: Any, heuristics: Any, skill: str, reachable: Any) -> Any:
        nowhere = reachability(items=(), objects=(), tasks=(), npcs=(), chunks=())
        rows = listed(info, heuristics, skill, reachable, False, "Unreachable", nowhere)
        return tuple(_Row(row) for row in rows)

    module.status_of, module.statuses_for, module.Reachability = status_of, statuses_for, reachability
    module.MethodStatus = lambda *, status, effective_xp_per_hour=None, **rest: held(status=_status(status), **rest)


class _Row:
    """A row whose status reads as the word printed for it."""

    def __init__(self, held: Any) -> None:
        self._held = held

    def __getattr__(self, name: str) -> Any:
        return getattr(self._held, name)

    @property
    def status(self) -> str:
        return _word(self._held.status)


@adapts("cli.training")
def _training(module: Any) -> None:
    from engine.adapt.cli import _printed

    coverage = of("costing.coverage")
    rows, table, resolve, ceiling = module.print_skill, module.print_category, module.resolve, module.ceiling
    module.STATUS_LABELS = {word: module.label(_status(word)) for word in coverage.STATUSES}
    module.QUIET_STATUSES = {word for word in coverage.STATUSES if module.quiet(_status(word))}

    def print_skill(held: Any, skill: str, limit: Any = None, status: str | None = None) -> None:
        with _printed():
            rows(list(held), skill, limit, None if status is None else _status(status))

    def print_category(held: Any, status: str, limit: Any) -> None:
        with _printed():
            table(sorted((skill, list(each)) for skill, each in held.items()), _status(status), limit)

    module.print_skill, module.print_category = print_skill, print_category
    module.resolve = lambda given, names, what: resolve(given, list(names), what)
    module.ceiling = lambda info, rules_from=None: ceiling(info, rules_from)
