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
