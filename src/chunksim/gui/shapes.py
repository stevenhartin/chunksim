"""Reading a branch of somebody else's JSON without trusting its shape."""

from __future__ import annotations

from collections.abc import Mapping
from typing import Any


def mapping(data: Any, *keys: str) -> dict[str, Any]:
    """Walk nested keys, yielding `{}` where any level is absent or not an object.

    Firebase omits empty containers rather than storing them, so every lookup
    has to tolerate a missing branch.
    """
    for key in keys:
        data = data.get(key) if isinstance(data, Mapping) else None
    return data if isinstance(data, dict) else {}
