"""The fetches and page parsers, as the binding's `remote` answers them.

Nothing here reaches the network: the engine is given a stand-in.
"""

import json
from collections.abc import Callable, Iterator
from typing import Any

import pytest
import recorded

from chunksim import _engine

remote = _engine.remote
Answer = bytes | int | str | None


@pytest.fixture
def answer() -> Iterator[Callable[[Callable[[str], Answer]], list[tuple[str, bool]]]]:
    """Give the engine a network; the list is what it was asked, and whether it said who by."""

    def use(reply: Callable[[str], Answer]) -> list[tuple[str, bool]]:
        asked: list[tuple[str, bool]] = []

        def native(url: str, timeout: float, says_who: bool) -> Answer:
            asked.append((url, says_who))
            return reply(url)

        remote.use_transport(native)
        return asked

    yield use
    remote.use_transport(None)


@pytest.mark.parametrize(("said", "map_id", "url", "expected"), recorded.read("fetches"))
def test_a_fetched_map_and_every_way_it_can_fail(answer: Any, said: Any, map_id: str, url: str, expected: Any) -> None:
    asked = answer(lambda _: said["body"].encode() if isinstance(said, dict) else said)
    try:
        outcome = ["map", remote.fetch_map(map_id, timeout=2.5)]
    except remote.FetchError as exc:
        outcome = ["error", str(exc)]
    assert outcome == expected
    assert asked == [(url, False)]


def test_only_the_wiki_is_told_who_is_asking(answer: Any) -> None:
    asked = answer(lambda url: b'{"query": {}}')
    remote.fetch_chunkinfo()
    remote.fetch_tasks_map()
    remote.courier_tables()
    assert [who for _, who in asked] == [False, False, True]


def test_pages_come_back_under_the_title_asked_for(answer: Any) -> None:
    task = "{{CourierTaskLine|level=3|xp=70|noticeBoard=A|cargoLocation=B|destination=C|qty=2}}"
    module = "p.ledgerTableLocations = {\n ['A'] = { 3200, 3201 },\n [\"B's\"] = {64, 128},\n}\np.noticeBoardLocations = {\n ['A'] = {1,2},\n}"
    pages = [("Courier jobs", task), ("Module:CourierTaskLine", module)]
    body = json.dumps({"query": {
        "normalized": [{"from": "Courier tasks", "to": "Courier Tasks"}],
        "redirects": [{"from": "Courier Tasks", "to": "Courier jobs"}, {"from": "Courier jobs", "to": "Courier Tasks"}][:1],
        "pages": [{"title": title, "revisions": [{"slots": {"main": {"content": text}}}]} for title, text in pages]
        + [{"title": "Gone", "missing": True}],
    }}).encode()
    asked = answer(lambda url: body)
    assert remote.courier_tables() == {
        "tasks": [{"level": 3, "experience": 70, "notice_board": "A", "cargo": "B", "destination": "C", "crates": 2}],
        "ports": {
            "A": {"chunk": "12850", "x": 3200, "y": 3201, "board": True},
            "B's": {"chunk": "258", "x": 64, "y": 128, "board": False},
        },
    }
    assert "Courier" in asked[0][0]
    assert remote.bounty_tables() == {"tasks": [], "hitpoints": {}}


@pytest.mark.parametrize(("raw", "amount"), recorded.read("amounts"))
def test_a_guides_arithmetic(raw: str, amount: float | None) -> None:
    assert remote.parse_amount(raw) == amount
