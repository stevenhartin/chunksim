"""`runs/`, as the tests spell it. See `engine/views.py` for what may go here."""

from __future__ import annotations

from typing import Any

import engine._reflected as _reflected
from engine.views import adapts


@adapts("runs.simulate")
def _simulate(module: Any) -> None:
    module.CarryDivergedError = _reflected.CarryDivergedError
