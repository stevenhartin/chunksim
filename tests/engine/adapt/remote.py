"""`remote/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from typing import Any

import engine._reflected as _reflected
from engine.views import adapts, of


@adapts("remote.recipes")
def _recipes(module: Any) -> None:
    rows = of("costing.item_walk")
    module.Recipe, module.Material = rows.RecipeRow, rows.RecipeMaterial


@adapts("remote.api")
def _api(module: Any) -> None:
    module.FetchError = _reflected.FetchError
