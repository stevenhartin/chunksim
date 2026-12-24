"""`engine/model/json.cpp` against `json`: the same text out, the same refusals in."""

from __future__ import annotations

import json
import random
from typing import Any

import pytest

_engine: Any = pytest.importorskip("chunksim._engine")

_TEXT = 'abc/\\"\n\r\t\b\f\x01\x7f\x80é\u2028中\U0001f600~|%'


def _made(rng: random.Random, depth: int = 0) -> Any:
    kind = rng.randrange(7 if depth > 4 else 9)
    text = "".join(rng.choices(_TEXT, k=rng.randrange(8)))
    if kind == 0:
        return None
    if kind == 1:
        return rng.random() < 0.5
    if kind == 2:
        return rng.randrange(-(2**63), 2**63)
    if kind in (3, 4):
        return rng.choice([rng.random(), rng.uniform(-1e20, 1e20), 0.0, -0.0, 1e16, 5e-324, float("inf"), 3.0])
    if kind in (5, 6):
        return text
    if kind == 7:
        return [_made(rng, depth + 1) for _ in range(rng.randrange(5))]
    return {text + str(i): _made(rng, depth + 1) for i in range(rng.randrange(5))}


@pytest.mark.parametrize(("indent", "sort_keys"), [(0, False), (0, True), (2, False), (2, True)])
def test_values_survive_and_are_written_alike(indent: int, sort_keys: bool) -> None:
    rng = random.Random(indent * 2 + sort_keys)
    for _ in range(3_000):
        data = _made(rng)
        text = json.dumps(data, indent=indent or None, sort_keys=sort_keys)
        assert _engine.json_dumps(data, indent, sort_keys) == text
        assert _engine.json_dumps(_engine.json_loads(text), indent, sort_keys) == text
        raw = json.dumps(data, ensure_ascii=False)
        assert json.dumps(_engine.json_loads(raw)) == json.dumps(data)


def test_a_damaged_file_is_refused_in_the_same_words() -> None:
    rng = random.Random(7)
    refused = 0
    for _ in range(20_000):
        text = list(json.dumps(_made(rng), ensure_ascii=rng.random() < 0.5, indent=rng.choice([None, 1])))
        for _ in range(rng.randrange(1, 3)):
            at = rng.randrange(len(text) + 1)
            if rng.random() < 0.5:
                del text[at : at + rng.randrange(1, 4)]
            else:
                text.insert(at, rng.choice(',:"{}[]\\u0x-.e1 \n'))
        damaged = "".join(text)
        try:
            wanted = json.dumps(json.loads(damaged))
        except json.JSONDecodeError as error:
            refused += 1
            with pytest.raises(_engine.JsonError) as found:
                _engine.json_loads(damaged)
            # An integer past 64 bits stops this one early; Python reads on.
            assert str(found.value) == str(error) or "too large" in str(found.value)
        else:
            try:
                got = json.dumps(_engine.json_loads(damaged))
            except _engine.JsonError as error:
                assert "too large" in str(error)
            else:
                assert got == wanted
    assert refused > 5_000
