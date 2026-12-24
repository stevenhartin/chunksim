"""`engine/model/pycompat.cpp` against the interpreter it imitates.

Every function there exists because the obvious C++ gives a different last bit
or a different string, so each is fuzzed against Python itself rather than
pinned to examples. Seeded, so a failure repeats.
"""

from __future__ import annotations

import math
import random
import struct
from typing import Any

import pytest

_engine: Any = pytest.importorskip("chunksim._engine")

py = _engine.pycompat


def _doubles(count: int, seed: int = 1) -> list[float]:
    rng = random.Random(seed)
    found = [0.0, -0.0, 0.1, 1e16, 1e15, 123456789012345680.0, 1e-4, 1e-5, 5e-324, 1.7976931348623157e308]
    found += [struct.unpack("d", rng.randbytes(8))[0] for _ in range(count)]
    found += [rng.uniform(-1e6, 1e6) for _ in range(count)]
    found += [rng.randrange(-(10**6), 10**6) / 100 for _ in range(count)]
    found += [rng.randrange(0, 4000) / 8 for _ in range(count)]  # exact ties
    return [value for value in found if math.isfinite(value)]


def test_repr_and_grouping_match() -> None:
    for value in _doubles(20_000):
        assert py.repr(value) == repr(value)
        assert py.repr_grouped(value) == f"{value:,}"
        assert py.int_grouped(value) == f"{int(value):,}"


@pytest.mark.parametrize("digits", [0, 1, 2, 3, 6])
def test_fixed_and_round_match(digits: int) -> None:
    for value in _doubles(5_000, seed=digits):
        assert py.fixed(value, digits) == f"{value:.{digits}f}"
        assert py.fixed(value, digits, True) == f"{value:,.{digits}f}"
        assert py.round(value, digits) == round(value, digits)


def test_sum_is_compensated_the_way_pythons_is() -> None:
    rng = random.Random(3)
    assert py.sum([0.1] * 10) == 1.0
    for _ in range(3_000):
        values = [rng.uniform(-1, 1) * 10 ** rng.randrange(-8, 9) for _ in range(rng.randrange(40))]
        assert py.sum(values) == sum(values, 0.0)


@pytest.mark.parametrize(
    "text",
    ["1", " 1.5 ", "1_000", "1__0", "_1", "1_", ".5", "5.", ".", "", "1e5", "1e", "1E-3", "+3", "--3",
     "inf", "-Infinity", "nan", "nan(1)", "0x10", "1/2", "1,000", "1e400", "1e-400", "1_0.0_1", "Always"],
)
def test_parsing_accepts_exactly_what_python_does(text: str) -> None:
    try:
        expected: float | None = float(text)
    except ValueError:
        expected = None
    assert repr(py.parse_float(text)) == repr(expected)
    try:
        whole: int | None = int(text)
    except ValueError:
        whole = None
    assert py.parse_int(text) == whole


@pytest.mark.parametrize("seed", [0, 1, 7, 2**32 - 1, 2**32, 2**63 - 1])
def test_random_replays_the_same_draws(seed: int) -> None:
    """The roll sequence is the simulation, so this one is not negotiable."""
    ours, theirs = py.Random(seed), random.Random(seed)
    for n in (1, 2, 3, 5, 24, 1172, 2**31, 2**32, 2**33 + 1, 2**63):
        for _ in range(50):
            assert ours.randbelow(n) == theirs.randrange(n)
    for _ in range(700):
        assert ours.random() == theirs.random()
    assert tuple(ours.state()) == theirs.getstate()[1]


def test_lower_covers_what_the_export_holds() -> None:
    text = "".join(map(chr, range(1, 0x100)))
    assert py.lower(text) == text.lower()
