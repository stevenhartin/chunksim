"""The item walk on small worlds built to be awkward, against recorded answers.

Some branches decide nothing on any real map: no superior is ever the cheapest
route there, and no two routes ever tie exactly. In these worlds every number is
a small whole one, so ties, cycles, doses and superiors all happen, and answers
are compared whole: hours, the sentence, and every material under it.
"""

from __future__ import annotations

from typing import Any

import pytest
import recorded

_engine: Any = pytest.importorskip("chunksim._engine")


@pytest.mark.parametrize("case", recorded.read("item_walk"), ids=lambda case: case["asked"][0][0])
def test_the_walk_answers_as_recorded(case: dict[str, Any]) -> None:
    world = _engine.world(_engine.chunk_info(case["info"]), case["sources"], case["shops"])
    engine = _engine.ItemWalk(_engine.walk_inputs(world, case["tables"]), _engine.memo())
    for item, quantity, amortise, trace, answer in case["asked"]:
        assert engine.price(item, quantity, amortise, trace) == answer, item


@pytest.mark.parametrize(
    ("raw", "count"),
    [("1", 1.0), ("5-35 (noted)", 20.0), ("1,000-2,000", 1500.0), ("", None), ("-", None), ("1/26.79", None),
     ("(x", None), ("3 (a) (b)", 3.0), (" 7 ", 7.0)],
)
def test_a_quantity_reads_as_upstream_writes_it(raw: str, count: float | None) -> None:
    assert _engine.parse_quantity(raw) == count
