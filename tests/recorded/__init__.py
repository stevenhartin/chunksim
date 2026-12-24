"""Answers recorded from the Python this engine was ported from. See `README.md`."""

from __future__ import annotations

import json
from pathlib import Path
from types import SimpleNamespace
from typing import Any


def _back(value: Any) -> Any:
    if isinstance(value, list):
        return [_back(entry) for entry in value]
    if not isinstance(value, dict):
        return value
    match list(value):
        case ["!record"]:
            return SimpleNamespace(**{name: _back(entry) for name, entry in value["!record"].items()})
        case ["!set"]:
            return {_back(entry) for entry in value["!set"]}
        case ["!tuple"]:
            return tuple(_back(entry) for entry in value["!tuple"])
        case ["!dict"]:
            return {_back(key): _back(entry) for key, entry in value["!dict"]}
    return {key: _back(entry) for key, entry in value.items()}


def read(name: str) -> list[Any]:
    """`name.json`'s cases."""
    cases = _back(json.loads((Path(__file__).parent / f"{name}.json").read_text(encoding="utf-8")))
    assert isinstance(cases, list) and cases
    return cases
