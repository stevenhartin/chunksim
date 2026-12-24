"""The engine's `store/` primitives against the standard library's own answers."""

from __future__ import annotations

import hashlib
import random
from datetime import UTC, datetime

import pytest

_engine = pytest.importorskip("chunksim._engine")
pycompat = _engine.pycompat


@pytest.mark.parametrize("size", [0, 1, 55, 56, 63, 64, 65, 119, 128, 100_003])
def test_sha256_matches_hashlib_across_the_padding_boundaries(size: int) -> None:
    data = random.Random(size).randbytes(size)
    assert pycompat.sha256(data) == hashlib.sha256(data).hexdigest()


@pytest.mark.parametrize("text", ["", "plain", "it's", 'say "hi"', "it's \"both\"", "tab\t\n\\", "é—\u200b", "\x7f\x01"])
def test_text_is_quoted_the_way_repr_quotes_it(text: str) -> None:
    assert pycompat.repr_text(text) == repr(text)


@pytest.mark.parametrize("micros", [0, 1, 1_000_000, 1_766_534_400_000_001, 1_766_534_400_000_000])
def test_a_stamp_reads_as_isoformat_and_comes_back(micros: int) -> None:
    stamp = pycompat.stamp_of(micros)
    seconds, rest = divmod(micros, 1_000_000)
    assert stamp == datetime.fromtimestamp(seconds, UTC).replace(microsecond=rest).isoformat()
    assert pycompat.parse_stamp(stamp) == pytest.approx(micros / 1e6, abs=1e-6)


def test_the_cache_names_what_it_could_not_find() -> None:
    with pytest.raises(_engine.CacheMissError):
        _engine.price_steps("no-such-map", [["1"]], root="/nonexistent")
