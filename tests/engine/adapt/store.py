"""`store/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from enum import StrEnum
from typing import Any

import engine._reflected as _reflected
from engine.views import adapts


@adapts("store.cache")
def _cache(module: Any) -> None:
    module.CacheMissError = _reflected.CacheMissError
    for name, held in list(vars(module).items()):
        if name.endswith("_BLOB"):
            setattr(module, f"{name}_NAME", held)
    module.PACKAGED_OVERRIDES = module.packaged_heuristics() / "overrides.json"
    module.PACKAGED_GATHERING = module.packaged_heuristics() / "gathering.json"
    module.sims_root = lambda root=None: module.kind_root(module.SIMULATED, root)
    module.read_derived = _as_bytes(module.read_derived)
    split = module.split_map_id

    def split_map_id(map_id: str) -> tuple[str, str | None]:
        batch, run = split(map_id)
        return batch, run or None  # an empty text is the engine's "none"

    module.split_map_id = split_map_id


def _as_bytes(call: Any) -> Any:
    """A string that happens to be text crosses as one; an entry is bytes."""

    def run(*args: Any, **kwargs: Any) -> Any:
        found = call(*args, **kwargs)
        return found.encode() if isinstance(found, str) else found

    return run


class CacheBehaviour(StrEnum):
    """`Behaviour`, whose members cross as their C++ names."""

    ALL = "All"
    EXTREMITIES = "Extremities"
    NONE = "None"


@adapts("store.derived_cache")
def _derived_cache(module: Any) -> None:
    module.CacheBehaviour = CacheBehaviour

    def derivation_key(state: Any, unlocked: Any, digests: Any) -> Any:
        return module.Keys(state, digests).derivation(unlocked)

    def enrichment_key(state: Any, unlocked: Any, digests: Any, pricing: Any) -> Any:
        return module.Keys(state, digests).enrichment(unlocked, pricing)

    def cached_derive(state: Any, unlocked: Any, digests: Any, **use: Any) -> Any:
        return module.derive(state, unlocked, module.Keys(state, digests), module.Use(**use))

    def cached_enrich(compute: Any, state: Any, unlocked: Any, digests: Any, pricing: Any, **use: Any) -> Any:
        key = enrichment_key(state, unlocked, digests, pricing)
        return module.enrich(lambda: module.Pricing(*compute()), key, module.Use(**use))

    module.derivation_key, module.enrichment_key = derivation_key, enrichment_key
    module.cached_derive, module.cached_enrich = cached_derive, cached_enrich
