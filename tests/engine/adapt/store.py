"""`store/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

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
    split = module.split_map_id

    def split_map_id(map_id: str) -> tuple[str, str | None]:
        batch, run = split(map_id)
        return batch, run or None  # an empty text is the engine's "none"

    module.split_map_id = split_map_id
